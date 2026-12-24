#include "Net.h"
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <Preferences.h>
#include <esp_system.h>
#include "../console/Console.h"
#include "../game/Game.h"
#include "WebPage.h"

// Reported in /api/info; the Android app shows it. Bump with each release.
#define FIRMWARE_VERSION "S3 MPU 2026-12-24" GAME_VERSION_TAG

namespace net {

static WebServer *gServer = nullptr;
static BusyFn gBusy = nullptr;
static String gOtaError;
static bool gOtaStarted = false;

static char gSsid[20] = BOARD_WIFI_NAME;
static char gHost[20] = BOARD_HOST_NAME;
static String gHomeSsid;
static bool gMdnsUp = false;

// Settings: gCfg is what runs; configure() leaves the next one in gNext
static portMUX_TYPE gCfgMux = portMUX_INITIALIZER_UNLOCKED;
static WifiConfig gCfg = { true, kSecuritySetup, {0} };
static WifiConfig gNext;
static volatile bool gNextPending = false;
static uint32_t gNextAt = 0;

static WifiConfig current() {
  portENTER_CRITICAL(&gCfgMux);
  WifiConfig c = gCfg;
  portEXIT_CRITICAL(&gCfgMux);
  return c;
}
static bool inSetup() { return current().security == kSecuritySetup; }

bool validPassword(const char *pw) {
  size_t n = strlen(pw);
  if (n < 8 || n > 63) return false;
  for (size_t i = 0; i < n; i++) {
    if (pw[i] < 0x20 || pw[i] > 0x7E) return false;
  }
  return true;
}

const char *apSsid() { return gSsid; }

// ------------------------------------------------------------------ Wi-Fi
static void startWifi(const WifiConfig &c) {
  if (gMdnsUp) {
    MDNS.end();
    gMdnsUp = false;
  }
  WiFi.softAPdisconnect(true);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  if (!c.enabled) return;

  Preferences prefs;
  prefs.begin("net", true);
  gHomeSsid = prefs.getString("ssid", "");
  String pass = prefs.getString("pass", "");
  prefs.end();

  WiFi.persistent(false);
  WiFi.setHostname(gHost);
  if (gHomeSsid.length() && c.security != kSecuritySetup) {
    WiFi.mode(WIFI_AP_STA);
    WiFi.begin(gHomeSsid.c_str(), pass.c_str());
  } else {
    WiFi.mode(WIFI_AP);
  }
  const char *pw = c.security == kSecurityOpen ? nullptr
                 : c.security == kSecurityPassword ? c.apPassword
                                                   : kFactoryPassword;
  WiFi.softAP(gSsid, pw);
  gMdnsUp = MDNS.begin(gHost);
  if (gMdnsUp) MDNS.addService("http", "tcp", 80);
}

void configure(const WifiConfig &config) {
  portENTER_CRITICAL(&gCfgMux);
  gNext = config;
  gNextAt = millis();
  gNextPending = true;
  portEXIT_CRITICAL(&gCfgMux);
}

// ------------------------------------------------------------------ helpers
static String jsonText(const String &s) {
  String out = "\"";
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += "\\n";
    } else if (c >= 0x20) {
      out += c;
    }
  }
  return out + "\"";
}

static String firstLine(const String &text) {
  int n = text.indexOf('\n');
  String line = n >= 0 ? text.substring(0, n) : text;
  line.trim();
  return line;
}

static void sendJson(int code, const String &json) {
  gServer->sendHeader("Cache-Control", "no-store");
  gServer->send(code, "application/json", json);
}

static String runCommand(const String &line, uint32_t timeoutMs = 2000) {
  String reply;
  if (!console::request(line.c_str(), reply, timeoutMs)) return "ERR BUSY";
  return reply;
}

// Every call except setup answers this until the owner has chosen
static bool refuseInSetup() {
  if (!inSetup()) return false;
  sendJson(403, "{\"reply\":\"ERR SETUP\",\"setup\":true}");
  return true;
}

