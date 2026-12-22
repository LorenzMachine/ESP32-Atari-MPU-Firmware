/**************************************************************************
    Audio.h - sound on the S3 MPU board (core 0).

    PCM5102A on I2S at 44.1 kHz -> R11/R10 divider -> J4-8 -> the I/O
    board's LM380. One task on core 0 mixes:
      - the original-sound synthesizer (synth.*, a sample-level model of
        the original audio circuit, run at its native 31.25 kHz and
        resampled), sequenced from the game's sound-register steps;
      - two WAV voices from the microSD card: "music" and "effect".
    All file access happens in the audio task; the game side only posts
    requests, so nothing here blocks loop().

    WAV only (PCM, 16-bit, mono or stereo, 44.1 or 22.05 kHz; other rates
    are resampled, nearest sample). MP3 needs a decoder library and is
    not built in yet.
 **************************************************************************/
#pragma once
#include <Arduino.h>

namespace audio {

struct Step {            // one sound-register step (same as the original ROM)
  uint8_t sound0;        // 0x1800: D0-3 wave, D4-5 clock, D6 wave on, D7 noise on
  uint8_t sound1;        // 0x1820: D0-3 volume, D4-7 pitch preset
  uint16_t ms;
};

enum Voice : uint8_t { kMusic = 0, kEffect = 1, kNumVoices = 2 };
enum VoiceState : uint8_t { kIdle = 0, kOpening, kPlaying, kFailed };

bool begin();                               // I2S, SD mount, task; DAC un-muted

// original sounds
void playSteps(const Step *steps, uint8_t count);
bool stepsPlaying();
void stopSteps();
void setSynthLevel(uint16_t percent);       // 100 = original line level, 0-400

// SD voices
bool play(Voice v, const char *path);       // queued; false if the request slot is busy
void stop(Voice v);
VoiceState state(Voice v);                  // kFailed stays until the next play/stop
void setVoiceVolume(Voice v, uint8_t percent);  // 0-100, audio taper (50 % = a quarter of the level)
void setMasterVolume(uint16_t percent);     // 0-400: overall level; above 100 a soft limiter keeps peaks clean

// card
bool cardMounted();
bool cardPresent();                         // card-detect switch (IO1)
uint16_t cardFiles(uint8_t folder);         // WAV files in /NN (recounted on rescanCard())
uint16_t cardMp3Files(uint8_t folder);      // MP3 files in /NN (not playable)
void rescanCard();                          // recount soon (at most every few seconds)
void listCard(Print &out, bool detail = false);  // folders and files; detail = low-level dump (SDDEBUG)
void testCard();                            // SD self-test; results go to the console log

struct Stats {
  bool i2sOk;
  uint32_t underruns;
  uint32_t blocks;
  uint8_t peakPercent;      // loudest output since the last stats() call, % of full scale
  uint8_t limitedPercent;   // share of those samples the limiter had to pull in
};
Stats stats();

}  // namespace audio
