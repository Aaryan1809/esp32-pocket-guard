// Pocket Guard, level 1: its own hotspot + a web terminal.
// Also carries the wireless-update code, so the BOOT button is needed only once.
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Update.h>
#include <esp_random.h>

const char *VERSION = "level 1";
const char *AP_SSID = "PocketGuard";
const char *WEB_USER = "guard";
const char *HOSTNAME = "pocketguard";
const int LED_PIN = 2;  // onboard LED on many ESP32 boards
const unsigned long JOIN_TIMEOUT_MS = 20000;
const unsigned long RETRY_EVERY_MS = 60000;

WebServer server(80);
Preferences prefs;
String password;     // hotspot, web login and update key; made on first boot
String pendingSsid;
String serialLine;
unsigned long joinStarted = 0;  // 0 means no join attempt is running
unsigned long lastRetry = 0;
bool wasConnected = false;
bool otaOk = false;

const char PAGE[] PROGMEM = R"HTML(<!doctype html>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Pocket Guard</title>
<style>
body{background:#0b0f0c;color:#3f6;font:15px/1.5 monospace;margin:0;padding:12px}
pre{white-space:pre-wrap;margin:0;font:inherit}
form{display:flex;gap:8px}
input{flex:1;background:transparent;border:0;outline:0;color:inherit;font:inherit}
</style>
<pre id="out">Pocket Guard. Type help and press enter.
</pre>
<form id="f"><span>$</span><input id="c" autocomplete="off" autocapitalize="off" autofocus></form>
<script>
f.onsubmit = async e => {
  e.preventDefault();
  const cmd = c.value;
  c.value = '';
  out.textContent += '$ ' + cmd + '\n';
  try {
    const r = await fetch('/cmd', {method: 'POST', headers: {'X-Guard': '1'},
                                   body: new URLSearchParams({c: cmd})});
    // textContent, never innerHTML: a network name can contain HTML or script.
    out.textContent += await r.text();
  } catch (err) {
    out.textContent += 'no answer from the board\n';
  }
  scrollTo(0, document.body.scrollHeight);
};
</script>)HTML";

String makePassword() {
  const char *letters = "abcdefghjkmnpqrstuvwxyz23456789";  // no look-alikes
  String p = "guard-";
  for (int i = 0; i < 6; i++) p += letters[esp_random() % strlen(letters)];
  return p;
}

const char *securityName(wifi_auth_mode_t mode) {
  switch (mode) {
    case WIFI_AUTH_OPEN: return "OPEN";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    default: return "other";
  }
}

String info() {
  String s = String("Pocket Guard ") + VERSION + "\n";
  s += String("chip      : ") + ESP.getChipModel() + ", " + String(ESP.getChipCores()) + " cores, " + String(ESP.getCpuFreqMHz()) + " MHz\n";
  s += "flash     : " + String(ESP.getFlashChipSize() / 1048576) + " MB\n";
  s += "free RAM  : " + String(ESP.getFreeHeap() / 1024) + " KB\n";
  s += "chip temp : " + String(temperatureRead(), 1) + " C (rough)\n";
  s += "uptime    : " + String(millis() / 1000) + " s\n";
  s += "hotspot   : " + WiFi.softAPIP().toString() + " (" + String(WiFi.softAPgetStationNum()) + " connected)\n";
  s += "home wifi : " + (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("not connected")) + "\n";
  return s;
}

String scanNetworks() {
  int n = WiFi.scanNetworks();
  if (n < 0) return "scan failed, try again in a few seconds\n";
  String s = String(n) + " networks\n";
  for (int i = 0; i < n; i++) {
    String name = WiFi.SSID(i);
    s += String(WiFi.RSSI(i)) + " dBm  ch" + String(WiFi.channel(i)) + "  " +
         securityName(WiFi.encryptionType(i)) + "  " + (name.length() ? name : String("(hidden)")) + "\n";
  }
  WiFi.scanDelete();
  return s;
}

String run(String cmd) {
  cmd.trim();
  cmd.toLowerCase();
  if (cmd == "" || cmd == "help") return "commands: info, scan, led on, led off, help\n";
  if (cmd == "info") return info();
  if (cmd == "scan") return scanNetworks();
  if (cmd == "led on") { digitalWrite(LED_PIN, HIGH); return "led on\n"; }
  if (cmd == "led off") { digitalWrite(LED_PIN, LOW); return "led off\n"; }
  return "unknown command: " + cmd + " (try help)\n";
}

bool loggedIn() {
  if (server.authenticate(WEB_USER, password.c_str())) return true;
  server.requestAuthentication();
  return false;
}