// ------------------------------------------------------------------ handlers
static void handleRoot() {
  gServer->sendHeader("Cache-Control", "no-store");
  gServer->send_P(200, "text/html", WEB_PAGE);
}

// GET /api/info: what the page (and the Android app) needs first
static void handleInfo() {
  WifiConfig c = current();
  bool home = (WiFi.getMode() & WIFI_STA) != 0;
  String j = "{\"ssid\":" + jsonText(gSsid) + ",\"host\":" + jsonText(String(gHost) + ".local");
  j += ",\"setup\":" + String(c.security == kSecuritySetup ? "true" : "false");
  j += ",\"open\":" + String(c.security == kSecurityOpen ? "true" : "false");
  j += ",\"home\":" + jsonText(home ? gHomeSsid : String(""));
  j += ",\"homeOk\":" + String(home && WiFi.status() == WL_CONNECTED ? "true" : "false");
  j += ",\"homeIp\":" + jsonText(home ? WiFi.localIP().toString() : String(""));
  j += ",\"version\":" + jsonText(FIRMWARE_VERSION) + "}";
  sendJson(200, j);
}

// POST /api/wifi  mode=password&pw=...  |  mode=open&accept=1  |  mode=home&ssid=...&pw=...
static void handleWifi() {
  String mode = gServer->arg("mode");
  String reply;
  if (mode == "password") {
    String pw = gServer->arg("pw");
    if (!validPassword(pw.c_str())) {
      sendJson(400, "{\"ok\":false,\"message\":\"The password must be 8 to 63 letters, digits or symbols\"}");
      return;
    }
    reply = firstLine(runCommand("APPASS " + pw));
  } else if (mode == "open") {
    if (gServer->arg("accept") != "1") {
      sendJson(400, "{\"ok\":false,\"message\":\"Accept the warning first\"}");
      return;
    }
    reply = firstLine(runCommand("APOPEN"));
  } else if (mode == "home") {
    if (refuseInSetup()) return;
    if (gBusy && gBusy()) {
      sendJson(409, "{\"ok\":false,\"message\":\"Not during a game\"}");
      return;
    }
    String ssid = gServer->arg("ssid"), pw = gServer->arg("pw");
    if (ssid.length() > 32 || pw.length() > 63) {
      sendJson(400, "{\"ok\":false,\"message\":\"Name or password too long\"}");
      return;
    }
    setHomeWifi(ssid.c_str(), pw.c_str());
    WifiConfig c = current();
    configure(c);                                   // restart Wi-Fi to join it
    sendJson(200, "{\"ok\":true,\"message\":\"Saved. Wi-Fi restarts in a moment.\"}");
    return;
  } else {
    sendJson(400, "{\"ok\":false,\"message\":\"Unknown mode\"}");
    return;
  }
  bool ok = reply == "OK";
  sendJson(ok ? 200 : 500, "{\"ok\":" + String(ok ? "true" : "false") + ",\"message\":" +
                           jsonText(ok ? String("Saved. Wi-Fi restarts in a moment.") : reply) + "}");
}

// GET /api/scan: nearby Wi-Fi networks for the home Wi-Fi picker. The scan
// runs in the background (a few seconds); until it is done the answer is
// {"busy":true} and the page asks again. Then
// {"busy":false,"nets":[{"ssid":"...","rssi":-60,"open":false},...]}
// strongest first, each name once, hidden networks left out.
static void handleScan() {
  if (refuseInSetup()) return;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) {
    sendJson(200, "{\"busy\":true}");
    return;
  }
  if (n < 0 || gServer->hasArg("start")) {      // none yet, failed, or a fresh one asked for
    WiFi.scanDelete();
    WiFi.scanNetworks(true, false);
    sendJson(200, "{\"busy\":true}");
    return;
  }
  // best signal per name
  const int kMax = 24;
  int pick[kMax], picked = 0;
  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    if (!ssid.length()) continue;
    int same = -1;
    for (int k = 0; k < picked; k++) {
      if (WiFi.SSID(pick[k]) == ssid) same = k;
    }
    if (same >= 0) {
      if (WiFi.RSSI(i) > WiFi.RSSI(pick[same])) pick[same] = i;
    } else if (picked < kMax) {
      pick[picked++] = i;
    }
  }
  for (int a = 1; a < picked; a++) {           // strongest first
    for (int b = a; b > 0 && WiFi.RSSI(pick[b]) > WiFi.RSSI(pick[b - 1]); b--) {
      int t = pick[b];
      pick[b] = pick[b - 1];
      pick[b - 1] = t;
    }
  }
  String j = "{\"busy\":false,\"nets\":[";
  for (int k = 0; k < picked; k++) {
    int i = pick[k];
    if (k) j += ",";
    j += "{\"ssid\":" + jsonText(WiFi.SSID(i)) + ",\"rssi\":" + String(WiFi.RSSI(i)) +
         ",\"open\":" + String(WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "true" : "false") + "}";
  }
  sendJson(200, j + "]}");
}

