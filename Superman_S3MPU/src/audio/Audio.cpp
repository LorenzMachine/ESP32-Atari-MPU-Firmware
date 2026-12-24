/**************************************************************************
    Audio.cpp - see Audio.h.
 **************************************************************************/
#include "Audio.h"
#include <FS.h>
#include <SD_MMC.h>
#include "driver/i2s.h"
#include "esp_heap_caps.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "ff.h"
#include "diskio.h"
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>
#include "../console/Console.h"
#include "synth.h"
#include "../hw/BoardPins.h"

namespace audio {

#define AUDIO_RATE        44100
#define BLOCK_FRAMES      128            // 2.9 ms per block
#define AUDIO_TASK_CORE   0
#define AUDIO_TASK_PRIO   (configMAX_PRIORITIES - 3)
#define I2S_PORT          I2S_NUM_0

static portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;
static bool gI2sOk = false;
static volatile uint32_t gUnderruns = 0, gBlocks = 0;

// ---- synth and its step sequencer (audio task only, except the request)
static sm::Synth gSynth;
static const Step *volatile gReqSteps = nullptr;
static volatile uint8_t gReqCount = 0;
static volatile uint32_t gReqSeq = 0, gDoneSeq = 0;
static volatile uint16_t gReqLevel = 100;
static volatile bool gLevelChanged = true;
static uint32_t gSeenSeq = 0;
static const Step *gSteps = nullptr;
static uint8_t gStepCount = 0, gStepIndex = 0;
static uint16_t gStepTicks = 0;

static inline uint16_t msToTicks(uint32_t ms) {      // 2.048 ms ticks
  uint32_t t = (ms * 125UL + 255UL) / 256UL;
  if (t == 0) t = 1;
  return (uint16_t)(t > 0xFFFF ? 0xFFFF : t);
}

// ---- WAV voices. A reader task streams each open file into a ring buffer
// (in PSRAM); the audio task only ever reads the rings, so a slow SD read
// (FAT lookups can take tens of ms) never leaves a gap in the sound.
#define RING_PSRAM        32768          // samples per voice: 0.74 s of mono at 44.1 kHz
#define RING_INTERNAL     8192           // if there is no PSRAM
#define RING_PREFILL      4096           // queued before a track starts
#define READ_FRAMES       2048           // source frames per SD read
struct VoiceReq { volatile uint8_t cmd; char path[48]; };   // cmd: 0 none, 1 play, 2 stop
struct Stream {
  // reader task only
  File file;
  uint32_t dataLeft = 0;
  uint8_t channels = 1;
  // shared (one writer each)
  int16_t *ring = nullptr;
  volatile uint32_t head = 0;            // samples written (reader)
  volatile uint32_t tail = 0;            // samples read (audio task)
  volatile bool live = false;            // the audio task may read the ring
  volatile bool eof = true;              // the reader has queued the whole file
  volatile uint32_t gen = 0;             // bumped on every new track
  volatile uint32_t step = 0x10000;      // source samples per output sample, 16.16
  // audio task only
  uint32_t seenGen = 0, frac = 0;
  int16_t s0 = 0, s1 = 0;
  bool primed = false, starving = false;
};
static uint32_t gRingSize = 0, gRingMask = 0;
static VoiceReq gReq[kNumVoices];
static Stream gV[kNumVoices];
static volatile uint8_t gState[kNumVoices];
static volatile uint16_t gVoiceGain[kNumVoices] = { 145, 145 };   // Q8, vol 20 of 30
static volatile uint16_t gMasterGain = 256;                       // Q8, 100 %
static volatile uint32_t gPeak = 0, gLimited = 0, gCounted = 0;   // output meter

// Soft limiter: straight up to 75 % of full scale, then bends smoothly
// towards full scale instead of clipping hard.
static inline int32_t softLimit(int32_t x) {
  const int32_t knee = 24576, room = 32767 - knee;
  int32_t a = x < 0 ? -x : x;
  if (a <= knee) return x;
  int32_t over = a - knee;
  int32_t y = knee + (int32_t)(((int64_t)over * room) / (over + room));
  return x < 0 ? -y : y;
}

// ---- card
static volatile bool gMounted = false;
static uint16_t gFolderFiles[100];
static uint16_t gFolderMp3[100];
static volatile bool gRescan = false;
static volatile bool gTestReq = false;
static char gMountReport[200] = "not tried yet";

// ------------------------------------------------------------------------
static void startStepsIfNew() {
  portENTER_CRITICAL(&gMux);
  bool changed = (gSeenSeq != gReqSeq);
  const Step *steps = gReqSteps;
  uint8_t count = gReqCount;
  gSeenSeq = gReqSeq;
  portEXIT_CRITICAL(&gMux);
  if (!changed) return;
  gSteps = steps;
  gStepCount = count;
  gStepIndex = 0;
  if (steps && count) {
    gStepTicks = msToTicks(steps[0].ms);
    gSynth.setAudio0(steps[0].sound0);
    gSynth.setAudio1(steps[0].sound1);
  } else {
    gSteps = nullptr;
    gSynth.setAudio0(0);
    gSynth.setAudio1(0);
    portENTER_CRITICAL(&gMux);
    if (gSeenSeq == gReqSeq) gDoneSeq = gSeenSeq;
    portEXIT_CRITICAL(&gMux);
  }
}

// one 2.048 ms tick of the sound sequencer
static void stepTick() {
  startStepsIfNew();
  if (!gSteps) return;
  if (gStepTicks) gStepTicks--;
  if (gStepTicks) return;
  gStepIndex++;
  if (gStepIndex >= gStepCount) {
    gSteps = nullptr;
    gSynth.setAudio0(0);
    gSynth.setAudio1(0);
    portENTER_CRITICAL(&gMux);
    if (gSeenSeq == gReqSeq) gDoneSeq = gSeenSeq;
    portEXIT_CRITICAL(&gMux);
    return;
  }
  const Step &s = gSteps[gStepIndex];
  gStepTicks = msToTicks(s.ms);
  gSynth.setAudio0(s.sound0);
  gSynth.setAudio1(s.sound1);
}

// ------------------------------------------------------------------------
static uint32_t readLe(File &f, int bytes) {
  uint32_t v = 0;
  for (int i = 0; i < bytes; i++) {
    int c = f.read();
    if (c < 0) return 0;
    v |= (uint32_t)c << (8 * i);
  }
  return v;
}

// reader task: opens a WAV and leaves the file at its sample data
static bool findByNumber(const char *path, char *found, size_t size);
static bool openWav(Stream &p, const char *path) {
  if (!gMounted) return false;
  p.file = SD_MMC.open(path, FILE_READ);
  if (!p.file) {
    char other[80];
    if (findByNumber(path, other, sizeof(other))) p.file = SD_MMC.open(other, FILE_READ);
  }
  if (!p.file) return false;
  char id[4];
  if (p.file.read((uint8_t *)id, 4) != 4 || memcmp(id, "RIFF", 4)) return false;
  readLe(p.file, 4);
  if (p.file.read((uint8_t *)id, 4) != 4 || memcmp(id, "WAVE", 4)) return false;
  uint16_t format = 0, channels = 0, bits = 0;
  uint32_t rate = 0;
  for (int guard = 0; guard < 16; guard++) {
    if (p.file.read((uint8_t *)id, 4) != 4) return false;
    uint32_t len = readLe(p.file, 4);
    if (!memcmp(id, "fmt ", 4)) {
      format = (uint16_t)readLe(p.file, 2);
      channels = (uint16_t)readLe(p.file, 2);
      rate = readLe(p.file, 4);
      readLe(p.file, 6);
      bits = (uint16_t)readLe(p.file, 2);
      if (len > 16) p.file.seek(p.file.position() + (len - 16));
    } else if (!memcmp(id, "data", 4)) {
      if (format != 1 || bits != 16 || channels < 1 || channels > 2 || rate < 8000 || rate > 48000) return false;
      p.dataLeft = len;
      p.channels = (uint8_t)channels;
      p.step = (uint32_t)(((uint64_t)rate << 16) / AUDIO_RATE);
      return true;
    } else {
      p.file.seek(p.file.position() + len + (len & 1));
    }
  }
  return false;
}

// reader task: stops the voice and closes its file
static void closeStream(Stream &p) {
  p.live = false;
  if (p.file) p.file.close();
  p.dataLeft = 0;
  p.eof = true;
}

// reader task: one SD read into the ring if there is room. True if it read.
static bool fillStream(Stream &p) {
  static int16_t raw[READ_FRAMES * 2];
  if (p.eof || !p.file) return false;
  uint32_t room = gRingSize - (p.head - p.tail);
  if (room < READ_FRAMES) return false;
  uint32_t frameBytes = 2u * p.channels;
  uint32_t want = READ_FRAMES * frameBytes;
  if (want > p.dataLeft) want = p.dataLeft - (p.dataLeft % frameBytes);
  int got = want ? p.file.read((uint8_t *)raw, want) : 0;
  if (got <= 0) {
    p.eof = true;
    p.file.close();
    return false;
  }
  p.dataLeft -= (uint32_t)got;
  uint32_t frames = (uint32_t)got / frameBytes, h = p.head;
  if (p.channels == 2) {
    for (uint32_t i = 0; i < frames; i++) p.ring[(h + i) & gRingMask] = (int16_t)(((int32_t)raw[2 * i] + raw[2 * i + 1]) / 2);
  } else {
    for (uint32_t i = 0; i < frames; i++) p.ring[(h + i) & gRingMask] = raw[i];
  }
  __sync_synchronize();                  // samples land before the new head is seen
  p.head = h + frames;
  if (p.dataLeft < frameBytes) {
    p.eof = true;
    p.file.close();
  }
  return true;
}

// reader task: play / stop requests from the game
static void serviceRequests() {
  for (int v = 0; v < kNumVoices; v++) {
    uint8_t cmd;
    char path[48];
    portENTER_CRITICAL(&gMux);
    cmd = gReq[v].cmd;
    if (cmd) memcpy(path, gReq[v].path, sizeof(path));
    gReq[v].cmd = 0;
    portEXIT_CRITICAL(&gMux);
    if (!cmd) continue;
    Stream &p = gV[v];
    closeStream(p);
    if (cmd == 2) {
      if (gReq[v].cmd == 0) gState[v] = kIdle;
      continue;
    }
    vTaskDelay(pdMS_TO_TICKS(10));       // the audio task has left the ring (blocks are 2.9 ms)
    p.head = p.tail = 0;
    p.eof = false;
    if (openWav(p, path)) {
      while (!p.eof && (p.head - p.tail) < RING_PREFILL && fillStream(p)) {}
      p.gen = p.gen + 1;
      __sync_synchronize();
      p.live = true;
      gState[v] = kPlaying;
    } else {
      bool found = (bool)p.file;
      closeStream(p);
      gState[v] = kFailed;
      if (!gMounted) console::usb().printf("Audio: %s - no SD card mounted\n", path);
      else if (!found) console::usb().printf("Audio: %s not on the card\n", path);
      else console::usb().printf("Audio: %s is not a 16-bit PCM WAV (8-48 kHz, mono or stereo)\n", path);
    }
  }
}

// audio task: next output sample of a voice, linearly interpolated when the
// file's rate isn't 44.1 kHz. Never waits: an empty ring plays silence.
static inline int32_t voiceSample(int v) {
  Stream &p = gV[v];
  if (!p.live) return 0;
  if (p.seenGen != p.gen) {              // a new track: start clean
    p.seenGen = p.gen;
    p.frac = 0;
    p.primed = false;
    p.starving = false;
  }
  uint32_t avail = p.head - p.tail;
  if (!p.primed) {
    if (avail < 2) {
      if (p.eof) goto finished;
      return 0;
    }
    p.s0 = p.ring[p.tail & gRingMask];
    p.s1 = p.ring[(p.tail + 1) & gRingMask];
    p.tail = p.tail + 2;
    avail -= 2;
    p.primed = true;
  }
  {
    int32_t out = p.s0 + ((((int32_t)p.s1 - p.s0) * (int32_t)(p.frac >> 1)) >> 15);
    p.frac += p.step;
    while (p.frac >= 0x10000) {
      p.frac -= 0x10000;
      if (avail) {
        p.s0 = p.s1;
        p.s1 = p.ring[p.tail & gRingMask];
        p.tail = p.tail + 1;
        avail--;
        p.starving = false;
      } else if (p.eof) {
        goto finished;
      } else {
        if (!p.starving) gUnderruns++;   // the SD card fell behind: hold the sample
        p.starving = true;
        p.frac = 0;
        break;
      }
    }
    return out;
  }
finished:
  p.live = false;
  if (gReq[v].cmd == 0) gState[v] = kIdle;
  return 0;
}

// ------------------------------------------------------------------------
static bool endsWith(const char *name, const char *ext) {
  size_t n = strlen(name), e = strlen(ext);
  return n >= e && !strcasecmp(name + n - e, ext);
}

// Counts the playable (.wav) files per folder, and says so on the serial
// console when a folder holds MP3s instead: this board plays WAV only.
static void countFolders(bool verbose) {
  memset(gFolderFiles, 0, sizeof(gFolderFiles));
  memset(gFolderMp3, 0, sizeof(gFolderMp3));
  bool any = false;
  for (int folder = 1; folder < 100; folder++) {
    char path[8];
    snprintf(path, sizeof(path), "/%02d", folder);
    File dir = SD_MMC.open(path);
    if (!dir || !dir.isDirectory()) continue;
    uint16_t wav = 0, mp3 = 0;
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
      if (!f.isDirectory()) {
        if (endsWith(f.name(), ".wav")) wav++;
        else if (endsWith(f.name(), ".mp3")) mp3++;
      }
      f.close();
    }
    gFolderFiles[folder] = wav;
    gFolderMp3[folder] = mp3;
    any = true;
    if (verbose) console::usb().printf("SD card %s: %u WAV file(s)\n", path, wav);
    if (verbose && mp3) console::usb().printf("SD card %s: %u MP3 file(s) ignored - this board plays WAV only (convert the card with tools/convert_sd_card.py)\n", path, mp3);
  }
  if (verbose && !any) console::usb().println("SD card: no numbered folders (/01, /02...). Type SDLIST to see what is on it.");
}

