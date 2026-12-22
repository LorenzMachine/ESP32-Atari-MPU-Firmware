/**************************************************************************
    Net.h - Wi-Fi, the phone page and OTA updates (core 0).

    Hotspot "Superman-XXXX" (XXXX = the end of the board's MAC address, so
    two machines in one room don't clash), page at http://192.168.4.1.
    If home Wi-Fi is set, the board also joins it as
    http://superman-xxxx.local.

    First-time setup: until the owner has chosen, the hotspot uses the
    factory password "superman" and the page only offers the setup screen:
    set a password, or leave the hotspot open after accepting a warning.
    Every other API call answers "ERR SETUP" until then.

    The Wi-Fi settings are kept by the sketch (in the settings store) and
    handed over with configure(); the network task applies them.
 **************************************************************************/
#pragma once
#include <Arduino.h>

namespace net {

typedef bool (*BusyFn)();      // true while a game runs (blocks OTA)

enum Security : uint8_t {
  kSecuritySetup = 0,          // factory: password "superman", setup screen only
  kSecurityPassword = 1,       // the owner's password
  kSecurityOpen = 2,           // no password, warning accepted
};

struct WifiConfig {
  bool enabled;                // false = radio off (SW4-6 OFF)
  uint8_t security;            // Security
  char apPassword[64];         // kSecurityPassword: 8-63 characters
};

constexpr const char *kFactoryPassword = "superman";

void begin(BusyFn gameRunning, const WifiConfig &config);
void configure(const WifiConfig &config);   // from loop(); applied ~1 s later
bool validPassword(const char *pw);         // 8-63 printable ASCII characters
const char *apSsid();                       // "Superman-XXXX"
void setHomeWifi(const char *ssid, const char *password);   // saved; empty ssid = off
void printStatus(Print &out);

}  // namespace net