// GET /api/cmd?c=...  ->  {"reply":"first line","text":"whole reply"}
static void handleCmd() {
  if (refuseInSetup()) return;
  String c = gServer->arg("c");
  c.trim();
  if (!c.length()) {
    sendJson(400, "{\"reply\":\"ERR EMPTY\"}");
    return;
  }
  String text = runCommand(c);
  sendJson(200, "{\"reply\":" + jsonText(firstLine(text)) + ",\"text\":" + jsonText(text) + "}");
}

// GET /api/state[?since=n]: machine state, switch closures and other event
// lines since cursor n (no n = from now on)
static void handleState() {
  if (refuseInSetup()) return;
  String state = firstLine(runCommand("STATE", 500));
  uint32_t cursor = gServer->hasArg("since") ? (uint32_t)strtoul(gServer->arg("since").c_str(), nullptr, 10)
                                             : console::logEnd();
  String log = console::readLog(cursor);

  String j = "{\"link\":";
  // "STATE m llllllllllllllll ssssssssssssssss f"
  if (state.startsWith("STATE ") && state.length() > 42) {
    j += "true,\"mode\":\"" + state.substring(6, 7) + "\",\"lamps\":\"" + state.substring(8, 24) +
         "\",\"switches\":\"" + state.substring(25, 41) + "\",\"flags\":" + String(state.substring(42).toInt());
  } else {
    j += "false,\"reply\":" + jsonText(state);
  }
  j += ",\"seq\":" + String(cursor) + ",\"events\":[";
  String lines = "";
  bool firstEv = true, firstLog = true;
  int start = 0;
  while (start < (int)log.length()) {
    int end = log.indexOf('\n', start);
    if (end < 0) end = log.length();
    String line = log.substring(start, end);
    start = end + 1;
    if (!line.length()) continue;
    if (line.startsWith("SW ")) {
      if (!firstEv) j += ",";
      j += "{\"sw\":" + String(line.substring(3).toInt()) + "}";
      firstEv = false;
    } else {
      if (!firstLog) lines += ",";
      lines += jsonText(line);
      firstLog = false;
    }
  }
  j += "],\"log\":[" + lines + "]}";
  sendJson(200, j);
}

// GET /api/audits -> {"ok":true,"values":[...]}
static void handleAudits() {
  if (refuseInSetup()) return;
  String reply = firstLine(runCommand("AUDITS"));
  if (!reply.startsWith("AUDITS ")) {
    sendJson(200, "{\"ok\":false,\"reply\":" + jsonText(reply) + "}");
    return;
  }
  String values = reply.substring(7);
  values.trim();
  values.replace(' ', ',');
  sendJson(200, "{\"ok\":true,\"values\":[" + values + "]}");
}