// reader task: when the exact name isn't there, takes the first WAV in the
// same folder whose name starts with the number ("/01/001 Theme.wav")
static bool findByNumber(const char *path, char *found, size_t size) {
  const char *slash = strrchr(path, '/');
  if (!slash || slash == path) return false;
  char dirPath[16], number[8];
  size_t dlen = (size_t)(slash - path);
  if (dlen >= sizeof(dirPath)) return false;
  memcpy(dirPath, path, dlen);
  dirPath[dlen] = 0;
  size_t nlen = strcspn(slash + 1, ".");
  if (nlen == 0 || nlen >= sizeof(number)) return false;
  memcpy(number, slash + 1, nlen);
  number[nlen] = 0;
  File dir = SD_MMC.open(dirPath);
  if (!dir || !dir.isDirectory()) return false;
  bool ok = false;
  for (File f = dir.openNextFile(); f && !ok; f = dir.openNextFile()) {
    const char *name = strrchr(f.name(), '/');
    name = name ? name + 1 : f.name();
    if (!f.isDirectory() && !strncmp(name, number, nlen) && !isdigit((unsigned char)name[nlen]) && endsWith(name, ".wav")) {
      snprintf(found, size, "%s/%s", dirPath, name);
      ok = true;
    }
    f.close();
  }
  return ok;
}

