/*
 * =========================================================================
 * SkyhawkConnect Enterprise — 7/24 ESP32-C3 Super Mini / ESP32 LAN & Power Bridge
 * Version: 1.0.0.0 | Developer: Oktay Bedel (Bedel Software)
 * GitHub Firmware Hub: https://github.com/Oktaybaba2/SkyhawkConnect-Firmware
 * =========================================================================
 *
 * Tam Donanim Uyumu:
 *   - ESP32-C3 Super Mini (Otomatik: BOOT=GPIO9, Mavi LED=GPIO8 Active-LOW, WiFi Sleep OFF)
 *   - Standart ESP32 DevKit (Otomatik: BOOT=GPIO0, Mavi LED=GPIO2, Role=GPIO4)
 *   - Kablolu WT32-ETH01 LAN8720 (USE_WT32_ETH01 = 1 yapilirsa)
 *
 * Ozellikler:
 *   - Harici kutuphane gerektirmez (ESP32 Arduino Core yerlesik kutuphaneleri).
 *   - Hem AP Kurulum ("Skyhawk-Bridge" -> 192.168.4.1) hem 7/24 Yerel Ag
 *     Web Paneli (http://192.168.x.x ve http://skyhawk-bridge.local).
 *   - Wi-Fi & Statik IP, Panel Sifresi, Kayitli 10 Cihaz (NVS kalici),
 *     Yerel Ag Skyhawk PC tarayici (/api/lan_identity), WoL ve GPIO Role kontrolu.
 *   - GitHub Releases & Bulut uzerinden Kablosuz OTA (.bin) guncelleme + Web UI .bin yukleme!
 */

#define USE_WT32_ETH01 0
#ifndef USE_OLED_042
#define USE_OLED_042 0
#endif

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WiFiUdp.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <ESPmDNS.h>
#include <Update.h>
#if USE_OLED_042
#include <Wire.h>
#include <U8g2lib.h>
#endif

#if USE_WT32_ETH01
  #define ETH_CLK_MODE ETH_CLOCK_GPIO0_IN
  #define ETH_POWER_PIN 16
  #define ETH_TYPE ETH_PHY_LAN8720
  #define ETH_ADDR 1
  #define ETH_MDC_PIN 23
  #define ETH_MDIO_PIN 18
  #include <ETH.h>
#endif

#if CONFIG_IDF_TARGET_ESP32C3
  #if USE_OLED_042
    #define BOARD_TAG          "esp32c3_oled"
    #define OLED_SDA_PIN       5
    #define OLED_SCL_PIN       6
  #else
    #define BOARD_TAG          "esp32c3"
  #endif
  #define BOOT_BTN_PIN         9
  #define STATUS_LED_PIN       8
  #define STATUS_LED_ACTIVE_LO 1
  #define DEFAULT_RELAY_PIN    4
#else
  #define BOARD_TAG            "esp32"
  #define BOOT_BTN_PIN         0
  #define STATUS_LED_PIN       2
  #define STATUS_LED_ACTIVE_LO 0
  #define DEFAULT_RELAY_PIN    4
#endif

static const char* DEFAULT_API_BASE = "https://skyhawk-connect-api.vercel.app";
static const char* FW_VERSION       = "1.0.0.0";
static const int   MAX_SAVED_DEVS   = 10;

// Kalici NVS Yapilandirma
String cfgSsid       = "";
String cfgPass       = "";
String cfgDeviceId   = "";
String cfgSecret     = "";
String cfgName       = "Isyeri ESP32-C3 Koprusu";
String cfgApiBase    = DEFAULT_API_BASE;
String cfgWebPass    = "";
int    cfgRelayPin   = DEFAULT_RELAY_PIN;
int    cfgPulseMs    = 600;
bool   cfgActiveLow  = false;
bool   cfgStaticOn   = false;
String cfgStaticIp   = "";
String cfgGateway    = "";
String cfgSubnet     = "255.255.255.0";
String cfgDns        = "8.8.8.8";

struct SavedLanDevice {
  String name;
  String mac;
  String ip;
  int    port;
};
SavedLanDevice savedDevices[MAX_SAVED_DEVS];
int savedDeviceCount = 0;

Preferences prefs;
WebServer   webServer(80);
DNSServer   dnsServer;
WiFiUDP     wolUdp;

bool          apSetupMode   = false;
bool          ethConnected  = false;
bool          cloudOk       = false;
String        lastCloudMsg  = "Baslatiliyor...";
unsigned long lastHbMs      = 0;
unsigned long lastBlinkMs   = 0;
bool          ledState      = false;
unsigned long bootHoldStart = 0;
bool          bootPortalTriggered = false;
bool          bootHardResetDone   = false;
volatile bool otaInProgress = false;
unsigned long wolTriggerCount = 0;

#if USE_OLED_042
U8G2_SSD1306_72X40_ER_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE, OLED_SCL_PIN, OLED_SDA_PIN);
bool          oledReady        = false;
bool          oledAsleep       = false;
int           oledPage         = 0;
unsigned long oledLastSwapMs   = 0;
unsigned long oledLastWakeMs   = 0;
unsigned long oledLastDrawMs   = 0;
unsigned long oledEventUntilMs = 0;
String        oledEvtTitle     = "";
String        oledEvtLine1     = "";
String        oledEvtLine2     = "";
int           oledOtaPct       = -1;

String fitOled(String s, int maxChars = 12) {
  s.replace("ı", "i"); s.replace("İ", "I");
  s.replace("ğ", "g"); s.replace("Ğ", "G");
  s.replace("ü", "u"); s.replace("Ü", "U");
  s.replace("ş", "s"); s.replace("Ş", "S");
  s.replace("ö", "o"); s.replace("Ö", "O");
  s.replace("ç", "c"); s.replace("Ç", "C");
  if ((int)s.length() > maxChars) return s.substring(0, maxChars);
  return s;
}

void oledWake() {
  if (!oledReady) return;
  oledLastWakeMs = millis();
  if (oledAsleep) {
    oledAsleep = false;
    u8g2.setPowerSave(0);
  }
}

void oledNotifyEvent(const String& title, const String& l1, const String& l2, unsigned long holdMs = 4000) {
  if (!oledReady) return;
  oledWake();
  oledEvtTitle = fitOled(title, 12);
  oledEvtLine1 = fitOled(l1, 13);
  oledEvtLine2 = fitOled(l2, 13);
  oledEventUntilMs = millis() + holdMs;
  oledLastDrawMs = 0;
}

void oledDrawSignalBars(int x, int y, int rssi) {
  int bars = 0;
  if (rssi > -58) bars = 4;
  else if (rssi > -68) bars = 3;
  else if (rssi > -78) bars = 2;
  else if (rssi > -92) bars = 1;
  for (int i = 0; i < 4; i++) {
    int h = (i + 1) * 2;
    if (i < bars) u8g2.drawBox(x + i * 3, y + (8 - h), 2, h);
    else u8g2.drawPixel(x + i * 3, y + 7);
  }
}

void oledRenderImmediate(const String& t, const String& l1, const String& l2, int progPct = -1) {
  if (!oledReady) return;
  oledWake();
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(0, 9, fitOled(t, 12).c_str());
  u8g2.drawHLine(0, 11, 72);
  u8g2.drawStr(0, 22, fitOled(l1, 12).c_str());
  if (progPct >= 0) {
    u8g2.drawFrame(0, 27, 72, 10);
    int w = constrain((progPct * 68) / 100, 0, 68);
    if (w > 0) u8g2.drawBox(2, 29, w, 6);
  } else {
    u8g2.drawStr(0, 35, fitOled(l2, 12).c_str());
  }
  u8g2.sendBuffer();
}

void initOled() {
  Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
  Wire.beginTransmission(0x3C);
  if (Wire.endTransmission() != 0) {
    oledReady = false;
    Serial.println("[OLED] 0x3C ekran bulunamadi, ekransiz devam ediliyor.");
    return;
  }
  u8g2.begin();
  u8g2.setContrast(175);
  u8g2.setBusClock(400000);
  oledReady = true;
  oledAsleep = false;
  oledLastWakeMs = millis();
  oledRenderImmediate("SKYHAWK", "ESP32-C3", String("v") + FW_VERSION);
  delay(900);
  Serial.println("[OLED] 0.42 72x40 OLED aktif (GPIO5/6).");
}