void setupRoutes() {
  static const char *wanted[] = {"X-Guard", "X-Key"};
  server.collectHeaders(wanted, 2);

  server.on("/", HTTP_GET, []() {
    if (loggedIn()) server.send_P(200, "text/html", PAGE);
  });

  server.on("/cmd", HTTP_POST, []() {
    if (!loggedIn()) return;
    // Other websites cannot add this header, so they cannot send commands.
    if (server.header("X-Guard") != "1") { server.send(403, "text/plain", "forbidden\n"); return; }
    server.send(200, "text/plain; charset=utf-8", run(server.arg("c")));
  });

  // Wireless update: the first function replies, the second receives the file.
  server.on("/update", HTTP_POST,
    []() {
      if (server.header("X-Key") != password) { server.send(403, "text/plain", "forbidden\n"); return; }
      server.send(otaOk ? 200 : 500, "text/plain", otaOk ? "updated, rebooting\n" : "update failed\n");
      if (otaOk) { delay(500); ESP.restart(); }
    },
    []() {
      if (server.header("X-Key") != password) return;
      HTTPUpload &up = server.upload();
      if (up.status == UPLOAD_FILE_START) { otaOk = false; Update.begin(UPDATE_SIZE_UNKNOWN); }
      else if (up.status == UPLOAD_FILE_WRITE) Update.write(up.buf, up.currentSize);
      else if (up.status == UPLOAD_FILE_END) otaOk = Update.end(true);
      else if (up.status == UPLOAD_FILE_ABORTED) Update.abort();
    });
}

void joinHomeWiFi() {
  String ssid = prefs.getString("ssid", "");
  if (ssid.isEmpty()) return;
  Serial.println("home wifi: connecting");
  WiFi.begin(ssid.c_str(), prefs.getString("pass", "").c_str());
  joinStarted = millis();
}

// USB-only commands. Wi-Fi details arrive this way and are never echoed back.
void handleSerial(const String &line) {
  if (line.startsWith("ssid ")) {
    pendingSsid = line.substring(5);
    Serial.println("ssid received");
  } else if (line.startsWith("pass ")) {
    if (pendingSsid.isEmpty()) { Serial.println("send ssid first"); return; }
    prefs.putString("ssid", pendingSsid);
    prefs.putString("pass", line.substring(5));
    Serial.println("wifi saved");
    WiFi.disconnect();
    delay(200);
    joinHomeWiFi();
  } else if (line == "login") {
    Serial.println("login: " + String(WEB_USER) + " / " + password);
  } else {
    Serial.print(run(line));
  }
}

void readSerial() {
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n') {
      if (serialLine.endsWith("\r")) serialLine.remove(serialLine.length() - 1);
      if (serialLine.length()) handleSerial(serialLine);
      serialLine = "";
    } else if (serialLine.length() < 200) {
      serialLine += ch;
    }
  }
}

void watchHomeWiFi() {
  bool up = WiFi.status() == WL_CONNECTED;
  if (up && !wasConnected) {
    joinStarted = 0;
    Serial.println("home wifi: connected, ip " + WiFi.localIP().toString());
  }
  if (!up && wasConnected) {
    lastRetry = millis();
    Serial.println("home wifi: lost");
  }
  wasConnected = up;
  if (up) return;

  if (joinStarted && millis() - joinStarted > JOIN_TIMEOUT_MS) {
    // Stop searching, otherwise the hotspot keeps hopping channels.
    WiFi.disconnect();
    joinStarted = 0;
    lastRetry = millis();
    Serial.println("home wifi: failed (check name, password, and that it is 2.4 GHz)");
  } else if (!joinStarted && millis() - lastRetry > RETRY_EVERY_MS) {
    lastRetry = millis();
    joinHomeWiFi();
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(LED_PIN, OUTPUT);
  prefs.begin("guard");

  WiFi.persistent(false);
  WiFi.setHostname(HOSTNAME);
  WiFi.mode(WIFI_AP_STA);

  password = prefs.getString("webpass", "");
  if (password.isEmpty()) {
    password = makePassword();  // random is only truly random once the radio is on
    prefs.putString("webpass", password);
  }
  WiFi.softAP(AP_SSID, password.c_str());

  MDNS.begin(HOSTNAME);
  MDNS.addService("http", "tcp", 80);
  setupRoutes();
  server.begin();

  Serial.println("\n=== Pocket Guard " + String(VERSION) + " ===");
  Serial.println("hotspot: " + String(AP_SSID) + "  password: " + password);
  Serial.println("page: http://192.168.4.1  user: " + String(WEB_USER) + "  (same password)");
  joinHomeWiFi();
}

void loop() {
  server.handleClient();
  readSerial();
  watchHomeWiFi();
  delay(2);
}