// Firmware update. Refused during a game; otherwise the machine is put in
// a safe state first (OTA command: coils off, I/O board held in reset),
// because flash writes stall the I/O task.
static void handleUpdateChunk() {
  HTTPUpload &up = gServer->upload();
  if (up.status == UPLOAD_FILE_START) {
    gOtaError = "";
    gOtaStarted = false;
    if (inSetup()) {
      gOtaError = "finish the Wi-Fi setup first";
      return;
    }
    if (gBusy && gBusy()) {
      gOtaError = "game in progress";
      return;
    }
    runCommand("OTA", 1000);
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      gOtaError = Update.errorString();
      return;
    }
    gOtaStarted = true;
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (gOtaStarted && Update.write(up.buf, up.currentSize) != up.currentSize) gOtaError = Update.errorString();
  } else if (up.status == UPLOAD_FILE_END) {
    if (gOtaStarted && !Update.end(true)) gOtaError = Update.errorString();
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    if (gOtaStarted) Update.abort();
    gOtaError = "aborted";
  }
}

static void handleUpdateDone() {
  if (gOtaError.length() || !gOtaStarted) {
    sendJson(500, "{\"ok\":false,\"message\":" + jsonText(gOtaError.length() ? gOtaError : String("no file")) + "}");
    if (gOtaStarted) runCommand("OTA 0", 1000);
    return;
  }
  sendJson(200, "{\"ok\":true,\"message\":\"Updated, restarting\"}");
  delay(500);
  ESP.restart();
}

// ------------------------------------------------------------------ task
static void netTask(void *) {
  startWifi(current());

  gServer = new WebServer(80);
  gServer->on("/", handleRoot);
  gServer->on("/api/info", handleInfo);
  gServer->on("/api/wifi", HTTP_POST, handleWifi);
  gServer->on("/api/cmd", handleCmd);
  gServer->on("/api/scan", handleScan);
  gServer->on("/api/state", handleState);
  gServer->on("/api/audits", handleAudits);
  gServer->on("/update", HTTP_POST, handleUpdateDone, handleUpdateChunk);
  gServer->onNotFound([]() { gServer->send(404, "text/plain", "Not found\n"); });
  gServer->begin();

  for (;;) {
    gServer->handleClient();
    // New Wi-Fi settings: wait a second so the reply that asked for them
    // reaches the phone, then restart the radio with them
    if (gNextPending && (millis() - gNextAt) > 1000) {
      portENTER_CRITICAL(&gCfgMux);
      gCfg = gNext;
      gNextPending = false;
      portEXIT_CRITICAL(&gCfgMux);
      startWifi(gCfg);
    }
    vTaskDelay(2);
  }
}

void begin(BusyFn gameRunning, const WifiConfig &config) {
  gBusy = gameRunning;
  gCfg = config;
  uint8_t mac[6];
  esp_efuse_mac_get_default(mac);
  snprintf(gSsid, sizeof(gSsid), BOARD_WIFI_NAME "-%02X%02X", mac[4], mac[5]);
  snprintf(gHost, sizeof(gHost), BOARD_HOST_NAME "-%02x%02x", mac[4], mac[5]);
  xTaskCreatePinnedToCore(netTask, "net", 8192, nullptr, 1, nullptr, 0);
}

void setHomeWifi(const char *ssid, const char *password) {
  Preferences prefs;
  prefs.begin("net", false);
  prefs.putString("ssid", ssid ? ssid : "");
  prefs.putString("pass", password ? password : "");
  prefs.end();
}

void printStatus(Print &out) {
  WifiConfig c = current();
  if (!c.enabled) {
    out.println(F("Wi-Fi off (SW4-6)"));
    return;
  }
  out.printf("Wi-Fi AP %s %s (%s)", gSsid, WiFi.softAPIP().toString().c_str(),
             c.security == kSecuritySetup ? "first-time setup, password " BOARD_FACTORY_PW
             : c.security == kSecurityOpen ? "open" : "password set");
  if (WiFi.getMode() & WIFI_STA) {
    out.printf(" | home %s %s %s", gHomeSsid.c_str(), WiFi.status() == WL_CONNECTED ? "connected" : "not connected",
               WiFi.localIP().toString().c_str());
  }
  out.printf(" | %s.local\n", gHost);
}

}  // namespace net