// A card whose first sector is BOTH a partition table and a leftover boot
// sector from an older format: the file system code mounts the stale,
// empty volume at sector 0, while a PC uses the partition table and shows
// the real files. Seen on the first real card (2026-11-23). True if so.
static bool staleBootSector() {
  FATFS *fs = nullptr;
  DWORD freeClusters = 0;
  if (f_getfree("0:", &freeClusters, &fs) != FR_OK || !fs || fs->volbase != 0) return false;
  static BYTE sec[512];
  if (disk_read(fs->pdrv, sec, 0, 1) != RES_OK) return false;
  const BYTE *e = sec + 446;                       // first partition entry
  uint32_t start = e[8] | e[9] << 8 | e[10] << 16 | (uint32_t)e[11] << 24;
  bool fatType = e[4] == 0x0B || e[4] == 0x0C || e[4] == 0x06 || e[4] == 0x0E;
  if (!fatType || start == 0 || start >= fs->n_fatent * (DWORD)fs->csize) return false;
  if (disk_read(fs->pdrv, sec, start, 1) != RES_OK) return false;
  return sec[510] == 0x55 && sec[511] == 0xAA && (sec[0] == 0xEB || sec[0] == 0xE9);
}

// The library's default clock is 40 MHz. The board reads reliably even at
// 40 MHz (SDTEST, 2026-11-23), but the SD default 20 MHz leaves margin and
// is still ~2 MB/s, far more than two stereo WAV voices need (350 KB/s).
static bool tryMount() {
  static const int kFreqKhz[] = { SDMMC_FREQ_DEFAULT, 10000, 5000 };
  for (int freq : kFreqKhz) {
    if (!SD_MMC.begin("/sdcard", true, false, freq)) {      // 1-bit mode
      snprintf(gMountReport, sizeof(gMountReport), "no mount (tried down to %d MHz)", freq / 1000);
      continue;
    }
    gMounted = true;
    snprintf(gMountReport, sizeof(gMountReport), "mounted at %d MHz", freq / 1000);
    console::usb().printf("SD card mounted, %llu MB, %d MHz\n", SD_MMC.cardSize() / (1024ULL * 1024ULL), freq / 1000);
    if (staleBootSector()) {
      snprintf(gMountReport, sizeof(gMountReport), "mounted, but the card's first sector is left over from an older format: "
               "reformat the card with the SD Card Formatter, then copy the music back");
      console::eventf("SD card: %s", gMountReport);
    }
    countFolders(true);
    return true;
  }
  console::usb().printf("SD card: %s\n", gMountReport);
  return false;
}

