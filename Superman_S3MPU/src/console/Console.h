/**************************************************************************
    Console.h - one line-command channel for the USB-C serial port, the
    J14 UART and the web page.

    Commands are executed in loop() (the game's context) by the handler set
    with console::setHandler(), so they never race the game. The web
    server (core 0) posts a line with console::request() and gets the
    reply text back. Unasked lines (switch closures in remote test, bench
    reports) go out with console::event() to the serial ports and to a
    small log the web page polls.
 **************************************************************************/
#pragma once
#include <Arduino.h>

namespace console {

typedef void (*Handler)(char *line, Print &out);

class StringPrint : public Print {
 public:
  String text;
  size_t write(uint8_t c) override {
    text += (char)c;
    return 1;
  }
};

void begin();
// The USB-C port as a text output. While something else owns the port (MPF
// mode: its binary protocol) this is the J14 UART instead, and the console
// neither reads nor writes USB. Use it for every message printed outside
// the game rules; never print to Serial directly from code MPF mode runs.
Print &usb();
void setUsbText(bool on);                     // default on
void setHandler(Handler h);
void poll();                                  // loop(): serial lines + web requests

void event(const char *line);                 // any task
void eventf(const char *fmt, ...);

// web side (core 0): run a command in loop() and wait for its reply
bool request(const char *line, String &reply, uint32_t timeoutMs = 1000);
// web side: log lines after `cursor` (updated); returns the new text
String readLog(uint32_t &cursor);
uint32_t logEnd();                            // cursor for "from now on"

}  // namespace console