void updateOled() {
  if (!oledReady) return;
  unsigned long now = millis();

  // Hold gesture countdown overlay (3s..10s -> Factory Reset countdown)
  if (bootHoldStart > 0 && !bootHardResetDone) {
    unsigned long held = now - bootHoldStart;
    if (held >= 3000) {
      int rem = max(0, (int)((10000 - held + 999) / 1000));
      int pct = constrain((int)((held * 100UL) / 10000UL), 0, 100);
      if (now - oledLastDrawMs >= 180) {
        oledLastDrawMs = now;
        oledRenderImmediate("FABRIKA AYAR", "Kaldi: " + String(rem) + "sn", "", pct);
      }
      return;
    }
  }

  // Auto-sleep after 3 minutes idle (unless AP setup or OTA or active event) to prevent OLED burn-in
  if (!apSetupMode && !otaInProgress && oledEventUntilMs < now && (now - oledLastWakeMs >= 180000UL)) {
    if (!oledAsleep) {
      oledAsleep = true;
      u8g2.setPowerSave(1);
    }
    return;
  }

  if (now - oledLastDrawMs < 500) return;
  oledLastDrawMs = now;

  // Priority event screen
  if (oledEventUntilMs > now && oledEvtTitle.length() > 0) {
    oledRenderImmediate(oledEvtTitle, oledEvtLine1, oledEvtLine2, oledOtaPct);
    return;
  }
  oledOtaPct = -1;

  if (apSetupMode) {
    oledRenderImmediate("KURULUM MOD", "Skyhawk-Brdg", "192.168.4.1");
    return;
  }

  if (now - oledLastSwapMs >= 4500) {
    oledLastSwapMs = now;
    oledPage = (oledPage + 1) % 3;
  }

  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tf);
  if (oledPage == 0) {
    u8g2.drawStr(0, 9, cloudOk ? "BULUT OK" : "BEKLIYOR");
    oledDrawSignalBars(58, 1, WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : -100);
    u8g2.drawHLine(0, 12, 72);
    String idStr = cfgDeviceId.length() >= 5 ? cfgDeviceId : "ID BEKLENIY";
    u8g2.drawStr(0, 24, fitOled(idStr, 12).c_str());
    long nextSec = max(0L, (long)((60000L - (long)(now - lastHbMs)) / 1000L));
    String sub = WiFi.status() == WL_CONNECTED
      ? (String(WiFi.RSSI()) + "dBm " + String(nextSec) + "s")
      : "WiFi Yok";
    u8g2.drawStr(0, 37, fitOled(sub, 12).c_str());
  } else if (oledPage == 1) {
    u8g2.drawStr(0, 9, "YEREL AG IP");
    u8g2.drawHLine(0, 12, 72);
    String ip = getCurrentLocalIp();
    if (ip.length() == 0) ip = "Baglaniyor";
    u8g2.setFont(u8g2_font_5x7_tf);
    u8g2.drawStr(0, 24, fitOled(ip, 14).c_str());
    u8g2.setFont(u8g2_font_6x10_tf);
    u8g2.drawStr(0, 37, fitOled(String("v") + FW_VERSION, 12).c_str());
  } else {
    u8g2.drawStr(0, 9, "KOPRU OZET");
    u8g2.drawHLine(0, 12, 72);
    u8g2.drawStr(0, 24, fitOled("PC:" + String(savedDeviceCount) + " WOL:" + String(wolTriggerCount), 12).c_str());
    unsigned long upSec = now / 1000UL;
    unsigned long hrs = upSec / 3600UL;
    unsigned long mins = (upSec % 3600UL) / 60UL;
    String upTxt = hrs >= 24 ? ("UP:" + String(hrs / 24) + "g " + String(hrs % 24) + "s") : ("UP:" + String(hrs) + "s " + String(mins) + "d");
    u8g2.drawStr(0, 37, fitOled(upTxt, 12).c_str());
  }
  u8g2.sendBuffer();
}
#else
inline void oledWake() {}
inline void oledNotifyEvent(const String&, const String&, const String&, unsigned long = 4000) {}
inline void oledRenderImmediate(const String&, const String&, const String&, int = -1) {}
inline void initOled() {}
inline void updateOled() {}
#endif

// -------------------------------------------------------------------------
// Donanim LED, Role & JSON Yardimcilari
// -------------------------------------------------------------------------

void setStatusLed(bool on) {
  pinMode(STATUS_LED_PIN, OUTPUT);
  bool level = STATUS_LED_ACTIVE_LO ? !on : on;
  digitalWrite(STATUS_LED_PIN, level ? HIGH : LOW);
}

void setRelayActive(int pin, bool active) {
  if (pin < 0 || pin > 48) return;
  pinMode(pin, OUTPUT);
  bool level = cfgActiveLow ? !active : active;
  digitalWrite(pin, level ? HIGH : LOW);
}

void triggerHardwarePowerButton(int pin, unsigned long durationMs) {
  if (durationMs < 150) durationMs = 150;
  if (durationMs > 8000) durationMs = 8000;
  Serial.printf("[Relay] GPIO %d tetikleniyor (%lu ms)...\n", pin, durationMs);
  oledNotifyEvent("GUC TETIK!", "GPIO " + String(pin), String(durationMs) + " ms", 4000);
#if USE_OLED_042
  oledRenderImmediate("GUC TETIK!", "GPIO " + String(pin), String(durationMs) + " ms");
#endif
  setRelayActive(pin, true);
  unsigned long start = millis();
  while (millis() - start < durationMs) {
    setStatusLed(((millis() / 80) % 2) == 0);
    delay(20);
  }
  setRelayActive(pin, false);
  setStatusLed(false);
  Serial.println("[Relay] Tamamlandi.");
}

String jsonEscape(const String& s) {
  String out;
  out.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') continue;
    else out += c;
  }
  return out;
}

bool hasJsonKey(const String& obj, const String& key) {
  return obj.indexOf("\"" + key + "\"") >= 0;
}

String extractJsonString(const String& obj, const String& key) {
  String pat = "\"" + key + "\"";
  int kpos = obj.indexOf(pat);
  if (kpos < 0) return "";
  int colon = obj.indexOf(':', kpos + pat.length());
  if (colon < 0) return "";
  int i = colon + 1;
  while (i < (int)obj.length() && (obj[i] == ' ' || obj[i] == '\t')) i++;
  if (i >= (int)obj.length() || obj[i] != '"') return "";
  i++;
  String val;
  while (i < (int)obj.length()) {
    char c = obj[i++];
    if (c == '\\' && i < (int)obj.length()) val += obj[i++];
    else if (c == '"') break;
    else val += c;
  }
  return val;
}

long extractJsonInt(const String& obj, const String& key, long defVal) {
  String pat = "\"" + key + "\"";
  int kpos = obj.indexOf(pat);
  if (kpos < 0) return defVal;
  int colon = obj.indexOf(':', kpos + pat.length());
  if (colon < 0) return defVal;
  int i = colon + 1;
  while (i < (int)obj.length() && (obj[i] == ' ' || obj[i] == '\t')) i++;
  String numStr;
  while (i < (int)obj.length() && (isDigit(obj[i]) || obj[i] == '-')) numStr += obj[i++];
  return numStr.length() > 0 ? numStr.toInt() : defVal;
}

bool extractJsonBool(const String& obj, const String& key, bool defVal) {
  String pat = "\"" + key + "\"";
  int kpos = obj.indexOf(pat);
  if (kpos < 0) return defVal;
  int colon = obj.indexOf(':', kpos + pat.length());
  if (colon < 0) return defVal;
  String tail = obj.substring(colon + 1, min((int)obj.length(), colon + 12));
  tail.trim();
  if (tail.startsWith("true")) return true;
  if (tail.startsWith("false")) return false;
  return defVal;
}

String extractJsonObject(const String& body, const String& key) {
  String pat = "\"" + key + "\"";
  int kpos = body.indexOf(pat);
  if (kpos < 0) return "";
  int openBr = body.indexOf('{', kpos + pat.length());
  if (openBr < 0) return "";
  int colon = body.indexOf(':', kpos + pat.length());
  if (colon < 0) return "";
  String between = body.substring(colon + 1, openBr);
  between.trim();
  if (between.length() > 0) return ""; // null vb.
  int depth = 0;
  bool inStr = false;
  for (int i = openBr; i < (int)body.length(); i++) {
    char c = body[i];
    if (c == '"' && (i == 0 || body[i - 1] != '\\')) inStr = !inStr;
    if (inStr) continue;
    if (c == '{') depth++;
    else if (c == '}') {
      depth--;
      if (depth == 0) return body.substring(openBr, i + 1);
    }
  }
  return "";
}

String extractJsonArrayBody(const String& body, const String& arrayKey) {
  String pat = "\"" + arrayKey + "\"";
  int kpos = body.indexOf(pat);
  if (kpos < 0) return "";
  int openBr = body.indexOf('[', kpos + pat.length());
  if (openBr < 0) return "";
  int depth = 0;
  bool inStr = false;
  for (int i = openBr; i < (int)body.length(); i++) {
    char c = body[i];
    if (c == '"' && (i == 0 || body[i - 1] != '\\')) inStr = !inStr;
    if (inStr) continue;
    if (c == '[') depth++;
    else if (c == ']') {
      depth--;
      if (depth == 0) return body.substring(openBr + 1, i);
    }
  }
  return "";
}

// -------------------------------------------------------------------------
// Ag Bilgisi & Wake-on-LAN Magic Packet
// -------------------------------------------------------------------------

bool parseMacBytes(const String& macStr, uint8_t mac[6]) {
  String hex;
  for (size_t i = 0; i < macStr.length(); i++) {
    if (isHexadecimalDigit(macStr[i])) hex += macStr[i];
  }
  if (hex.length() != 12) return false;
  for (int i = 0; i < 6; i++) {
    mac[i] = (uint8_t)strtoul(hex.substring(i * 2, i * 2 + 2).c_str(), nullptr, 16);
  }
  return true;
}

String formatCleanMac(const String& raw) {
  String hex;
  for (size_t i = 0; i < raw.length(); i++) {
    if (isHexadecimalDigit(raw[i])) hex += (char)toupper(raw[i]);
  }
  if (hex.length() != 12) return "";
  String out;
  for (int i = 0; i < 12; i += 2) {
    if (i > 0) out += ":";
    out += hex.substring(i, i + 2);
  }
  return out;
}

String getCurrentLocalIp() {
#if USE_WT32_ETH01
  return ethConnected ? ETH.localIP().toString() : "";
#else
  return WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "";
#endif
}

String getCurrentMac() {
#if USE_WT32_ETH01
  return ETH.macAddress();
#else
  return WiFi.macAddress();
#endif
}

String computeSubnetBroadcast() {
#if USE_WT32_ETH01
  IPAddress ip = ETH.localIP();
  IPAddress mask = ETH.subnetMask();
#else
  IPAddress ip = WiFi.localIP();
  IPAddress mask = WiFi.subnetMask();
#endif
  IPAddress bcast(
    (ip[0] & mask[0]) | (~mask[0] & 0xFF),
    (ip[1] & mask[1]) | (~mask[1] & 0xFF),
    (ip[2] & mask[2]) | (~mask[2] & 0xFF),
    (ip[3] & mask[3]) | (~mask[3] & 0xFF)
  );
  return bcast.toString();
}

