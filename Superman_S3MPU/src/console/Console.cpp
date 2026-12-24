#include "Console.h"
#include <stdarg.h>
#include "../hw/BoardPins.h"

namespace console {

static Handler gHandler = nullptr;

// ---- serial line buffers
struct LineIn {
  Stream *port;
  char buf[96];
  uint8_t len;
};
static LineIn gIn[2];
static uint8_t gNumIn = 0;
static volatile bool gUsbText = true;

class NullPrint : public Print {
 public:
  size_t write(uint8_t) override { return 1; }
};
static NullPrint gNull;

void setUsbText(bool on) { gUsbText = on; }

Print &usb() {
  if (gUsbText) return Serial;
  if (gNumIn == 2) return *gIn[1].port;
  return gNull;
}

// ---- web request slot
static SemaphoreHandle_t gReqLock = nullptr;    // one web request at a time
static SemaphoreHandle_t gReqDone = nullptr;
static volatile bool gReqPending = false;
static char gReqLine[96];
static String gReqReply;

// ---- event log for the web page
#define LOG_SIZE 4096
static char gLog[LOG_SIZE];
static uint32_t gLogEnd = 0;                    // total bytes ever written
static portMUX_TYPE gLogMux = portMUX_INITIALIZER_UNLOCKED;

void begin() {
  gReqLock = xSemaphoreCreateMutex();
  gReqDone = xSemaphoreCreateBinary();
  gIn[0] = { &Serial, {0}, 0 };
#if ARDUINO_USB_CDC_ON_BOOT
  Serial0.begin(115200, SERIAL_8N1, pins::kUart0Rx, pins::kUart0Tx);   // J14
  gIn[1] = { &Serial0, {0}, 0 };
  gNumIn = 2;
#else
  gNumIn = 1;
#endif
}

void setHandler(Handler h) { gHandler = h; }

static void run(char *line, Print &out) {
  while (*line == ' ') line++;
  for (char *p = line; *p; p++) {               // upper-case the command word only
    if (*p == ' ') break;
    if (*p >= 'a' && *p <= 'z') *p -= 32;
  }
  if (*line && gHandler) gHandler(line, out);
}

void poll() {
  for (uint8_t i = 0; i < gNumIn; i++) {
    LineIn &in = gIn[i];
    if (i == 0 && !gUsbText) continue;          // the port belongs to MPF
    while (in.port->available()) {
      char c = (char)in.port->read();
      if (c == '\r') continue;
      if (c == '\n') {
        in.buf[in.len] = 0;
        if (in.len) run(in.buf, *in.port);
        in.len = 0;
      } else if (in.len < sizeof(in.buf) - 1) {
        in.buf[in.len++] = c;
      } else {
        in.len = 0;                             // over-long garbage: drop it
      }
    }
  }
  if (gReqPending) {
    StringPrint out;
    run(gReqLine, out);
    gReqReply = out.text;
    gReqPending = false;
    xSemaphoreGive(gReqDone);
  }
}

static void logAppend(const char *line) {
  portENTER_CRITICAL(&gLogMux);
  for (const char *p = line; *p; p++) gLog[(gLogEnd++) % LOG_SIZE] = *p;
  gLog[(gLogEnd++) % LOG_SIZE] = '\n';
  portEXIT_CRITICAL(&gLogMux);
}

void event(const char *line) {
  for (uint8_t i = 0; i < gNumIn; i++) {
    if (i == 0 && !gUsbText) continue;
    if (gIn[i].port == &Serial || gIn[i].port->availableForWrite() > (int)strlen(line) + 2) {
      Print *p = gIn[i].port;
      p->println(line);
    }
  }
  logAppend(line);
}

void eventf(const char *fmt, ...) {
  char buf[128];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  event(buf);
}

bool request(const char *line, String &reply, uint32_t timeoutMs) {
  if (!gReqLock || xSemaphoreTake(gReqLock, pdMS_TO_TICKS(timeoutMs)) != pdTRUE) return false;
  xSemaphoreTake(gReqDone, 0);                  // clear a stale give
  strncpy(gReqLine, line, sizeof(gReqLine) - 1);
  gReqLine[sizeof(gReqLine) - 1] = 0;
  gReqPending = true;
  bool ok = xSemaphoreTake(gReqDone, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
  if (ok) reply = gReqReply;
  else gReqPending = false;                     // loop() is stuck: give up
  xSemaphoreGive(gReqLock);
  return ok;
}

uint32_t logEnd() {
  portENTER_CRITICAL(&gLogMux);
  uint32_t end = gLogEnd;
  portEXIT_CRITICAL(&gLogMux);
  return end;
}

String readLog(uint32_t &cursor) {
  String out;
  portENTER_CRITICAL(&gLogMux);
  uint32_t end = gLogEnd;
  portEXIT_CRITICAL(&gLogMux);
  if ((int32_t)(end - cursor) < 0) cursor = end;           // cursor from before a restart
  if (end - cursor > LOG_SIZE - 64) cursor = end - (LOG_SIZE - 64);
  out.reserve(end - cursor);
  for (; cursor != end; cursor++) out += gLog[cursor % LOG_SIZE];
  return out;
}

}  // namespace console