// One raw card check at one clock, below the file system: card init, then a
// single-sector and an 8-sector read of sector 0 (it must end in 55 AA).
static void rawCardTest(int freqKhz, uint8_t *buf) {
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.flags = SDMMC_HOST_FLAG_1BIT;
  host.slot = SDMMC_HOST_SLOT_1;
  host.max_freq_khz = freqKhz;
  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.clk = (gpio_num_t)pins::kSdClk;
  slot.cmd = (gpio_num_t)pins::kSdCmd;
  slot.d0 = (gpio_num_t)pins::kSdD0;
  slot.d1 = slot.d2 = slot.d3 = GPIO_NUM_NC;
  slot.width = 1;
  slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
  esp_err_t e = sdmmc_host_init();
  if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
    console::eventf("SDTEST %5d kHz: host init %s", freqKhz, esp_err_to_name(e));
    return;
  }
  e = sdmmc_host_init_slot(SDMMC_HOST_SLOT_1, &slot);
  if (e != ESP_OK) {
    console::eventf("SDTEST %5d kHz: slot init %s", freqKhz, esp_err_to_name(e));
    sdmmc_host_deinit();
    return;
  }
  static sdmmc_card_t card;
  memset(&card, 0, sizeof(card));
  e = sdmmc_card_init(&host, &card);
  if (e != ESP_OK) {
    console::eventf("SDTEST %5d kHz: card init %s (no answer on CMD: card, CLK/CMD or 3V3)", freqKhz, esp_err_to_name(e));
    sdmmc_host_deinit();
    return;
  }
  memset(buf, 0, 4096);
  esp_err_t r1 = sdmmc_read_sectors(&card, buf, 0, 1);
  bool sig = buf[510] == 0x55 && buf[511] == 0xAA;
  int good8 = 0;
  esp_err_t r8 = ESP_FAIL;
  for (int i = 0; i < 10; i++) {
    r8 = sdmmc_read_sectors(&card, buf, 0, 8);
    if (r8 == ESP_OK && buf[510] == 0x55 && buf[511] == 0xAA) good8++;
  }
  console::eventf("SDTEST %5d kHz: card %llu MB, 1-sector read %s%s, 8-sector reads %d/10 good%s", freqKhz,
                  (unsigned long long)card.csd.capacity * card.csd.sector_size / (1024ULL * 1024ULL),
                  esp_err_to_name(r1), r1 == ESP_OK ? (sig ? " (55 AA ok)" : " (bad data)") : "", good8,
                  r8 == ESP_OK ? "" : esp_err_to_name(r8));
  sdmmc_host_deinit();
}