bool sendWolMagicPacket(const String& macStr, const String& extraBcast, int port, String& outTargetsJson) {
  uint8_t mac[6];
  if (!parseMacBytes(macStr, mac)) return false;

  uint8_t pkt[102];
  for (int i = 0; i < 6; i++) pkt[i] = 0xFF;
  for (int i = 0; i < 16; i++) memcpy(&pkt[6 + i * 6], mac, 6);

  if (port <= 0 || port > 65535) port = 9;
  String targets[3];
  int tCount = 0;
  targets[tCount++] = "255.255.255.255";
  String subBcast = computeSubnetBroadcast();
  if (subBcast.length() >= 7 && subBcast != "255.255.255.255") targets[tCount++] = subBcast;
  if (extraBcast.length() >= 7 && extraBcast != subBcast && extraBcast != "255.255.255.255") targets[tCount++] = extraBcast;

  int sentCount = 0;
  outTargetsJson = "[";
  bool firstT = true;
  for (int t = 0; t < tCount; t++) {
    IPAddress dst;
    if (!dst.fromString(targets[t])) continue;
    int ports[2] = { port, (port == 9 ? 7 : 9) };
    for (int pi = 0; pi < 2; pi++) {
      for (int burst = 0; burst < 2; burst++) {
        wolUdp.beginPacket(dst, ports[pi]);
        wolUdp.write(pkt, sizeof(pkt));
        if (wolUdp.endPacket() == 1) sentCount++;
        delay(6);
      }
    }
    if (!firstT) outTargetsJson += ",";
    outTargetsJson += "\"" + targets[t] + ":" + String(port) + "\"";
    firstT = false;
  }
  outTargetsJson += "]";
  Serial.printf("[WoL] MAC=%s -> %d paket gonderildi\n", macStr.c_str(), sentCount);
  return sentCount > 0;
}

// -------------------------------------------------------------------------
// NVS Ayar & Cihaz Listesi Saklama
// -------------------------------------------------------------------------

void loadSavedDevicesFromPrefs() {
  savedDeviceCount = 0;
  prefs.begin("skydev", true);
  int cnt = prefs.getInt("count", 0);
  if (cnt < 0) cnt = 0;
  if (cnt > MAX_SAVED_DEVS) cnt = MAX_SAVED_DEVS;
  for (int i = 0; i < cnt; i++) {
    String key = "d" + String(i);
    String line = prefs.getString(key.c_str(), "");
    int p1 = line.indexOf('|');
    int p2 = line.indexOf('|', p1 + 1);
    int p3 = line.indexOf('|', p2 + 1);
    if (p1 > 0 && p2 > p1) {
      savedDevices[savedDeviceCount].name = line.substring(0, p1);
      savedDevices[savedDeviceCount].mac  = line.substring(p1 + 1, p2);
      savedDevices[savedDeviceCount].ip   = (p3 > p2) ? line.substring(p2 + 1, p3) : line.substring(p2 + 1);
      savedDevices[savedDeviceCount].port = (p3 > p2) ? line.substring(p3 + 1).toInt() : 9;
      if (savedDevices[savedDeviceCount].port <= 0) savedDevices[savedDeviceCount].port = 9;
      savedDeviceCount++;
    }
  }
  prefs.end();
}

void saveSavedDevicesToPrefs() {
  prefs.begin("skydev", false);
  prefs.putInt("count", savedDeviceCount);
  for (int i = 0; i < savedDeviceCount; i++) {
    String key = "d" + String(i);
    String val = savedDevices[i].name + "|" + savedDevices[i].mac + "|" + savedDevices[i].ip + "|" + String(savedDevices[i].port);
    prefs.putString(key.c_str(), val);
  }
  prefs.end();
}

void loadConfig() {
  prefs.begin("skyhawk", true);
  cfgSsid      = prefs.getString("ssid", cfgSsid);
  cfgPass      = prefs.getString("pass", cfgPass);
  cfgDeviceId  = prefs.getString("dev_id", cfgDeviceId);
  cfgSecret    = prefs.getString("dev_sec", cfgSecret);
  cfgName      = prefs.getString("dev_name", cfgName);
  cfgApiBase   = prefs.getString("api_base", cfgApiBase);
  cfgWebPass   = prefs.getString("web_pass", cfgWebPass);
  cfgRelayPin  = prefs.getInt("relay_pin", cfgRelayPin);
  cfgPulseMs   = prefs.getInt("pulse_ms", cfgPulseMs);
  cfgActiveLow = prefs.getBool("active_low", cfgActiveLow);
  cfgStaticOn  = prefs.getBool("st_on", false);
  cfgStaticIp  = prefs.getString("st_ip", "");
  cfgGateway   = prefs.getString("st_gw", "");
  cfgSubnet    = prefs.getString("st_sub", "255.255.255.0");
  cfgDns       = prefs.getString("st_dns", "8.8.8.8");
  prefs.end();
  if (cfgApiBase.length() < 8) cfgApiBase = DEFAULT_API_BASE;
  if (cfgPulseMs < 150 || cfgPulseMs > 5000) cfgPulseMs = 600;
  loadSavedDevicesFromPrefs();
}

void saveCoreConfig() {
  prefs.begin("skyhawk", false);
  prefs.putString("ssid", cfgSsid);
  prefs.putString("pass", cfgPass);
  prefs.putString("dev_id", cfgDeviceId);
  prefs.putString("dev_sec", cfgSecret);
  prefs.putString("dev_name", cfgName);
  prefs.putString("api_base", cfgApiBase);
  prefs.putString("web_pass", cfgWebPass);
  prefs.putInt("relay_pin", cfgRelayPin);
  prefs.putInt("pulse_ms", cfgPulseMs);
  prefs.putBool("active_low", cfgActiveLow);
  prefs.putBool("st_on", cfgStaticOn);
  prefs.putString("st_ip", cfgStaticIp);
  prefs.putString("st_gw", cfgGateway);
  prefs.putString("st_sub", cfgSubnet);
  prefs.putString("st_dns", cfgDns);
  prefs.end();
}

// -------------------------------------------------------------------------
// OTA Firmware Guncelleme (GitHub / HTTPS URL'den direkt Flash)
// -------------------------------------------------------------------------

bool performOtaFromUrl(const String& binUrl, String& outMsg) {
  if (!binUrl.startsWith("https://") && !binUrl.startsWith("http://")) {
    outMsg = "Gecersiz firmware URL!";
    return false;
  }
  otaInProgress = true;
  Serial.println("[OTA] Indirme basliyor: " + binUrl);
#if USE_OLED_042
  oledWake();
  oledOtaPct = 0;
  oledRenderImmediate("OTA INDIR", "Baglaniyor", "", 0);
  Update.onProgress([](size_t cur, size_t tot) {
    static unsigned long lastOtaDraw = 0;
    if (tot > 0 && millis() - lastOtaDraw >= 300) {
      lastOtaDraw = millis();
      int pct = constrain((int)((cur * 100UL) / tot), 0, 100);
      oledRenderImmediate("OTA YUKLEME", "Ilerleme: %" + String(pct), "", pct);
    }
  });
#endif

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(25000);
  if (!http.begin(client, binUrl)) {
    otaInProgress = false;
    outMsg = "Baglanti acilamadi.";
    return false;
  }

  int code = http.GET();
  if (code != 200) {
    outMsg = "HTTP hatasi: " + String(code);
    http.end();
    otaInProgress = false;
    return false;
  }

  int contentLength = http.getSize();
  if (!Update.begin(contentLength > 0 ? contentLength : UPDATE_SIZE_UNKNOWN)) {
    outMsg = "Flash OTA alani baslatilamadi: " + String(Update.errorString());
    http.end();
    otaInProgress = false;
    return false;
  }

  WiFiClient* stream = http.getStreamPtr();
  size_t written = Update.writeStream(*stream);
  if (contentLength > 0 && (int)written != contentLength) {
    outMsg = "Eksik indirildi (" + String(written) + "/" + String(contentLength) + ")";
    Update.abort();
    http.end();
    otaInProgress = false;
    return false;
  }
  if (!Update.end(true) || !Update.isFinished()) {
    outMsg = "OTA dogrulama hatasi: " + String(Update.errorString());
    http.end();
    otaInProgress = false;
    return false;
  }
  http.end();
  otaInProgress = false;
  outMsg = "OTA tamamlandi (" + String(written) + " bayt)! Yeniden baslatiliyor...";
  Serial.println("[OTA] Basarili! Yeniden baslatiliyor...");
  return true;
}

// -------------------------------------------------------------------------
// Web Yonetim Paneli (7/24 AP + Yerel Wi-Fi IP)
// -------------------------------------------------------------------------

bool requireWebAuth() {
  if (!apSetupMode && cfgWebPass.length() > 0) {
    if (!webServer.authenticate("admin", cfgWebPass.c_str())) {
      webServer.requestAuthentication(DIGEST_AUTH, "SkyhawkConnect ESP32 Panel (Kullanici: admin)");
      return false;
    }
  }
  return true;
}

static const char DASHBOARD_HTML[] PROGMEM = R"rawhtml(
<!DOCTYPE html><html lang="tr"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>SkyhawkConnect ESP32-C3 Yönetim Paneli</title>
<style>
:root{--bg:#050814;--card:#0f172a;--line:#1e293b;--acc:#38bdf8;--em:#10b981;--red:#ef4444;--mut:#94a3b8}
*{box-sizing:border-box} body{margin:0;background:var(--bg);color:#f1f5f9;font-family:system-ui,-apple-system,sans-serif;padding:14px}
.wrap{max-width:740px;margin:0 auto}
.top{display:flex;justify-content:space-between;align-items:center;gap:10px;flex-wrap:wrap;background:var(--card);border:1px solid var(--line);border-radius:16px;padding:14px 16px;margin-bottom:12px}
.brand{font-size:17px;font-weight:900;color:#fff} .sub{font-size:11px;color:var(--mut)}
.pill{font-size:11px;font-weight:800;padding:4px 10px;border-radius:999px;background:rgba(16,185,129,.16);color:#34d399;white-space:nowrap}
.tabs{display:grid;grid-template-columns:repeat(4,1fr);gap:6px;margin-bottom:12px}
.tab{padding:10px 6px;border-radius:12px;border:1px solid var(--line);background:var(--card);color:var(--mut);font-weight:700;font-size:12px;cursor:pointer;text-align:center}
.tab.active{background:rgba(56,189,248,.16);border-color:var(--acc);color:#fff}
.pane{display:none} .pane.active{display:block}
.card{background:var(--card);border:1px solid var(--line);border-radius:16px;padding:16px;margin-bottom:12px}
.card h3{margin:0 0 10px;font-size:15px;color:#38bdf8}
.grid2{display:grid;grid-template-columns:1fr 1fr;gap:10px}
@media(max-width:600px){.grid2{grid-template-columns:1fr}.tabs{grid-template-columns:repeat(2,1fr)}}
.stat{background:#020617;border:1px solid var(--line);border-radius:12px;padding:10px 12px}
.stat b{display:block;font-size:11px;color:var(--mut);margin-bottom:3px} .stat span{font-size:14px;font-weight:800;color:#fff;word-break:break-all}
label{display:block;font-size:11px;font-weight:700;color:#cbd5e1;margin:9px 0 4px}
input,select{width:100%;padding:9px 11px;border-radius:10px;border:1px solid #334155;background:#020617;color:#fff;font-size:13px}
.btn{padding:10px 14px;border-radius:10px;border:1px solid #334155;background:#1e293b;color:#fff;font-weight:700;font-size:12px;cursor:pointer;display:inline-flex;align-items:center;justify-content:center;gap:6px}
.btn.em{background:linear-gradient(135deg,#059669,#10b981);border:none} .btn.acc{background:linear-gradient(135deg,#0284c7,#38bdf8);border:none}
.btn.red{background:rgba(239,68,68,.2);border-color:rgba(239,68,68,.45);color:#fca5a5}
.dev{display:flex;justify-content:space-between;align-items:center;gap:10px;flex-wrap:wrap;background:#020617;border:1px solid var(--line);border-radius:12px;padding:11px;margin-bottom:8px}
.toast{position:fixed;bottom:16px;right:16px;background:#0f172a;border:1px solid var(--em);color:#fff;padding:10px 14px;border-radius:12px;font-size:12px;display:none;z-index:99}
</style></head><body><div class="wrap">
<div class="top">
  <div><div class="brand" id="hdr-name">🔌 SkyhawkConnect ESP32 Köprüsü</div><div class="sub" id="hdr-sub">Yükleniyor...</div></div>
  <div class="pill" id="hdr-status">● Hazır</div>
</div>
<div class="tabs">
  <button class="tab active" onclick="openTab('status',this)">📊 Durum &amp; Röle</button>
  <button class="tab" onclick="openTab('devices',this)">💻 Cihazlar (WoL)</button>
  <button class="tab" onclick="openTab('wifi',this)">📶 Wi-Fi &amp; Ayarlar</button>
  <button class="tab" onclick="openTab('ota',this)">🚀 GitHub OTA</button>
</div>

<div id="p-status" class="pane active">
  <div class="card"><h3>📡 Canlı Köprü Telemetrisi</h3>
    <div class="grid2">
      <div class="stat"><b>Yerel IP / mDNS</b><span id="st-ip">-</span></div>
      <div class="stat"><b>Bulut Bağlantısı</b><span id="st-cloud">-</span></div>
      <div class="stat"><b>Wi-Fi Sinyali &amp; Kanal</b><span id="st-rssi">-</span></div>
      <div class="stat"><b>Çalışma Süresi &amp; Kart</b><span id="st-up">-</span></div>
    </div>
    <div style="display:flex;gap:8px;flex-wrap:wrap;margin-top:12px">
      <button class="btn em" style="flex:1" onclick="sendRelay('power_pulse')">⚡ Güç Tuşuna Bas</button>
      <button class="btn red" onclick="if(confirm('5 saniye basılı tutularak PC zorla kapatılsın mı?'))sendRelay('force_off')">⛔ Zorla Kapat (5sn)</button>
      <button class="btn" onclick="rebootEsp()">🔄 Yeniden Başlat</button>
    </div>
  </div>
</div>

<div id="p-devices" class="pane">
  <div class="card">
    <div style="display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap;margin-bottom:10px">
      <h3 style="margin:0">💻 Kayıtlı İşyeri Bilgisayarları</h3>
      <button class="btn acc" onclick="scanLanPcs()">🔍 Ağdaki Skyhawk PC'leri Bul</button>
    </div>
    <div id="lan-scan-box" style="margin-bottom:10px"></div>
    <div id="saved-devs-box">Yükleniyor...</div>
  </div>
  <div class="card"><h3>➕ Yeni Cihaz Ekle (WoL)</h3>
    <div class="grid2">
      <div><label>Bilgisayar Adı</label><input id="nd-name" placeholder="Muhasebe PC"></div>
      <div><label>MAC Adresi</label><input id="nd-mac" placeholder="AA:BB:CC:DD:EE:FF" style="font-family:monospace"></div>
      <div><label>IP Adresi (Opsiyonel)</label><input id="nd-ip" placeholder="192.168.1.50" style="font-family:monospace"></div>
      <div><label>WoL Portu</label><input id="nd-port" type="number" value="9"></div>
    </div>
    <button class="btn em" style="width:100%;margin-top:12px" onclick="addSavedDev()">💾 Listeye Kaydet</button>
  </div>
</div>

<div id="p-wifi" class="pane">
  <div class="card"><h3>📶 Wi-Fi, Ağ &amp; Bulut Ayarları</h3>
    <div style="display:flex;gap:8px;align-items:flex-end">
      <div style="flex:1"><label>Yakındaki Wi-Fi Ağları</label><select id="wifi-list" onchange="if(this.value)document.getElementById('c-ssid').value=this.value"><option value="">-- Taramak için sağdaki butona basın --</option></select></div>
      <button class="btn acc" onclick="scanWifi()">📡 Tara</button>
    </div>
    <div class="grid2">
      <div><label>Wi-Fi Adı (SSID)</label><input id="c-ssid" placeholder="Ofis_WiFi"></div>
      <div><label>Wi-Fi Şifresi (Değiştirmek için yazın)</label><input id="c-pass" type="password" placeholder="••••••••"></div>
      <div><label>Köprü Adı</label><input id="c-name"></div>
      <div><label>Panel Şifresi (Kullanıcı: admin, boş=şifresiz)</label><input id="c-wpass" type="password" placeholder="Opsiyonel güvenlik şifresi"></div>
      <div><label>Bulut Köprü ID (9 Haneli)</label><input id="c-id" style="font-family:monospace"></div>
      <div><label>Gizli Anahtar (device_secret)</label><input id="c-sec" style="font-family:monospace"></div>
      <div><label>Röle GPIO Pini (C3 Super Mini: 4)</label><input id="c-pin" type="number" min="0" max="48"></div>
      <div><label>Röle Tetikleme Mantığı</label><select id="c-low"><option value="0">Active-HIGH (PC817 / MOSFET)</option><option value="1">Active-LOW (Röle Modülü)</option></select></div>
      <div><label>Kısa Güç Basımı (ms)</label><input id="c-pulse" type="number" min="150" max="5000"></div>
      <div><label>API Sunucusu</label><input id="c-api"></div>
    </div>
    <label style="display:flex;align-items:center;gap:8px;margin-top:12px;cursor:pointer">
      <input type="checkbox" id="c-ston" style="width:auto" onchange="document.getElementById('st-box').style.display=this.checked?'grid':'none'">
      <span>Statik IP Kullan (DHCP yerine sabit yerel IP)</span>
    </label>
    <div id="st-box" class="grid2" style="display:none;margin-top:6px">
      <div><label>Sabit IP</label><input id="c-stip" placeholder="192.168.1.250"></div>
      <div><label>Ağ Geçidi (Modem)</label><input id="c-gw" placeholder="192.168.1.1"></div>
      <div><label>Alt Ağ Maskesi</label><input id="c-sub" value="255.255.255.0"></div>
      <div><label>DNS</label><input id="c-dns" value="8.8.8.8"></div>
    </div>
    <button class="btn em" style="width:100%;margin-top:14px" onclick="saveSettings()">💾 Tüm Ayarları Kaydet ve Yeniden Başlat</button>
  </div>
</div>

<div id="p-ota" class="pane">
  <div class="card"><h3>🚀 GitHub'dan Kablosuz Güncelleme (OTA)</h3>
    <div class="stat" style="margin-bottom:10px"><b>Mevcut Firmware</b><span id="ota-cur">-</span></div>
    <button class="btn acc" style="width:100%" onclick="checkGithubOta()">🔍 GitHub / Bulut Sürümünü Denetle</button>
    <div id="ota-res" style="margin-top:10px;font-size:12px"></div>
  </div>
  <div class="card"><h3>📤 Yerel Bilgisayardan (.bin) Yükle</h3>
    <form method="POST" action="/api/ota/upload" enctype="multipart/form-data" onsubmit="toast('⏳ Firmware yükleniyor, lütfen kapatmayın...')">
      <input type="file" name="firmware" accept=".bin" required style="margin-bottom:10px">
      <button type="submit" class="btn em" style="width:100%">⬆️ Seçili .bin Dosyasını Flashla</button>
    </form>
  </div>
</div>
</div><div id="toast" class="toast"></div>
<script>
const $=id=>document.getElementById(id);
function toast(m){const t=$('toast');t.innerText=m;t.style.display='block';setTimeout(()=>t.style.display='none',3500);}
function openTab(id,el){document.querySelectorAll('.pane').forEach(p=>p.classList.remove('active'));document.querySelectorAll('.tab').forEach(t=>t.classList.remove('active'));$('p-'+id).classList.add('active');el.classList.add('active');}
async function loadStatus(){
  try{
    const d=await (await fetch('/api/status')).json();
    $('hdr-name').innerText='🔌 '+(d.device_name||'ESP32 Köprüsü');
    $('hdr-sub').innerText=`${d.board.toUpperCase()} • v${d.fw_version} • ID: ${d.device_id||'Kurulmamış'}`;
    $('hdr-status').innerText=d.ap_mode?'📶 Kurulum AP Modu':(d.cloud_ok?'🟢 Buluta Bağlı':'🟡 Yerel Ağda');
    $('st-ip').innerText=(d.local_ip||'192.168.4.1')+' (skyhawk-bridge.local)';
    $('st-cloud').innerText=d.cloud_msg||'-';
    $('st-rssi').innerText=(d.wifi_rssi||0)+' dBm • '+d.ssid;
    $('st-up').innerText=d.uptime_sec+' sn • '+d.board;
    $('ota-cur').innerText=`v${d.fw_version} (${d.board})`;
    if(!$('c-id').dataset.loaded){
      $('c-id').dataset.loaded='1';
      $('c-ssid').value=d.ssid||''; $('c-name').value=d.device_name||'';
      $('c-id').value=d.device_id||''; $('c-sec').value=d.device_secret||'';
      $('c-pin').value=d.relay_pin; $('c-low').value=d.active_low?'1':'0';
      $('c-pulse').value=d.pulse_ms||600; $('c-api').value=d.api_base||'';
      $('c-ston').checked=!!d.static_on; $('st-box').style.display=d.static_on?'grid':'none';
      $('c-stip').value=d.static_ip||''; $('c-gw').value=d.gateway||'';
      $('c-sub').value=d.subnet||'255.255.255.0'; $('c-dns').value=d.dns||'8.8.8.8';
    }
    renderDevs(d.devices||[]);
  }catch(e){}
}
function renderDevs(arr){
  const b=$('saved-devs-box');
  if(!arr.length){b.innerHTML='<div style="font-size:12px;color:#94a3b8">Kayıtlı cihaz yok. Yukarıdan tarayın veya aşağıdan ekleyin.</div>';return;}
  b.innerHTML=arr.map((x,i)=>`<div class="dev"><div><b>🖥️ ${x.name}</b><div style="font-size:11px;color:#38bdf8;font-family:monospace">${x.mac} ${x.ip?'• '+x.ip:''}</div></div><div style="display:flex;gap:6px"><button class="btn em" onclick="wakeMac('${x.mac}','${x.ip||''}',${x.port||9})">⚡ Uyandır</button><button class="btn red" onclick="delDev(${i})">🗑️</button></div></div>`).join('');
}
async function wakeMac(mac,ip,port){const r=await (await fetch('/api/wol',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:`mac=${encodeURIComponent(mac)}&ip=${encodeURIComponent(ip)}&port=${port}`})).json();toast(r.success?'⚡ Magic Packet gönderildi!':'❌ Gönderilemedi');}
async function addSavedDev(name,mac,ip,port){
  const n=name||$('nd-name').value.trim(), m=mac||$('nd-mac').value.trim(), a=ip!==undefined?ip:$('nd-ip').value.trim(), p=port||$('nd-port').value||9;
  const r=await (await fetch('/api/devices/add',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:`name=${encodeURIComponent(n)}&mac=${encodeURIComponent(m)}&ip=${encodeURIComponent(a)}&port=${p}`})).json();
  toast(r.success?'✅ Cihaz kaydedildi!':'❌ '+(r.message||'Hata')); if(r.success){$('nd-name').value='';$('nd-mac').value='';$('nd-ip').value='';loadStatus();}
}
async function delDev(i){await fetch('/api/devices/del',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'idx='+i});loadStatus();toast('🗑️ Silindi');}
async function scanWifi(){const s=$('wifi-list');s.innerHTML='<option>⏳ Taranıyor...</option>';const list=await (await fetch('/api/wifi/scan')).json();s.innerHTML='<option value="">-- Wi-Fi Seçin --</option>'+list.map(w=>`<option value="${w.ssid}">${w.ssid} (${w.rssi} dBm)</option>`).join('');}
async function scanLanPcs(){const box=$('lan-scan-box');box.innerHTML='<div style="font-size:12px;color:#34d399">⏳ Yerel ağdaki SkyhawkConnect PC\'ler taranıyor (~8 sn)...</div>';const list=await (await fetch('/api/lan/scan')).json();if(!list.length){box.innerHTML='<div style="font-size:12px;color:#94a3b8">Açık SkyhawkConnect PC bulunamadı.</div>';return;}box.innerHTML=list.map(p=>`<div class="dev" style="border-color:rgba(16,185,129,.4)"><div><b>🖥️ ${p.name}</b><div style="font-size:11px;color:#34d399;font-family:monospace">${p.mac||'MAC yok'} • ${p.ip}</div></div><button class="btn em" onclick="addSavedDev('${p.name.replace(/'/g,'')}','${p.mac||''}','${p.ip}',9)">➕ Ekle</button></div>`).join('');}
async function sendRelay(act){const r=await (await fetch('/api/relay',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'action='+act})).json();toast(r.message||'⚡ Tetiklendi');}
async function rebootEsp(){if(confirm('ESP32 yeniden başlatılsın mı?')){fetch('/api/reboot',{method:'POST'});toast('🔄 Yeniden başlatılıyor...');}}
async function saveSettings(){
  const p=new URLSearchParams({ssid:$('c-ssid').value.trim(),pass:$('c-pass').value,dev_name:$('c-name').value.trim(),web_pass:$('c-wpass').value,dev_id:$('c-id').value.trim(),dev_sec:$('c-sec').value.trim(),relay_pin:$('c-pin').value,active_low:$('c-low').value,pulse_ms:$('c-pulse').value,api_base:$('c-api').value.trim(),st_on:$('c-ston').checked?'1':'0',st_ip:$('c-stip').value.trim(),st_gw:$('c-gw').value.trim(),st_sub:$('c-sub').value.trim(),st_dns:$('c-dns').value.trim()});
  const r=await (await fetch('/api/save',{method:'POST',body:p})).json();
  toast(r.message||'💾 Kaydedildi, yeniden başlatılıyor...');
}
async function checkGithubOta(){
  $('ota-res').innerHTML='⏳ GitHub / Bulut sürümü kontrol ediliyor...';
  const r=await (await fetch('/api/ota/check')).json();
  if(!r.success){$('ota-res').innerHTML='❌ '+(r.message||'Kontrol edilemedi');return;}
  let html=`<div>Son Sürüm: <b style="color:#34d399">v${r.latest_version}</b></div><div style="color:#94a3b8;margin:4px 0">${r.release_notes||''}</div><div><a href="${r.repo_url}" target="_blank" style="color:#38bdf8">🐙 GitHub Firmware Deposunu Aç</a></div>`;
  if(r.download_url){html+=`<button class="btn em" style="width:100%;margin-top:8px" onclick="startUrlOta('${r.download_url}')">⬇️ v${r.latest_version} İndir &amp; OTA Kur</button>`;}
  else{html+=`<div style="color:#fbbf24;margin-top:6px">Henüz GitHub Release altında derlenmiş .bin bulunamadı; aşağıdan .bin yükleyebilirsiniz.</div>`;}
  $('ota-res').innerHTML=html;
}
async function startUrlOta(url){
  if(!confirm('Firmware GitHub üzerinden indirilip ESP32 flash belleğine yazılacak. Devam edilsin mi?'))return;
  $('ota-res').innerHTML='⏳ İndiriliyor ve flashlanıyor, bekleyin...';
  const r=await (await fetch('/api/ota/url',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'url='+encodeURIComponent(url)})).json();
  $('ota-res').innerHTML=(r.success?'✅ ':'❌ ')+r.message;
}
loadStatus(); setInterval(loadStatus, 5000);
</script></body></html>
)rawhtml";

void setupWebRoutes() {
  webServer.on("/", HTTP_GET, []() {
    if (!requireWebAuth()) return;
    webServer.send_P(200, "text/html", DASHBOARD_HTML);
  });

  webServer.onNotFound([]() {
    if (apSetupMode) {
      webServer.sendHeader("Location", "http://192.168.4.1/", true);
      webServer.send(302, "text/plain", "");
    } else {
      webServer.send(404, "text/plain", "Bulunamadi");
    }
  });

  webServer.on("/api/status", HTTP_GET, []() {
    if (!requireWebAuth()) return;
    String devsJson = "[";
    for (int i = 0; i < savedDeviceCount; i++) {
      if (i > 0) devsJson += ",";
      devsJson += "{\"name\":\"" + jsonEscape(savedDevices[i].name) + "\",\"mac\":\"" + jsonEscape(savedDevices[i].mac)
                + "\",\"ip\":\"" + jsonEscape(savedDevices[i].ip) + "\",\"port\":" + String(savedDevices[i].port) + "}";
    }
    devsJson += "]";

    String out = "{";
    out += "\"board\":\"" + String(BOARD_TAG) + "\",";
    out += "\"fw_version\":\"" + String(FW_VERSION) + "\",";
    out += "\"ap_mode\":" + String(apSetupMode ? "true" : "false") + ",";
    out += "\"local_ip\":\"" + jsonEscape(apSetupMode ? WiFi.softAPIP().toString() : getCurrentLocalIp()) + "\",";
    out += "\"ssid\":\"" + jsonEscape(cfgSsid) + "\",";
    out += "\"device_name\":\"" + jsonEscape(cfgName) + "\",";
    out += "\"device_id\":\"" + jsonEscape(cfgDeviceId) + "\",";
    out += "\"device_secret\":\"" + jsonEscape(cfgSecret) + "\",";
    out += "\"api_base\":\"" + jsonEscape(cfgApiBase) + "\",";
    out += "\"relay_pin\":" + String(cfgRelayPin) + ",";
    out += "\"active_low\":" + String(cfgActiveLow ? "true" : "false") + ",";
    out += "\"pulse_ms\":" + String(cfgPulseMs) + ",";
    out += "\"static_on\":" + String(cfgStaticOn ? "true" : "false") + ",";
    out += "\"static_ip\":\"" + jsonEscape(cfgStaticIp) + "\",";
    out += "\"gateway\":\"" + jsonEscape(cfgGateway) + "\",";
    out += "\"subnet\":\"" + jsonEscape(cfgSubnet) + "\",";
    out += "\"dns\":\"" + jsonEscape(cfgDns) + "\",";
    out += "\"wifi_rssi\":" + String(WiFi.RSSI()) + ",";
    out += "\"uptime_sec\":" + String(millis() / 1000UL) + ",";
    out += "\"cloud_ok\":" + String(cloudOk ? "true" : "false") + ",";
    out += "\"cloud_msg\":\"" + jsonEscape(lastCloudMsg) + "\",";
    out += "\"devices\":" + devsJson;
    out += "}";
    webServer.send(200, "application/json", out);
  });

  webServer.on("/api/wifi/scan", HTTP_GET, []() {
    if (!requireWebAuth()) return;
    int n = WiFi.scanNetworks();
    String out = "[";
    bool first = true;
    for (int i = 0; i < n && i < 20; i++) {
      String sn = WiFi.SSID(i);
      if (sn.length() == 0) continue;
      if (!first) out += ",";
      out += "{\"ssid\":\"" + jsonEscape(sn) + "\",\"rssi\":" + String(WiFi.RSSI(i)) + "}";
      first = false;
    }
    out += "]";
    webServer.send(200, "application/json", out);
  });

  webServer.on("/api/lan/scan", HTTP_GET, []() {
    if (!requireWebAuth()) return;
    IPAddress lip = WiFi.localIP();
    IPAddress mask = WiFi.subnetMask();
    if (apSetupMode || lip[0] == 0) {
      webServer.send(200, "application/json", "[]");
      return;
    }
    uint32_t netPrefix = ((uint32_t)lip[0] << 24) | ((uint32_t)lip[1] << 16) | ((uint32_t)lip[2] << 8);
    String out = "[";
    bool first = true;
    for (int i = 1; i <= 254; i++) {
      if (i == lip[3]) continue;
      IPAddress target(lip[0], lip[1], lip[2], (uint8_t)i);
      WiFiClient tcp;
      if (tcp.connect(target, 8765, 35)) {
        tcp.print("GET /api/lan_identity HTTP/1.0\r\nHost: " + target.toString() + "\r\nConnection: close\r\n\r\n");
        unsigned long t0 = millis();
        String body;
        while (tcp.connected() && millis() - t0 < 250) {
          while (tcp.available()) body += (char)tcp.read();
        }
        tcp.stop();
        int idx = body.indexOf("\r\n\r\n");
        if (idx > 0) {
          String js = body.substring(idx + 4);
          if (js.indexOf("SKYHAWK_PEER_V1") > 0) {
            String pName = extractJsonString(js, "device_name");
            String pMac  = extractJsonString(js, "mac_address");
            if (!first) out += ",";
            out += "{\"name\":\"" + jsonEscape(pName) + "\",\"mac\":\"" + jsonEscape(pMac) + "\",\"ip\":\"" + target.toString() + "\"}";
            first = false;
          }
        }
      }
      if ((i % 25) == 0) yield();
    }
    out += "]";
    webServer.send(200, "application/json", out);
  });

  webServer.on("/api/wol", HTTP_POST, []() {
    if (!requireWebAuth()) return;
    String mac = webServer.arg("mac");
    String ip  = webServer.arg("ip");
    int port   = webServer.arg("port").toInt();
    String targets = "[]";
    bool ok = sendWolMagicPacket(mac, "", port > 0 ? port : 9, targets);
    webServer.send(200, "application/json", "{\"success\":" + String(ok ? "true" : "false") + "}");
  });

  webServer.on("/api/devices/add", HTTP_POST, []() {
    if (!requireWebAuth()) return;
    if (savedDeviceCount >= MAX_SAVED_DEVS) {
      webServer.send(200, "application/json", "{\"success\":false,\"message\":\"Maksimum 10 cihaz eklenebilir.\"}");
      return;
    }
    String n = webServer.arg("name"); n.trim(); n.replace("|", "-");
    String m = formatCleanMac(webServer.arg("mac"));
    String ip = webServer.arg("ip"); ip.trim(); ip.replace("|", "");
    int p = webServer.arg("port").toInt();
    if (n.length() == 0) n = "Ofis PC";
    if (m.length() != 17) {
      webServer.send(200, "application/json", "{\"success\":false,\"message\":\"Geçersiz MAC adresi (Örn: AA:BB:CC:DD:EE:FF)\"}");
      return;
    }
    // Ayni MAC varsa guncelle
    for (int i = 0; i < savedDeviceCount; i++) {
      if (savedDevices[i].mac == m) {
        savedDevices[i].name = n; savedDevices[i].ip = ip; savedDevices[i].port = p > 0 ? p : 9;
        saveSavedDevicesToPrefs();
        webServer.send(200, "application/json", "{\"success\":true}");
        return;
      }
    }
    savedDevices[savedDeviceCount].name = n;
    savedDevices[savedDeviceCount].mac  = m;
    savedDevices[savedDeviceCount].ip   = ip;
    savedDevices[savedDeviceCount].port = p > 0 ? p : 9;
    savedDeviceCount++;
    saveSavedDevicesToPrefs();
    webServer.send(200, "application/json", "{\"success\":true}");
  });

  webServer.on("/api/devices/del", HTTP_POST, []() {
    if (!requireWebAuth()) return;
    int idx = webServer.arg("idx").toInt();
    if (idx >= 0 && idx < savedDeviceCount) {
      for (int i = idx; i < savedDeviceCount - 1; i++) savedDevices[i] = savedDevices[i + 1];
      savedDeviceCount--;
      saveSavedDevicesToPrefs();
    }
    webServer.send(200, "application/json", "{\"success\":true}");
  });

  webServer.on("/api/relay", HTTP_POST, []() {
    if (!requireWebAuth()) return;
    String act = webServer.arg("action");
    unsigned long dur = (act == "force_off") ? 5000UL : (unsigned long)cfgPulseMs;
    triggerHardwarePowerButton(cfgRelayPin, dur);
    webServer.send(200, "application/json", "{\"success\":true,\"message\":\"⚡ Röle tetiklendi (" + String(dur) + " ms)!\"}");
  });

  webServer.on("/api/reboot", HTTP_POST, []() {
    if (!requireWebAuth()) return;
    webServer.send(200, "application/json", "{\"success\":true}");
    delay(400);
    ESP.restart();
  });

  webServer.on("/api/save", HTTP_POST, []() {
    if (!requireWebAuth()) return;
    String s = webServer.arg("ssid"); s.trim();
    if (s.length() > 0) cfgSsid = s;
    String p = webServer.arg("pass");
    if (p.length() > 0) cfgPass = p;
    String nm = webServer.arg("dev_name"); nm.trim();
    if (nm.length() > 0) cfgName = nm;
    if (webServer.hasArg("web_pass")) {
      String wp = webServer.arg("web_pass");
      if (wp.length() > 0) cfgWebPass = wp;
    }
    String did = webServer.arg("dev_id"); did.trim();
    if (did.length() > 0) cfgDeviceId = did;
    String sec = webServer.arg("dev_sec"); sec.trim();
    if (sec.length() > 0) cfgSecret = sec;
    cfgRelayPin  = constrain(webServer.arg("relay_pin").toInt(), 0, 48);
    cfgActiveLow = (webServer.arg("active_low") == "1");
    cfgPulseMs   = constrain(webServer.arg("pulse_ms").toInt(), 150, 5000);
    String ab = webServer.arg("api_base"); ab.trim();
    if (ab.startsWith("https://")) cfgApiBase = ab;
    cfgStaticOn = (webServer.arg("st_on") == "1");
    cfgStaticIp = webServer.arg("st_ip"); cfgStaticIp.trim();
    cfgGateway  = webServer.arg("st_gw"); cfgGateway.trim();
    cfgSubnet   = webServer.arg("st_sub"); cfgSubnet.trim();
    cfgDns      = webServer.arg("st_dns"); cfgDns.trim();
    saveCoreConfig();
    webServer.send(200, "application/json", "{\"success\":true,\"message\":\"✅ Kaydedildi, cihaz yeniden başlatılıyor...\"}");
    delay(800);
    ESP.restart();
  });

  webServer.on("/api/ota/check", HTTP_GET, []() {
    if (!requireWebAuth()) return;
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    String url = cfgApiBase + "/api/bridge/firmware/latest?board=" + String(BOARD_TAG);
    if (!http.begin(client, url)) {
      webServer.send(200, "application/json", "{\"success\":false,\"message\":\"API bağlantısı kurulamadı.\"}");
      return;
    }
    http.setTimeout(8000);
    int code = http.GET();
    String body = (code == 200) ? http.getString() : "";
    http.end();
    if (code != 200 || body.length() == 0) {
      webServer.send(200, "application/json", "{\"success\":false,\"message\":\"Sürüm sorgusu başarısız (" + String(code) + ")\"}");
      return;
    }
    webServer.send(200, "application/json", body);
  });

  webServer.on("/api/ota/url", HTTP_POST, []() {
    if (!requireWebAuth()) return;
    String u = webServer.arg("url"); u.trim();
    String msg;
    bool ok = performOtaFromUrl(u, msg);
    webServer.send(200, "application/json", "{\"success\":" + String(ok ? "true" : "false") + ",\"message\":\"" + jsonEscape(msg) + "\"}");
    if (ok) { delay(900); ESP.restart(); }
  });

  webServer.on("/api/ota/upload", HTTP_POST, []() {
    if (!requireWebAuth()) return;
    bool ok = !Update.hasError();
    webServer.send(200, "text/html", ok
      ? "<html><body style='background:#050814;color:#34d399;font-family:sans-serif;text-align:center;padding:40px'><h2>✅ Firmware Güncellendi!</h2><p>ESP32 yeniden başlatılıyor...</p><script>setTimeout(()=>location.href='/',4500)</script></body></html>"
      : "<html><body style='background:#050814;color:#f87171;font-family:sans-serif;text-align:center;padding:40px'><h2>❌ OTA Hatası!</h2><a href='/' style='color:#38bdf8'>Geri Dön</a></body></html>");
    if (ok) { delay(900); ESP.restart(); }
  }, []() {
    if (!requireWebAuth()) return;
    HTTPUpload& up = webServer.upload();
    if (up.status == UPLOAD_FILE_START) {
      otaInProgress = true;
      Update.begin(UPDATE_SIZE_UNKNOWN);
    } else if (up.status == UPLOAD_FILE_WRITE) {
      Update.write(up.buf, up.currentSize);
    } else if (up.status == UPLOAD_FILE_END) {
      Update.end(true);
      otaInProgress = false;
    }
  });
}

void startCaptiveSetupPortal() {
  apSetupMode = true;
  oledNotifyEvent("KURULUM MOD", "Skyhawk-Brdg", "192.168.4.1", 60000);
  WiFi.persistent(false);
  WiFi.disconnect(true, true);
  delay(80);
  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
#if CONFIG_IDF_TARGET_ESP32C3
  // ESP32-C3 Super Mini seramik anten / LDO parazitini onlemek icin optimize TX gucu
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
#endif
  IPAddress apIp(192, 168, 4, 1);
  IPAddress apMask(255, 255, 255, 0);
  WiFi.softAPConfig(apIp, apIp, apMask);
  bool apOk = WiFi.softAP("Skyhawk-Bridge", nullptr, 6, 0, 4);
  delay(150);
  IPAddress activeIp = WiFi.softAPIP();
  dnsServer.start(53, "*", activeIp);
  setupWebRoutes();
  webServer.begin();
  Serial.printf("[Setup Portal] apOk=%d tx=%d Wi-Fi: %s -> http://%s\n",
                apOk ? 1 : 0, (int)WiFi.getTxPower(), WiFi.softAPSSID().c_str(), activeIp.toString().c_str());
}

// -------------------------------------------------------------------------
// API Heartbeat + WoL + Role + Otomatik OTA
// -------------------------------------------------------------------------

bool postJsonToApi(const String& path, const String& jsonPayload, String& responseOut) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  String url = cfgApiBase + path;
  if (!http.begin(client, url)) return false;
  http.setTimeout(8000);
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(jsonPayload);
  if (code > 0) responseOut = http.getString();
  http.end();
  return (code >= 200 && code < 300);
}

void processPendingWol(const String& arrBody) {
  if (arrBody.length() < 5) return;
  String ackResults = "[";
  bool firstAck = true;
  int pos = 0;
  while (pos < (int)arrBody.length()) {
    int ob = arrBody.indexOf('{', pos);
    if (ob < 0) break;
    int cb = arrBody.indexOf('}', ob);
    if (cb < 0) break;
    String item = arrBody.substring(ob, cb + 1);
    pos = cb + 1;

    String jobId = extractJsonString(item, "job_id");
    String mac   = extractJsonString(item, "mac");
    String bcast = extractJsonString(item, "broadcast_ip");
    int    port  = (int)extractJsonInt(item, "port", 9);

    if (jobId.length() > 0 && mac.length() >= 11) {
      String targetsJson = "[]";
      bool ok = sendWolMagicPacket(mac, bcast, port, targetsJson);
      if (ok) {
        wolTriggerCount++;
        String shortMac = mac.length() >= 8 ? mac.substring(mac.length() - 8) : mac;
        oledNotifyEvent("WOL ATILDI!", shortMac, bcast.length() >= 7 ? bcast : "LAN Yayin", 4500);
      }
      if (!firstAck) ackResults += ",";
      ackResults += "{\"job_id\":\"" + jsonEscape(jobId) + "\",\"success\":" + String(ok ? "true" : "false")
                  + ",\"targets\":" + targetsJson + ",\"error\":\"" + String(ok ? "" : "Magic Packet gonderilemedi") + "\"}";
      firstAck = false;
    }
  }
  ackResults += "]";
  if (!firstAck) {
    String ackPayload = "{\"device_id\":\"" + jsonEscape(cfgDeviceId) + "\",\"device_secret\":\"" + jsonEscape(cfgSecret)
                      + "\",\"results\":" + ackResults + "}";
    String dummy;
    postJsonToApi("/api/wol/ack", ackPayload, dummy);
  }
}

void processPendingRelay(const String& arrBody) {
  if (arrBody.length() < 5) return;
  String ackResults = "[";
  bool firstAck = true;
  int pos = 0;
  while (pos < (int)arrBody.length()) {
    int ob = arrBody.indexOf('{', pos);
    if (ob < 0) break;
    int cb = arrBody.indexOf('}', ob);
    if (cb < 0) break;
    String item = arrBody.substring(ob, cb + 1);
    pos = cb + 1;

    String jobId = extractJsonString(item, "job_id");
    long durMs   = extractJsonInt(item, "duration_ms", cfgPulseMs);
    int pin      = (int)extractJsonInt(item, "gpio_pin", cfgRelayPin);
    if (jobId.length() > 0) {
      triggerHardwarePowerButton(pin, (unsigned long)durMs);
      if (!firstAck) ackResults += ",";
      ackResults += "{\"job_id\":\"" + jsonEscape(jobId) + "\",\"success\":true,\"error\":\"\"}";
      firstAck = false;
    }
  }
  ackResults += "]";
  if (!firstAck) {
    String ackPayload = "{\"device_id\":\"" + jsonEscape(cfgDeviceId) + "\",\"device_secret\":\"" + jsonEscape(cfgSecret)
                      + "\",\"results\":" + ackResults + "}";
    String dummy;
    postJsonToApi("/api/bridge/ack", ackPayload, dummy);
  }
}

void runHeartbeat() {
  if (cfgDeviceId.length() < 5 || cfgSecret.length() < 16) {
    cloudOk = false;
    lastCloudMsg = "Kopru ID/Anahtar bekleniyor (Ayarlar sekmesinden girin)";
    return;
  }

  String payload = "{";
  payload += "\"device_id\":\"" + jsonEscape(cfgDeviceId) + "\",";
  payload += "\"device_secret\":\"" + jsonEscape(cfgSecret) + "\",";
  payload += "\"device_name\":\"" + jsonEscape(cfgName) + "\",";
  payload += "\"local_ip\":\"" + jsonEscape(getCurrentLocalIp()) + "\",";
  payload += "\"broadcast_ip\":\"" + jsonEscape(computeSubnetBroadcast()) + "\",";
  payload += "\"mac_address\":\"" + jsonEscape(getCurrentMac()) + "\",";
  payload += "\"lan_relay_enabled\":true,";
  payload += "\"device_type\":\"esp32_bridge\",";
  payload += "\"board\":\"" + String(BOARD_TAG) + "\",";
  payload += "\"relay_only\":true,";
  payload += "\"wifi_rssi\":" + String(WiFi.RSSI()) + ",";
  payload += "\"uptime_sec\":" + String(millis() / 1000UL) + ",";
  payload += "\"gpio_pin\":" + String(cfgRelayPin) + ",";
  payload += "\"pulse_ms\":" + String(cfgPulseMs) + ",";
  payload += "\"active_low\":" + String(cfgActiveLow ? "true" : "false") + ",";
  payload += "\"wifi_ssid\":\"" + jsonEscape(cfgSsid) + "\",";
  payload += "\"static_on\":" + String(cfgStaticOn ? "true" : "false") + ",";
  payload += "\"static_ip\":\"" + jsonEscape(cfgStaticIp) + "\",";
  payload += "\"gateway\":\"" + jsonEscape(cfgGateway) + "\",";
  payload += "\"subnet\":\"" + jsonEscape(cfgSubnet) + "\",";
  payload += "\"dns\":\"" + jsonEscape(cfgDns) + "\",";
  payload += "\"has_web_pass\":" + String(cfgWebPass.length() > 0 ? "true" : "false") + ",";
  payload += "\"wol_count\":" + String(savedDeviceCount) + ",";
  payload += "\"fw_version\":\"" + String(FW_VERSION) + "\"";
  payload += "}";

  String resp;
  setStatusLed(true);
  bool ok = postJsonToApi("/api/device/heartbeat", payload, resp);
  setStatusLed(false);

  cloudOk = ok;
  if (ok) {
    lastCloudMsg = "✅ Çevrimiçi (Son ping başarılı)";
    String wolArr   = extractJsonArrayBody(resp, "pending_wol");
    String relayArr = extractJsonArrayBody(resp, "pending_relay");
    if (wolArr.length() > 0) processPendingWol(wolArr);
    if (relayArr.length() > 0) processPendingRelay(relayArr);

    bool needReboot = false;
    String syncObj = extractJsonObject(resp, "pending_sync");
    String remoteCfg = syncObj.length() > 2 ? extractJsonObject(syncObj, "esp32_config") : "";
    if (remoteCfg.length() > 4) {
      bool cfgChanged = false;
      if (hasJsonKey(remoteCfg, "device_name")) {
        String v = extractJsonString(remoteCfg, "device_name"); v.trim();
        if (v.length() > 0) { cfgName = v; cfgChanged = true; }
      }
      if (hasJsonKey(remoteCfg, "relay_pin")) {
        cfgRelayPin = constrain((int)extractJsonInt(remoteCfg, "relay_pin", cfgRelayPin), 0, 48);
        setRelayActive(cfgRelayPin, false);
        cfgChanged = true;
      }
      if (hasJsonKey(remoteCfg, "pulse_ms")) {
        cfgPulseMs = constrain((int)extractJsonInt(remoteCfg, "pulse_ms", cfgPulseMs), 150, 8000);
        cfgChanged = true;
      }
      if (hasJsonKey(remoteCfg, "active_low")) {
        cfgActiveLow = extractJsonBool(remoteCfg, "active_low", cfgActiveLow);
        setRelayActive(cfgRelayPin, false);
        cfgChanged = true;
      }
      if (hasJsonKey(remoteCfg, "wifi_ssid")) {
        String ns = extractJsonString(remoteCfg, "wifi_ssid"); ns.trim();
        if (ns.length() > 0 && ns != cfgSsid) { cfgSsid = ns; cfgChanged = true; needReboot = true; }
      }
      if (hasJsonKey(remoteCfg, "wifi_pass")) {
        String np = extractJsonString(remoteCfg, "wifi_pass");
        if (np.length() > 0) { cfgPass = np; cfgChanged = true; needReboot = true; }
      }
      if (hasJsonKey(remoteCfg, "static_on")) {
        bool son = extractJsonBool(remoteCfg, "static_on", cfgStaticOn);
        if (son != cfgStaticOn) { cfgStaticOn = son; cfgChanged = true; needReboot = true; }
      }
      if (hasJsonKey(remoteCfg, "static_ip")) {
        String sip = extractJsonString(remoteCfg, "static_ip"); sip.trim();
        if (sip != cfgStaticIp) { cfgStaticIp = sip; cfgChanged = true; needReboot = true; }
      }
      if (hasJsonKey(remoteCfg, "gateway")) {
        String sgw = extractJsonString(remoteCfg, "gateway"); sgw.trim();
        if (sgw != cfgGateway) { cfgGateway = sgw; cfgChanged = true; needReboot = true; }
      }
      if (hasJsonKey(remoteCfg, "subnet")) {
        String ssub = extractJsonString(remoteCfg, "subnet"); ssub.trim();
        if (ssub.length() > 0 && ssub != cfgSubnet) { cfgSubnet = ssub; cfgChanged = true; needReboot = true; }
      }
      if (hasJsonKey(remoteCfg, "dns")) {
        String sd = extractJsonString(remoteCfg, "dns"); sd.trim();
        if (sd.length() > 0 && sd != cfgDns) { cfgDns = sd; cfgChanged = true; needReboot = true; }
      }
      if (extractJsonBool(remoteCfg, "clear_web_pass", false)) {
        cfgWebPass = "";
        cfgChanged = true;
      } else if (hasJsonKey(remoteCfg, "web_pass")) {
        String wp = extractJsonString(remoteCfg, "web_pass");
        if (wp.length() > 0) { cfgWebPass = wp; cfgChanged = true; }
      }
      if (extractJsonBool(remoteCfg, "reboot", false)) needReboot = true;
      if (cfgChanged) {
        saveCoreConfig();
        Serial.println("[Admin Remote Sync] Yeni ESP32 ayarlari NVS'ye kaydedildi!");
      }
    }

    String otaObj = extractJsonObject(resp, "ota_update");
    bool otaForce = extractJsonBool(otaObj, "force", false);
    if (otaObj.length() > 10 && (otaForce || extractJsonBool(otaObj, "mandatory", false))) {
      String dlUrl = extractJsonString(otaObj, "download_url");
      String latestV = extractJsonString(otaObj, "latest_version");
      if (dlUrl.startsWith("https://") && (otaForce || (latestV.length() > 0 && latestV != String(FW_VERSION)))) {
        String msg;
        if (performOtaFromUrl(dlUrl, msg)) {
          delay(800);
          ESP.restart();
        }
      }
    }
    if (needReboot) {
      delay(600);
      ESP.restart();
    }
  } else {
    lastCloudMsg = "⚠️ Bulut erişimi bekliyor (Yerel ağ WoL aktif)";
  }
}

// -------------------------------------------------------------------------
// Setup & Ana Dongu
// -------------------------------------------------------------------------

#if USE_WT32_ETH01
void WiFiEvent(WiFiEvent_t event) {
  switch (event) {
    case ARDUINO_EVENT_ETH_GOT_IP:
      ethConnected = true;
      Serial.println("[ETH] Baglandi IP: " + ETH.localIP().toString());
      break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
      ethConnected = false;
      break;
    default: break;
  }
}
#endif

void setup() {
  Serial.begin(115200);
  delay(250);
  loadConfig();
  setRelayActive(cfgRelayPin, false); // Boot sirasinda role kesinlikle pasif baslar!
  setStatusLed(false);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  initOled();

  Serial.printf("\n=== SkyhawkConnect Bridge v%s (%s) ===\n", FW_VERSION, BOARD_TAG);

#if USE_WT32_ETH01
  WiFi.onEvent(WiFiEvent);
  ETH.begin(ETH_ADDR, ETH_POWER_PIN, ETH_MDC_PIN, ETH_MDIO_PIN, ETH_TYPE, ETH_CLK_MODE);
  setupWebRoutes();
  webServer.begin();
#else
  if (cfgSsid.length() == 0) {
    startCaptiveSetupPortal();
    return;
  }
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false); // ESP32-C3 Super Mini Wi-Fi kopmalarini onler!
#if CONFIG_IDF_TARGET_ESP32C3
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
#endif
  WiFi.setAutoReconnect(true);
  if (cfgStaticOn && cfgStaticIp.length() >= 7) {
    IPAddress sip, sgw, ssub, sdns;
    if (sip.fromString(cfgStaticIp) && sgw.fromString(cfgGateway) && ssub.fromString(cfgSubnet)) {
      sdns.fromString(cfgDns.length() >= 7 ? cfgDns : "8.8.8.8");
      WiFi.config(sip, sgw, ssub, sdns);
    }
  }
  WiFi.begin(cfgSsid.c_str(), cfgPass.c_str());
  Serial.printf("[Wi-Fi] '%s' agina baglaniliyor...\n", cfgSsid.c_str());
  unsigned long waitStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - waitStart < 15000) {
    delay(250);
    Serial.print(".");
    oledRenderImmediate("Wi-Fi...", cfgSsid, String((millis() - waitStart) / 1000) + " sn");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("[Wi-Fi] Baglandi! IP: " + WiFi.localIP().toString());
    if (MDNS.begin("skyhawk-bridge")) {
      MDNS.addService("http", "tcp", 80);
    }
    setupWebRoutes();
    webServer.begin();
  } else {
    Serial.println("[Wi-Fi] Baglanamadi — Kurulum Portali aciliyor...");
    startCaptiveSetupPortal();
  }
#endif
}

void performFactoryHardReset() {
  Serial.println("[HardReset] 10 sn BOOT basili — Tum NVS fabrika ayarlarina sifirlaniyor!");
  setRelayActive(cfgRelayPin, false);
  prefs.begin("skyhawk", false);
  prefs.clear();
  prefs.end();
  prefs.begin("skydev", false);
  prefs.clear();
  prefs.end();
  oledRenderImmediate("SIFIRLANDI!", "Fabrika Ayar", "Baslatiliyor");
  for (int i = 0; i < 6; i++) {
    setStatusLed((i % 2) == 0);
    delay(120);
  }
  setStatusLed(false);
  delay(250);
  ESP.restart();
}

void loop() {
  // BOOT tusu (C3 Super Mini: GPIO 9, klasik ESP32: GPIO 0):
  //   - Kisa basis (<1.5sn): OLED ekrani uyandir + sayfa degistir
  //   - 3 sn basili tutma  : Wi-Fi/ID koruyarak Kurulum Portalini ac + Web Panel sifresini kaldir
  //   - 10 sn basili tutma : Modem tarzi HARD RESET (Tum NVS ayar/Wi-Fi/ID/cihazlari sifirlar)
  if (digitalRead(BOOT_BTN_PIN) == LOW) {
    if (bootHoldStart == 0) {
      bootHoldStart = millis();
      bootPortalTriggered = false;
      bootHardResetDone = false;
      oledWake();
    } else {
      unsigned long held = millis() - bootHoldStart;
      if (!bootPortalTriggered && held >= 3000) {
        bootPortalTriggered = true;
        if (!apSetupMode) {
          Serial.println("[Setup] BOOT 3 sn basildi — Kurulum Portali aciliyor (Devam ederseniz 10 sn'de Hard Reset)...");
          cfgWebPass = "";
          saveCoreConfig();
          startCaptiveSetupPortal();
        }
      }
      if (held >= 3000 && held < 10000) {
        setStatusLed(((millis() / 80) % 2) == 0);
      }
      if (!bootHardResetDone && held >= 10000) {
        bootHardResetDone = true;
        performFactoryHardReset();
      }
    }
  } else {
    if (bootHoldStart > 0) {
      unsigned long held = millis() - bootHoldStart;
      if (held >= 50 && held < 1500) {
        #if USE_OLED_042
        if (oledReady) {
          if (oledAsleep) {
            oledWake();
          } else {
            oledPage = (oledPage + 1) % 3;
            oledLastSwapMs = millis();
            oledLastDrawMs = 0;
          }
        }
        #endif
      }
      bootHoldStart = 0;
      bootPortalTriggered = false;
    }
  }

  updateOled();

  if (apSetupMode) dnsServer.processNextRequest();
  webServer.handleClient();

  if (apSetupMode) {
    if (bootHoldStart == 0 && millis() - lastBlinkMs >= 250) {
      lastBlinkMs = millis();
      ledState = !ledState;
      setStatusLed(ledState);
    }
    return;
  }

  if (otaInProgress) return;

#if USE_WT32_ETH01
  bool netReady = ethConnected;
#else
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - lastHbMs >= 8000) {
      lastHbMs = millis();
      WiFi.disconnect();
      WiFi.begin(cfgSsid.c_str(), cfgPass.c_str());
    }
    delay(50);
    return;
  }
  bool netReady = true;
#endif

  if (netReady && (lastHbMs == 0 || millis() - lastHbMs >= 60000)) {
    lastHbMs = millis();
    runHeartbeat();
  }
  delay(15);
}