// reader task: SDTEST
static void runCardTest() {
  console::eventf("SDTEST: card-detect reads %s; last mount: %s", cardPresent() ? "card in" : "no card", gMountReport);
  for (int v = 0; v < kNumVoices; v++) closeStream(gV[v]), gState[v] = kIdle;
  SD_MMC.end();
  gMounted = false;
  uint8_t *buf = (uint8_t *)heap_caps_malloc(4096, MALLOC_CAP_DMA);
  if (!buf) {
    console::event("SDTEST: no memory");
    return;
  }
  static const int kFreqKhz[] = { 400, 1000, 5000, 10000, 20000, 40000 };
  for (int f : kFreqKhz) rawCardTest(f, buf);
  heap_caps_free(buf);
  bool ok = tryMount();
  console::eventf("SDTEST: remount %s (%s)", ok ? "OK" : "failed", gMountReport);
  if (ok) {
    uint16_t n = 0;
    for (int f = 1; f < 100; f++) n += gFolderFiles[f];
    console::eventf("SDTEST: %u WAV file(s) found", n);
  }
}

// The card-detect polarity is not verified, so the detect line is only
// used for changes (inserted / removed); at power-up a mount is simply
// tried once.
static bool gLastPresent = false;
static void serviceCard() {
  static uint32_t lastCheck = 0;
  uint32_t now = millis();
  if ((now - lastCheck) < 1000) return;
  lastCheck = now;
  bool present = cardPresent();
  static uint32_t lastRetry = 0;
  if (!gMounted && present && !gLastPresent) {
    tryMount();
    lastRetry = now;
  } else if (!gMounted && (now - lastRetry) > 10000) {
    lastRetry = now;                      // card-detect not trusted: just try again now and then
    tryMount();
  } else if (gMounted && !present && gLastPresent) {
    for (int v = 0; v < kNumVoices; v++) closeStream(gV[v]), gState[v] = kIdle;
    SD_MMC.end();
    gMounted = false;
    memset(gFolderFiles, 0, sizeof(gFolderFiles));
    console::usb().println("SD card removed");
  }
  gLastPresent = present;
}

// SD card task: card detect, play/stop requests and keeping the rings full.
// Below the audio task's priority, so it only uses the time the mixer leaves.
static void readerTask(void *) {
  uint32_t lastScan = millis();
  for (;;) {
    serviceCard();
    serviceRequests();
    if (gTestReq) {
      gTestReq = false;
      runCardTest();
    }
    if (gRescan && gMounted && (millis() - lastScan) > 4000) {
      gRescan = false;
      lastScan = millis();
      countFolders(false);
    }
    bool busy = false;
    for (int v = 0; v < kNumVoices; v++) busy |= fillStream(gV[v]);
    if (!busy) vTaskDelay(pdMS_TO_TICKS(4));
  }
}

static void audioTask(void *) {
  static int32_t frame[BLOCK_FRAMES * 2];
  const uint32_t synthStep = (uint32_t)(((uint64_t)sm::Synth::kRate << 16) / AUDIO_RATE);
  uint32_t synthAcc = 0;
  uint16_t synthCount = 0;
  int32_t synthNow = 0, lp1 = 0, lp2 = 0;
  uint32_t lastTickMs = millis();

  for (;;) {
    if (gLevelChanged) {
      gLevelChanged = false;
      gSynth.setLevel(gReqLevel);
    }

    if (!gI2sOk) {
      // No DAC: keep the sound sequencer running on the clock so the game's
      // "sound playing" never sticks
      startStepsIfNew();
      uint32_t now = millis();
      while ((now - lastTickMs) >= 2) {
        lastTickMs += 2;
        stepTick();
      }
      vTaskDelay(1);
      continue;
    }

    int32_t master = gMasterGain;
    int32_t g0 = gVoiceGain[0], g1 = gVoiceGain[1];
    startStepsIfNew();
    for (int i = 0; i < BLOCK_FRAMES; i++) {
      synthAcc += synthStep;
      while (synthAcc >= 0x10000) {
        synthAcc -= 0x10000;
        synthNow = ((int32_t)gSynth.nextSample() - (int32_t)sm::Synth::kMid) << 6;
        if (++synthCount >= sm::Synth::kSamplesPerTick) {
          synthCount = 0;
          stepTick();
        }
      }
      // two one-pole low-passes (~7 kHz) smooth the output
      lp1 += ((synthNow - lp1) * 19661) >> 15;
      lp2 += ((lp1 - lp2) * 19661) >> 15;
      int32_t mix = lp2;
      mix += (voiceSample(0) * g0) >> 8;
      mix += (voiceSample(1) * g1) >> 8;
      mix = (mix * master) >> 8;
      int32_t a = mix < 0 ? -mix : mix;
      if ((uint32_t)a > gPeak) gPeak = (uint32_t)a;
      if (a > 24576) gLimited++;
      gCounted++;
      mix = softLimit(mix);
      frame[2 * i] = frame[2 * i + 1] = mix << 16;   // 32-bit slots, BCK = 64 fs
    }
    size_t written = 0;
    if (i2s_write(I2S_PORT, frame, sizeof(frame), &written, pdMS_TO_TICKS(50)) != ESP_OK || written != sizeof(frame)) gUnderruns++;
    gBlocks++;
  }
}

// ------------------------------------------------------------------------
bool begin() {
  pinMode(pins::kDacXsmt, OUTPUT);
  digitalWrite(pins::kDacXsmt, LOW);          // muted until the stream runs
  pinMode(pins::kSdDetect, INPUT_PULLUP);
  SD_MMC.setPins(pins::kSdClk, pins::kSdCmd, pins::kSdD0);
  gSynth.reset();

  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = AUDIO_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = 0;
  cfg.dma_buf_count = 8;
  cfg.dma_buf_len = 2 * BLOCK_FRAMES;           // 46 ms of output queued
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true;
  cfg.fixed_mclk = 0;
  i2s_pin_config_t pinCfg = {};
  pinCfg.mck_io_num = I2S_PIN_NO_CHANGE;      // PCM5102A runs its PLL from BCK
  pinCfg.bck_io_num = pins::kI2sBck;
  pinCfg.ws_io_num = pins::kI2sLrck;
  pinCfg.data_out_num = pins::kI2sDout;
  pinCfg.data_in_num = I2S_PIN_NO_CHANGE;
  gI2sOk = (i2s_driver_install(I2S_PORT, &cfg, 0, nullptr) == ESP_OK) && (i2s_set_pin(I2S_PORT, &pinCfg) == ESP_OK);
  if (gI2sOk) i2s_zero_dma_buffer(I2S_PORT);

  gLastPresent = cardPresent();
  if (!tryMount()) console::usb().println("SD card: none mounted");
  else if (!gLastPresent) console::usb().println("SD card mounted but card-detect (IO1) reads 'no card': check its polarity");

  // ring buffers: PSRAM if fitted, else a smaller internal one
  gRingSize = RING_PSRAM;
  for (int v = 0; v < kNumVoices; v++) gV[v].ring = (int16_t *)heap_caps_malloc(gRingSize * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!gV[0].ring || !gV[1].ring) {
    for (int v = 0; v < kNumVoices; v++) heap_caps_free(gV[v].ring), gV[v].ring = nullptr;
    gRingSize = RING_INTERNAL;
    for (int v = 0; v < kNumVoices; v++) gV[v].ring = (int16_t *)heap_caps_malloc(gRingSize * 2, MALLOC_CAP_8BIT);
  }
  gRingMask = gRingSize - 1;

  xTaskCreatePinnedToCore(audioTask, "audio", 6144, nullptr, AUDIO_TASK_PRIO, nullptr, AUDIO_TASK_CORE);
  if (gV[0].ring && gV[1].ring) xTaskCreatePinnedToCore(readerTask, "audio-sd", 6144, nullptr, AUDIO_TASK_PRIO - 2, nullptr, AUDIO_TASK_CORE);
  else console::usb().println("Audio: no memory for the SD voices");
  if (gI2sOk) {
    delay(30);                                // a few blocks of silence first: no pop
    digitalWrite(pins::kDacXsmt, HIGH);
  }
  return gI2sOk;
}

void playSteps(const Step *steps, uint8_t count) {
  if (!steps || !count) return;
  portENTER_CRITICAL(&gMux);
  gReqSteps = steps;
  gReqCount = count;
  gReqSeq++;
  portEXIT_CRITICAL(&gMux);
}

bool stepsPlaying() { return gReqSeq != gDoneSeq; }

void stopSteps() {
  portENTER_CRITICAL(&gMux);
  gReqSteps = nullptr;
  gReqCount = 0;
  gReqSeq++;
  gDoneSeq = gReqSeq;
  portEXIT_CRITICAL(&gMux);
}

void setSynthLevel(uint16_t percent) {
  gReqLevel = percent > 400 ? 400 : percent;
  gLevelChanged = true;
}

bool play(Voice v, const char *path) {
  if (v >= kNumVoices || !path) return false;
  portENTER_CRITICAL(&gMux);
  strncpy(gReq[v].path, path, sizeof(gReq[v].path) - 1);
  gReq[v].path[sizeof(gReq[v].path) - 1] = 0;
  gReq[v].cmd = 1;
  gState[v] = kOpening;
  portEXIT_CRITICAL(&gMux);
  return true;
}

void stop(Voice v) {
  if (v >= kNumVoices) return;
  gV[v].live = false;                         // silent now; the reader closes the file
  portENTER_CRITICAL(&gMux);
  gReq[v].cmd = 2;
  gState[v] = kIdle;
  portEXIT_CRITICAL(&gMux);
}

VoiceState state(Voice v) { return v < kNumVoices ? (VoiceState)gState[v] : kIdle; }

void setVoiceVolume(Voice v, uint8_t percent) {
  if (v >= kNumVoices) return;
  if (percent > 100) percent = 100;
  gVoiceGain[v] = (uint16_t)((uint32_t)percent * percent * 256 / 10000);   // audio taper, like a volume pot
}

void setMasterVolume(uint16_t percent) {
  if (percent > 400) percent = 400;
  gMasterGain = (uint16_t)((uint32_t)percent * 256 / 100);
}

bool cardMounted() { return gMounted; }
bool cardPresent() { return digitalRead(pins::kSdDetect) == LOW; }
uint16_t cardFiles(uint8_t folder) { return folder < 100 ? gFolderFiles[folder] : 0; }
uint16_t cardMp3Files(uint8_t folder) { return folder < 100 ? gFolderMp3[folder] : 0; }
void rescanCard() { gRescan = true; }

static void listDir(Print &out, const char *path, int depth) {
  File dir = SD_MMC.open(path);
  if (!dir || !dir.isDirectory()) return;
  int shown = 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    const char *name = strrchr(f.name(), '/');
    name = name ? name + 1 : f.name();
    if (shown++ < 40) {
      out.printf("%*s%s%s", depth * 2 + 2, "", name, f.isDirectory() ? "/\n" : "");
      if (!f.isDirectory()) out.printf("  (%lu bytes)\n", (unsigned long)f.size());
    }
    if (f.isDirectory() && depth == 0) {
      char sub[80];
      snprintf(sub, sizeof(sub), "%s%s%s", path, strcmp(path, "/") ? "/" : "", name);
      f.close();
      listDir(out, sub, 1);
    } else {
      f.close();
    }
  }
  if (shown > 40) out.printf("%*s... %d more\n", depth * 2 + 2, "", shown - 40);
}

void testCard() { gTestReq = true; }

void listCard(Print &out, bool detail) {
  out.printf("Last mount: %s\n", gMountReport);
  if (!gMounted) {
    out.println(cardPresent() ? "SD card present but not mounted. Type SDTEST." : "No SD card mounted (card-detect says none). Type SDTEST.");
    return;
  }
  out.printf("SD card, %llu MB:\n", SD_MMC.cardSize() / (1024ULL * 1024ULL));
  listDir(out, "/", 0);
  out.println("The board plays /01/001.wav ... (16-bit PCM WAV).");
  if (!detail) return;
  // low-level view, below the Arduino FS layer
  errno = 0;
  DIR *d = opendir("/sdcard");
  out.printf("opendir(/sdcard): %s errno %d\n", d ? "ok" : "FAILED", errno);
  if (d) {
    for (int i = 0; i < 10; i++) {
      errno = 0;
      struct dirent *e = readdir(d);
      if (!e) { out.printf("  readdir end, errno %d\n", errno); break; }
      out.printf("  entry '%s' type %d\n", e->d_name, e->d_type);
    }
    closedir(d);
  }
  struct stat st;
  errno = 0;
  out.printf("stat(/sdcard/01): %d errno %d\n", stat("/sdcard/01", &st), errno);
  errno = 0;
  FILE *f = fopen("/sdcard/01/001.wav", "rb");
  out.printf("fopen(/sdcard/01/001.wav): %s errno %d\n", f ? "ok" : "FAILED", errno);
  if (f) fclose(f);
  FATFS *fs = nullptr;
  DWORD freeClusters = 0;
  for (const char *drv : { "0:", "1:" }) {
    FRESULT r = f_getfree(drv, &freeClusters, &fs);
    out.printf("f_getfree(%s): %d\n", drv, (int)r);
    FF_DIR fd;
    char path[4];
    snprintf(path, sizeof(path), "%s/", drv);
    r = f_opendir(&fd, path);
    out.printf("f_opendir(%s): %d\n", path, (int)r);
    if (r == FR_OK) {
      FILINFO fi;
      for (int i = 0; i < 6 && f_readdir(&fd, &fi) == FR_OK && fi.fname[0]; i++) out.printf("  '%s'\n", fi.fname);
      f_closedir(&fd);
    }
  }
  if (f_getfree("0:", &freeClusters, &fs) == FR_OK && fs) {
    out.printf("volume 0: pdrv %u, starts at sector %lu, %lu clusters x %u sectors, %lu free, root cluster %lu, fs type %u\n",
               fs->pdrv, (unsigned long)fs->volbase, (unsigned long)(fs->n_fatent - 2), fs->csize,
               (unsigned long)freeClusters, (unsigned long)fs->dirbase, fs->fs_type);
    static BYTE sec[512];
    if (disk_read(fs->pdrv, sec, 0, 1) == RES_OK) {
      out.printf("sector 0: %02X %02X ... %02X %02X\n", sec[0], sec[1], sec[510], sec[511]);
      for (int i = 0; i < 4; i++) {
        const BYTE *e = sec + 446 + 16 * i;
        uint32_t start = e[8] | e[9] << 8 | e[10] << 16 | (uint32_t)e[11] << 24;
        uint32_t len = e[12] | e[13] << 8 | e[14] << 16 | (uint32_t)e[15] << 24;
        if (e[4]) out.printf("  partition %d: type %02X start %lu length %lu\n", i + 1, e[4], (unsigned long)start, (unsigned long)len);
      }
    }
    // addressing check: sector 1 is FSInfo ("RRaA"), sector 6 the backup boot sector (EB 58)
    for (DWORD n : { (DWORD)1, (DWORD)6, (DWORD)fs->fatbase }) {
      if (disk_read(fs->pdrv, sec, n, 1) == RES_OK) out.printf("sector %lu: %02X %02X %02X %02X %02X %02X %02X %02X\n", (unsigned long)n, sec[0], sec[1], sec[2], sec[3], sec[4], sec[5], sec[6], sec[7]);
    }
    out.printf("card type %d (1 = SDSC, 2 = SDHC)\n", (int)SD_MMC.cardType());
    if (disk_read(fs->pdrv, sec, fs->database + (fs->dirbase - 2) * fs->csize, 1) == RES_OK) {
      out.print("root dir sector:");
      for (int i = 0; i < 64; i++) out.printf("%s%02X", (i % 32) ? " " : "\n  ", sec[i]);
      out.println();
    }
  }
}

Stats stats() {
  Stats s;
  s.i2sOk = gI2sOk;
  s.underruns = gUnderruns;
  s.blocks = gBlocks;
  uint32_t peak = gPeak, limited = gLimited, counted = gCounted;
  gPeak = gLimited = gCounted = 0;
  s.peakPercent = (uint8_t)(peak >= 32767 ? 100 : peak * 100 / 32767);
  s.limitedPercent = (uint8_t)(counted ? (limited * 100 + counted - 1) / counted : 0);
  return s;
}

}  // namespace audio
