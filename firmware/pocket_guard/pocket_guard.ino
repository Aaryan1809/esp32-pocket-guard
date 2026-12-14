// Pocket Guard: a small network watchdog on a single ESP32.
//   Level 1  own hotspot + web terminal
//   Level 2  joins home Wi-Fi, updates wirelessly, safe mode
//   Level 3  new-device alarm + Telegram alerts
//   Level 4  honeypot: fake login page (port 8080) and fake telnet (port 23)
//   Level 5  movement detection from changes in the Wi-Fi signal
// Use it only on a network you own.
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Update.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <esp_random.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <lwip/opt.h>
#include <lwip/etharp.h>
#include <ping/ping_sock.h>
#include <math.h>
#include <time.h>

// ---------------------------------------------------------------- settings
const char *VERSION = "level 5";
const char *AP_SSID = "PocketGuard";
const char *WEB_USER = "guard";
const char *HOSTNAME = "pocketguard";
const int LED_PIN = 2;
const unsigned long JOIN_TIMEOUT_MS = 20000;
const unsigned long RETRY_EVERY_MS = 60000;
const unsigned long LEARN_MS = 5UL * 60 * 1000;
const int MAX_DEVICES = 32;
const int MAX_EVENTS = 30;
const int ARP_BATCH = 6;  // the board's address table only holds 10 entries
const int TG_QUEUE = 6;

// ---------------------------------------------------------------- types
struct Device {
  uint8_t mac[6];
  uint32_t ip;
  uint32_t lastSeen;
  bool used;
  bool alerted;
};
struct ArpRow {
  uint32_t ip;
  uint8_t mac[6];
};
struct ArpJob {
  struct netif *nif;
  uint32_t base;
  int first;
  ArpRow rows[ARP_TABLE_SIZE];
  int found;
};

// ---------------------------------------------------------------- state
RTC_NOINIT_ATTR uint32_t crashMagic;  // survives a crash, not a power cut
RTC_NOINIT_ATTR uint32_t crashCount;
bool safeMode = false;

WebServer server(80);
WebServer honeyWeb(8080);
WiFiServer honeyTelnet(23);
Preferences prefs;

String password;  // hotspot, web login and update key; made on first boot
String pendingSsid;
String serialLine;
unsigned long joinStarted = 0;
unsigned long lastRetry = 0;
bool wasConnected = false;
bool otaOk = false;
unsigned long ledOffAt = 0;

String events[MAX_EVENTS];
int eventNext = 0, eventTotal = 0;

String tgToken, tgChat;
String tgQueue[TG_QUEUE];
int tgHead = 0, tgCount = 0, tgFails = 0;
unsigned long tgNext = 0;

Device devices[MAX_DEVICES];
uint8_t trusted[MAX_DEVICES][6];
int trustedCount = 0;
unsigned long learnUntil = 0;  // 0 means not learning
int sweepHost = 1;
unsigned long sweepAt = 0;
ArpJob arp;

IPAddress honeyLastIp;
unsigned long honeyLastAlert = 0;
unsigned long honeyHits = 0;
WiFiClient telnet;
int telnetStep = 0;
String telnetUser, telnetLine;
unsigned long telnetStarted = 0;

volatile float csiScore = 0;
volatile uint32_t csiPackets = 0;
const int BINS = 52;        // usable frequency slots in each packet
const int TEMPLATES = 128;  // signal shapes remembered from the still room
uint8_t library[TEMPLATES][BINS];
volatile int librarySize = 0;
volatile int csiMode = 0;  // 0 ignore, 1 learn shapes, 2 compare
uint8_t routerMac[6];
uint8_t selfMac[6];
const int DUMP_MAX = 100;  // raw packets kept for "motion dump", used to tune the detector
int8_t dumpData[DUMP_MAX][128];
uint8_t dumpMeta[DUMP_MAX][4];  // signal type, rate, channel width, invalid-first-word flag
volatile int dumpCount = DUMP_MAX;
bool motionWanted = false, motionRunning = false, calibrating = false, moving = false;
unsigned long lastMovement = 0;
unsigned long calibrateStart = 0, motionTickAt = 0, secondAt = 0, lastMotionAlert = 0, quietUntil = 0;
float calSum = 0, calSumSq = 0;
int calN = 0, overCount = 0;
float threshold = 0;
float history[30];
int historyNext = 0;
float secondMax = 0;
uint32_t packetsBefore = 0, packetRate = 0;
esp_ping_handle_t pinger = nullptr;

// ---------------------------------------------------------------- pages
const char PAGE[] PROGMEM = R"HTML(<!doctype html>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Pocket Guard</title>
<style>
body{background:#0b0f0c;color:#3f6;font:14px/1.5 monospace;margin:0;padding:12px}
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

const char HONEY_PAGE[] PROGMEM = R"HTML(<!doctype html>
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Device Administration</title>
<body style="font-family:sans-serif;max-width:280px;margin:40px auto">
<h3>Device Administration</h3>
<form method="post" action="/login">
<p><input name="user" placeholder="Username">
<p><input name="pass" type="password" placeholder="Password">
<p><button>Sign in</button>
</form>)HTML";

const char *HELP =
  "info                  board status\n"
  "scan                  nearby Wi-Fi networks\n"
  "devices               what is on your Wi-Fi\n"
  "trust <n> | trust all mark devices as yours\n"
  "forget <n>            alert on that device again\n"
  "learn                 trust whatever appears for 5 min\n"
  "log | log clear       recent events\n"
  "telegram              phone alert setup\n"
  "motion on | off       movement sensing\n"
  "motion | motion graph movement status\n"
  "motion limit <number> higher = less sensitive\n"
  "led on | led off\n";

// ---------------------------------------------------------------- event log
String stamp() {
  time_t now = time(nullptr);
  if (now < 1700000000) return "+" + String(millis() / 1000) + "s";
  struct tm t;
  localtime_r(&now, &t);
  char buf[20];
  strftime(buf, sizeof buf, "%d/%m %H:%M:%S", &t);
  return String(buf);
}

// Text from strangers must not be able to forge log lines or send control codes.
String clean(const String &in) {
  String out;
  for (unsigned i = 0; i < in.length() && out.length() < 40; i++) {
    char c = in[i];
    out += (c >= 32 && c < 127) ? c : '?';
  }
  return out;
}

void logEvent(const String &what, bool notify) {
  events[eventNext] = stamp() + "  " + what;
  eventNext = (eventNext + 1) % MAX_EVENTS;
  if (eventTotal < MAX_EVENTS) eventTotal++;
  Serial.println("event: " + what);
  if (notify) queueTelegram("Pocket Guard: " + what);
}

String showLog() {
  if (!eventTotal) return "log is empty\n";
  String s;
  for (int i = 0; i < eventTotal; i++) s += events[(eventNext - eventTotal + i + MAX_EVENTS) % MAX_EVENTS] + "\n";
  return s;
}

// ---------------------------------------------------------------- telegram
String urlEncode(const String &in) {
  const char *hex = "0123456789ABCDEF";
  String out;
  for (unsigned i = 0; i < in.length(); i++) {
    uint8_t c = in[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
    else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
  }
  return out;
}

int telegramCode = 0;  // last answer from Telegram; below zero means no connection
String telegramError;  // why the last connection failed

bool telegramCall(const String &method, const String &body, String *reply) {
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();  // really check Telegram's certificate
  HTTPClient http;
  http.setTimeout(6000);
  if (!http.begin(client, "https://api.telegram.org/bot" + tgToken + "/" + method)) return false;
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  int code = http.POST(body);
  telegramCode = code;
  if (code < 0) {
    char why[100] = "";
    int number = client.lastError(why, sizeof why);
    IPAddress address;
    bool found = WiFi.hostByName("api.telegram.org", address);
    telegramError = "tls " + String(number) + " " + why + ", server " + (found ? address.toString() : String("not found")) +
                    ", largest free block " + String(ESP.getMaxAllocHeap() / 1024) + " KB";
  }
  if (reply) *reply = http.getString();
  http.end();
  return code == 200;
}

bool sendTelegram(const String &text) {
  return telegramCall("sendMessage", "chat_id=" + tgChat + "&text=" + urlEncode(text), nullptr);
}

void queueTelegram(const String &text) {
  if (tgToken.isEmpty() || tgChat.isEmpty() || tgCount >= TG_QUEUE) return;
  tgQueue[(tgHead + tgCount) % TG_QUEUE] = text;
  tgCount++;
}

void telegramTick() {
  if (!tgCount || WiFi.status() != WL_CONNECTED || (long)(millis() - tgNext) < 0) return;
  bool ok = sendTelegram(tgQueue[tgHead]);
  tgNext = millis() + (ok ? 2000 : 15000);
  if (ok || ++tgFails >= 3) {
    tgHead = (tgHead + 1) % TG_QUEUE;
    tgCount--;
    tgFails = 0;
  }
}

String telegramCommand(const String &arg) {
  if (arg == "") {
    if (tgToken.isEmpty()) return "not set up. Make a bot with @BotFather, then type: telegram <token>\n";
    if (tgChat.isEmpty()) return "token saved. Send your bot a message, then type: telegram link\n";
    return "linked\n";
  }
  if (arg == "off") {
    tgToken = ""; tgChat = ""; tgCount = 0;
    prefs.remove("tgtoken"); prefs.remove("tgchat");
    return "telegram removed\n";
  }
  if (arg == "test") {
    if (tgChat.isEmpty()) return "not linked yet\n";
    return sendTelegram("Pocket Guard test message") ? "sent\n" : "send failed\n";
  }
  if (arg == "link") {
    if (tgToken.isEmpty()) return "first type: telegram <token>\n";
    if (WiFi.status() != WL_CONNECTED) return "needs home Wi-Fi\n";
    String reply;
    if (!telegramCall("getUpdates", "offset=-1", &reply)) {
      if (telegramCode == 401 || telegramCode == 404) return "Telegram says the token is wrong. Copy it again from BotFather\n";
      return "could not reach Telegram (code " + String(telegramCode) + "): " + telegramError + "\n";
    }
    int at = reply.indexOf("\"chat\":{\"id\":");
    if (at < 0) return "no message found. Send your bot 'hi', then try again\n";
    at += 13;
    String id;
    while (at < (int)reply.length() && (isdigit(reply[at]) || reply[at] == '-')) id += reply[at++];
    tgChat = id;
    prefs.putString("tgchat", tgChat);
    return sendTelegram("Pocket Guard linked. Alerts will arrive here.") ? "linked, check Telegram\n" : "linked, but the test message failed\n";
  }
  String token = arg;  // forgive "<token>" typed with the brackets
  token.replace("<", "");
  token.replace(">", "");
  token.trim();
  if (token.indexOf(':') < 0 || token.length() < 30 || token.indexOf(' ') >= 0) return "that does not look like a bot token\n";
  tgToken = token; tgChat = "";
  prefs.putString("tgtoken", tgToken);
  prefs.remove("tgchat");
  return "token saved. Now send your bot 'hi' in Telegram, then type: telegram link\n";
}

// ---------------------------------------------------------------- level 3: devices
String macText(const uint8_t *m) {
  char buf[18];
  snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return String(buf);
}

int trustedIndex(const uint8_t *mac) {
  for (int i = 0; i < trustedCount; i++)
    if (memcmp(trusted[i], mac, 6) == 0) return i;
  return -1;
}

void saveTrusted() {
  if (trustedCount) prefs.putBytes("trusted", trusted, trustedCount * 6);
  else prefs.remove("trusted");
}

void loadTrusted() {
  size_t n = prefs.getBytesLength("trusted");
  if (n && n <= sizeof trusted && n % 6 == 0) {
    prefs.getBytes("trusted", trusted, n);
    trustedCount = n / 6;
  }
}

bool trustMac(const uint8_t *mac) {
  if (trustedIndex(mac) >= 0) return true;
  if (trustedCount >= MAX_DEVICES) return false;
  memcpy(trusted[trustedCount++], mac, 6);
  saveTrusted();
  return true;
}

void sawDevice(const uint8_t *mac, uint32_t ip) {
  int slot = -1, empty = -1, oldest = 0;
  for (int i = 0; i < MAX_DEVICES; i++) {
    if (!devices[i].used) { if (empty < 0) empty = i; continue; }
    // Match address and IP: a virtual machine on Wi-Fi shares its host's hardware address.
    if (memcmp(devices[i].mac, mac, 6) == 0 && devices[i].ip == ip) { slot = i; break; }
    if (devices[i].lastSeen < devices[oldest].lastSeen) oldest = i;
  }
  if (slot < 0) {
    slot = empty >= 0 ? empty : oldest;
    memcpy(devices[slot].mac, mac, 6);
    devices[slot].used = true;
    devices[slot].alerted = false;
  }
  devices[slot].ip = ip;
  devices[slot].lastSeen = millis();
  if (trustedIndex(mac) >= 0) return;
  if (learnUntil) {
    trustMac(mac);
  } else if (!devices[slot].alerted) {
    devices[slot].alerted = true;
    logEvent("new device " + macText(mac) + " at " + IPAddress(ip).toString(), true);
  }
}

// Runs inside the network task: read last round's answers, then ask the next few addresses.
esp_err_t arpExchange(void *ctx) {
  ArpJob *job = (ArpJob *)ctx;
  job->found = 0;
  for (size_t i = 0; i < ARP_TABLE_SIZE; i++) {
    ip4_addr_t *ip;
    struct netif *nif;
    struct eth_addr *mac;
    if (etharp_get_entry(i, &ip, &nif, &mac) && nif == job->nif) {
      job->rows[job->found].ip = ip->addr;
      memcpy(job->rows[job->found].mac, mac->addr, 6);
      job->found++;
    }
  }
  // Old answers stay in the table for minutes. Clear them so "seen" means seen now.
  if (job->first == 1) etharp_cleanup_netif(job->nif);
  for (int h = job->first; h < job->first + ARP_BATCH && h <= 254; h++) {
    ip4_addr_t target;
    target.addr = job->base | ((uint32_t)h << 24);
    etharp_request(job->nif, &target);
  }
  return ESP_OK;
}

void netWatchTick() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (learnUntil && (long)(millis() - learnUntil) >= 0) {
    learnUntil = 0;
    prefs.putBool("learned", true);
    logEvent("learning finished, " + String(trustedCount) + " devices trusted", true);
  }
  if ((long)(millis() - sweepAt) < 0) return;
  arp.nif = (struct netif *)esp_netif_get_netif_impl(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"));
  if (!arp.nif) return;
  arp.base = (uint32_t)WiFi.localIP() & 0x00FFFFFF;
  arp.first = sweepHost;
  if (esp_netif_tcpip_exec(arpExchange, &arp) != ESP_OK) return;
  for (int i = 0; i < arp.found; i++) sawDevice(arp.rows[i].mac, arp.rows[i].ip);
  if (sweepHost > 254) { sweepHost = 1; sweepAt = millis() + 30000; }
  else { sweepHost += ARP_BATCH; sweepAt = millis() + 350; }
}

int devicesSeen() {
  int n = 0;
  for (int i = 0; i < MAX_DEVICES; i++)
    if (devices[i].used) n++;
  return n;
}

// True when another address answered recently with the same hardware address.
bool sharesMac(int i) {
  for (int j = 0; j < MAX_DEVICES; j++)
    if (j != i && devices[j].used && memcmp(devices[j].mac, devices[i].mac, 6) == 0 && millis() - devices[j].lastSeen < 120000)
      return true;
  return false;
}

String listDevices() {
  String s = learnUntil ? "LEARNING: devices seen now are trusted automatically\n" : "";
  for (int i = 0; i < MAX_DEVICES; i++) {
    if (!devices[i].used) continue;
    s += String(i + 1) + "  " + IPAddress(devices[i].ip).toString() + "  " + macText(devices[i].mac) + "  " +
         (trustedIndex(devices[i].mac) >= 0 ? "trusted" : "NEW") + "  " +
         String((millis() - devices[i].lastSeen) / 1000) + "s ago" + (sharesMac(i) ? "  (shared MAC)" : "") + "\n";
  }
  if (!devicesSeen()) s += "nothing seen yet (a full sweep takes about 20 s)\n";
  return s;
}

int deviceNumber(const String &arg) {
  int i = arg.toInt() - 1;
  return (i >= 0 && i < MAX_DEVICES && devices[i].used) ? i : -1;
}

String trustCommand(const String &arg) {
  if (arg == "all") {
    int added = 0;
    for (int i = 0; i < MAX_DEVICES; i++)
      if (devices[i].used && trustedIndex(devices[i].mac) < 0 && trustMac(devices[i].mac)) added++;
    return "trusted " + String(added) + " more\n";
  }
  int i = deviceNumber(arg);
  if (i < 0) return "use: trust <number from devices>, or trust all\n";
  trustMac(devices[i].mac);
  return "trusted\n";
}

String forgetCommand(const String &arg) {
  int i = deviceNumber(arg);
  if (i < 0) return "use: forget <number from devices>\n";
  int t = trustedIndex(devices[i].mac);
  if (t >= 0) {
    memmove(trusted[t], trusted[t + 1], (trustedCount - t - 1) * 6);
    trustedCount--;
    saveTrusted();
  }
  if (learnUntil) { learnUntil = 0; prefs.putBool("learned", true); }
  devices[i].alerted = false;
  return "forgotten. It raises an alert the next time it is seen (within a minute)\n";
}

// ---------------------------------------------------------------- level 4: honeypot
void honeyHit(const IPAddress &from, const String &what) {
  bool notify = !(from == honeyLastIp) || millis() - honeyLastAlert > 60000;
  if (notify) { honeyLastIp = from; honeyLastAlert = millis(); }
  honeyHits++;
  logEvent("honeypot: " + from.toString() + " " + what, notify);
}

void setupHoneypot() {
  honeyWeb.on("/", HTTP_GET, []() {
    honeyHit(honeyWeb.client().remoteIP(), "opened the fake login page");
    honeyWeb.send_P(200, "text/html", HONEY_PAGE);
  });
  honeyWeb.on("/login", HTTP_POST, []() {
    // The password itself is never stored, only its length.
    honeyHit(honeyWeb.client().remoteIP(), "tried user '" + clean(honeyWeb.arg("user")) +
             "', password of " + String(honeyWeb.arg("pass").length()) + " chars");
    honeyWeb.send(401, "text/plain", "Invalid username or password\n");
  });
  honeyWeb.onNotFound([]() {
    if (honeyWeb.uri() != "/favicon.ico") honeyHit(honeyWeb.client().remoteIP(), "probed " + clean(honeyWeb.uri()));
    honeyWeb.send(404, "text/plain", "Not found\n");
  });
  honeyWeb.begin();
  honeyTelnet.begin();
}

void telnetTick() {
  if (!telnetStep) {
    WiFiClient c = honeyTelnet.accept();
    if (!c) return;
    telnet = c;
    telnetStep = 1;
    telnetLine = "";
    telnetStarted = millis();
    honeyHit(telnet.remoteIP(), "connected to fake telnet");
    telnet.print("\r\nlogin: ");
    return;
  }
  while (telnet.available()) {
    int c = telnet.read();
    if (c == 255) { telnet.read(); telnet.read(); continue; }  // telnet negotiation
    if (c == '\n') {
      if (telnetStep == 1) {
        telnetUser = telnetLine;
        telnetStep = 2;
        telnet.print("Password: ");
      } else {
        honeyHit(telnet.remoteIP(), "telnet login user '" + telnetUser + "', password of " + String(telnetLine.length()) + " chars");
        telnet.print("\r\nLogin incorrect\r\n");
        telnet.stop();
        telnetStep = 0;
        return;
      }
      telnetLine = "";
    } else if (c >= 32 && c < 127 && telnetLine.length() < 40) {
      telnetLine += (char)c;
    }
  }
  if (!telnet.connected() || millis() - telnetStarted > 30000) {
    telnet.stop();
    telnetStep = 0;
  }
}

// ---------------------------------------------------------------- level 5: movement
// Called by the radio for each packet. A still room produces a limited set of signal
// shapes. A person moving changes how the waves arrive, so new shapes appear.
void onCsi(void *ctx, wifi_csi_info_t *info) {
  // Only the router's replies to this board. Its broadcasts are sent differently and add noise.
  if (!info || !info->buf || memcmp(info->mac, routerMac, 6) != 0 || memcmp(info->dmac, selfMac, 6) != 0) return;
  if (dumpCount < DUMP_MAX) {
    int i = dumpCount;
    memset(dumpData[i], 0, 128);
    memcpy(dumpData[i], info->buf, info->len < 128 ? info->len : 128);
    dumpMeta[i][0] = info->rx_ctrl.sig_mode;
    dumpMeta[i][1] = info->rx_ctrl.sig_mode ? info->rx_ctrl.mcs : info->rx_ctrl.rate;
    dumpMeta[i][2] = info->rx_ctrl.cwb;
    dumpMeta[i][3] = info->first_word_invalid;
    dumpCount = i + 1;
  }
  csiPackets = csiPackets + 1;
  if (info->len < 128 || csiMode == 0) return;

  float amp[BINS];
  float sum = 0;
  for (int n = 0; n < BINS; n++) {
    int k = n < 26 ? 6 + n : 7 + n;  // slots 6-31 and 33-58; the rest are empty or invalid
    float a = info->buf[2 * k], b = info->buf[2 * k + 1];
    amp[n] = sqrtf(a * a + b * b);
    sum += amp[n];
  }
  if (sum <= 0) return;
  uint8_t shape[BINS];  // scaled by the total, so the radio's gain changes cancel out
  for (int n = 0; n < BINS; n++) {
    float v = amp[n] * BINS * 64.0f / sum;
    shape[n] = v > 255 ? 255 : (uint8_t)v;
  }

  if (csiMode == 1) {
    if (librarySize < TEMPLATES && csiPackets % 2 == 0) {
      memcpy(library[librarySize], shape, BINS);
      librarySize = librarySize + 1;
    }
    return;
  }
  if (!librarySize) return;
  int best = 1 << 30;
  for (int t = 0; t < librarySize; t++) {  // distance to the closest remembered shape
    int d = 0;
    for (int n = 0; n < BINS && d < best; n++) d += abs((int)shape[n] - (int)library[t][n]);
    if (d < best) best = d;
  }
  csiScore = csiScore + 0.2f * (best / (64.0f * BINS) - csiScore);
  // Keep learning slowly, so a moved chair stops counting as movement after a while.
  bool quiet = csiScore < 0.8f * threshold;
  if (threshold > 0 && csiPackets % (quiet ? 40 : 100) == 0)
    memcpy(library[esp_random() % librarySize], shape, BINS);
}

// Ping the router 20 times a second so there is a steady stream of signal to measure.
void startPinger() {
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  ip_addr_t target;
  ip_addr_set_ip4_u32(&target, (uint32_t)WiFi.gatewayIP());
  cfg.target_addr = target;
  cfg.count = ESP_PING_COUNT_INFINITE;
  cfg.interval_ms = 50;
  cfg.timeout_ms = 200;
  cfg.data_size = 8;
  esp_ping_callbacks_t cbs = {};
  if (esp_ping_new_session(&cfg, &cbs, &pinger) == ESP_OK) esp_ping_start(pinger);
}

bool startMotion() {
  if (WiFi.status() != WL_CONNECTED) return false;
  memcpy(routerMac, WiFi.BSSID(), 6);
  esp_wifi_get_mac(WIFI_IF_STA, selfMac);
  WiFi.setSleep(false);
  wifi_csi_config_t cfg = {};
  cfg.lltf_en = true;
  cfg.channel_filter_en = true;
  if (esp_wifi_set_csi_config(&cfg) != ESP_OK) return false;
  if (esp_wifi_set_csi_rx_cb(onCsi, nullptr) != ESP_OK) return false;
  if (esp_wifi_set_csi(true) != ESP_OK) return false;
  startPinger();
  motionRunning = true;
  return true;
}

void stopMotion() {
  if (!motionRunning) return;
  csiMode = 0;
  esp_wifi_set_csi(false);
  if (pinger) {
    esp_ping_stop(pinger);
    esp_ping_delete_session(pinger);
    pinger = nullptr;
  }
  motionRunning = false;
}

void startCalibration() {
  csiMode = 0;
  librarySize = 0;
  csiScore = 0;
  threshold = 0;
  calibrating = true;
  calibrateStart = millis();
  calSum = 0;
  calSumSq = 0;
  calN = 0;
}

void motionTick() {
  if (motionRunning && WiFi.status() != WL_CONNECTED) stopMotion();
  if (motionWanted && !motionRunning && WiFi.status() == WL_CONNECTED) {
    if (startMotion()) startCalibration();  // the library lives in RAM, so learn again
  }
  if (!motionRunning || millis() - motionTickAt < 100) return;
  motionTickAt = millis();
  float s = csiScore;
  if (s > secondMax) secondMax = s;
  if (millis() - secondAt >= 1000) {
    secondAt = millis();
    packetRate = csiPackets - packetsBefore;
    packetsBefore = csiPackets;
    history[historyNext] = secondMax;
    historyNext = (historyNext + 1) % 30;
    secondMax = 0;
  }
  if (calibrating) {  // 10 s to move away, 15 s learning the still room, 15 s measuring it
    unsigned long t = millis() - calibrateStart;
    if (t < 10000) return;
    if (t < 25000) { csiMode = 1; return; }
    csiMode = 2;
    if (t < 28000) return;  // let the score settle
    if (packetRate > 0) { calSum += s; calSumSq += s * s; calN++; }
    if (t < 40000) return;
    calibrating = false;
    if (calN < 50 || librarySize < 40) { csiMode = 0; logEvent("motion calibration failed: too little signal", false); return; }
    float mean = calSum / calN;
    float sd = sqrtf(fmaxf(0.0f, calSumSq / calN - mean * mean));
    threshold = mean + fmaxf(4 * sd, 0.6f * mean);
    logEvent("motion armed, threshold " + String(threshold, 3), true);
    return;
  }
  if (threshold <= 0 || packetRate == 0) return;
  if ((long)(millis() - quietUntil) < 0) { overCount = 0; return; }
  overCount = s > threshold ? overCount + 1 : 0;
  if (overCount >= 5) {  // above the line for half a second
    lastMovement = millis();
    if (!moving) {
      moving = true;
      digitalWrite(LED_PIN, HIGH);
      ledOffAt = millis() + 3000;
      if (millis() - lastMotionAlert > 30000) {
        lastMotionAlert = millis();
        logEvent("motion detected (score " + String(s, 3) + ")", true);
      }
    }
  } else if (moving && millis() - lastMovement > 5000) {
    moving = false;  // 5 s of quiet ends this movement, so one walk gives one alert
  }
}

String motionCommand(const String &arg) {
  if (safeMode) return "safe mode: movement sensing is off\n";
  if (arg == "on" || arg == "calibrate") {
    if (WiFi.status() != WL_CONNECTED) return "needs home Wi-Fi\n";
    motionWanted = true;
    prefs.putBool("motion", true);
    if (!motionRunning && !startMotion()) return "could not start movement sensing\n";
    startCalibration();
    return "calibrating: move away and keep the room still for 40 seconds\n";
  }
  if (arg == "off") {
    motionWanted = false;
    calibrating = false;
    prefs.putBool("motion", false);
    stopMotion();
    return "motion off\n";
  }
  if (!motionRunning) return "motion is off. Type: motion on\n";
  if (arg.startsWith("limit ")) {
    float value = arg.substring(6).toFloat();
    if (value <= 0 || value > 2) return "use: motion limit 0.15 (higher is less sensitive)\n";
    threshold = value;
    return "alert line set to " + String(threshold, 3) + "\n";
  }
  if (arg == "dump") {
    dumpCount = 0;
    unsigned long started = millis();
    while (dumpCount < DUMP_MAX && millis() - started < 8000) delay(10);
    int n = dumpCount;
    dumpCount = DUMP_MAX;
    String s;
    s.reserve(n * 270 + 16);
    const char *hex = "0123456789abcdef";
    for (int i = 0; i < n; i++) {
      s += String(dumpMeta[i][0]) + "," + String(dumpMeta[i][1]) + "," + String(dumpMeta[i][2]) + "," + String(dumpMeta[i][3]) + ",";
      for (int k = 0; k < 128; k++) {
        uint8_t v = (uint8_t)dumpData[i][k];
        s += hex[v >> 4];
        s += hex[v & 15];
      }
      s += '\n';
    }
    return s;
  }
  if (arg == "graph") {
    String s = "last 30 s, oldest first. '|' is the alert line\n";
    for (int i = 0; i < 30; i++) {
      float v = history[(historyNext + i) % 30];
      int bar = threshold > 0 ? (int)(v / threshold * 20) : 0;
      String line;
      for (int k = 0; k < 36; k++) line += k == 20 ? '|' : (k < bar ? '#' : ' ');
      s += line + "\n";
    }
    return s;
  }
  return String(calibrating ? "calibrating" : (moving ? "armed, movement now" : "armed, quiet")) + "\nsignal samples per second: " + String(packetRate) +
         "\nscore: " + String((float)csiScore, 3) + "  alert above: " + String(threshold, 3) + "\n";
}

// ---------------------------------------------------------------- commands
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
  s += "free RAM  : " + String(ESP.getFreeHeap() / 1024) + " KB\n";
  s += "chip temp : " + String(temperatureRead(), 1) + " C (rough)\n";
  s += "uptime    : " + String(millis() / 1000) + " s\n";
  s += "hotspot   : " + WiFi.softAPIP().toString() + " (" + String(WiFi.softAPgetStationNum()) + " connected)\n";
  s += "home wifi : " + (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("not connected")) + "\n";
  s += "devices   : " + String(devicesSeen()) + " seen, " + String(trustedCount) + " trusted\n";
  s += "telegram  : " + String(tgChat.isEmpty() ? "not linked" : "linked") + "\n";
  s += "honeypot  : " + String(honeyHits) + " hits\n";
  s += "motion    : " + String(motionRunning ? (calibrating ? "calibrating" : "armed") : "off") + "\n";
  if (safeMode) s += "SAFE MODE: extra features are off after repeated crashes\n";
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

String run(String line) {
  line.trim();
  int space = line.indexOf(' ');
  String cmd = space < 0 ? line : line.substring(0, space);
  String arg = space < 0 ? String("") : line.substring(space + 1);
  cmd.toLowerCase();
  arg.trim();
  String low = arg;
  low.toLowerCase();

  if (cmd == "" || cmd == "help") return String(HELP);
  if (cmd == "info") return info();
  if (cmd == "scan") {
    String result = scanNetworks();  // scanning changes channels, so mute motion briefly
    quietUntil = millis() + 8000;
    return result;
  }
  if (cmd == "led") {
    digitalWrite(LED_PIN, low == "on" ? HIGH : LOW);
    return String(low == "on" ? "led on\n" : "led off\n");
  }
  if (cmd == "devices") return listDevices();
  if (cmd == "trust") return trustCommand(low);
  if (cmd == "forget") return forgetCommand(low);
  if (cmd == "learn") {
    learnUntil = millis() + LEARN_MS;
    return "learning for 5 minutes: devices seen are trusted\n";
  }
  if (cmd == "log") {
    if (low == "clear") { eventTotal = 0; return "log cleared\n"; }
    return showLog();
  }
  // A bot token is case sensitive, so only the keywords are lowercased.
  if (cmd == "telegram") return telegramCommand((low == "off" || low == "link" || low == "test") ? low : arg);
  if (cmd == "motion") return motionCommand(low);
  return "unknown command: " + cmd + " (try help)\n";
}

// ---------------------------------------------------------------- web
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
      if (up.status == UPLOAD_FILE_START) { otaOk = false; stopMotion(); Update.begin(UPDATE_SIZE_UNKNOWN); }
      else if (up.status == UPLOAD_FILE_WRITE) Update.write(up.buf, up.currentSize);
      else if (up.status == UPLOAD_FILE_END) otaOk = Update.end(true);
      else if (up.status == UPLOAD_FILE_ABORTED) Update.abort();
    });
}

// ---------------------------------------------------------------- Wi-Fi and USB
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
    configTime(19800, 0, "pool.ntp.org", "time.google.com");  // India time
    if (!prefs.getBool("learned", false)) learnUntil = millis() + LEARN_MS;
    sweepHost = 1;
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

// ---------------------------------------------------------------- main
void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(LED_PIN, OUTPUT);

  // Three crashes in a row: start only Wi-Fi, terminal and update, so a fix can be sent.
  esp_reset_reason_t why = esp_reset_reason();
  bool crashed = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT;
  if (crashMagic != 0x50474431 || !crashed) { crashMagic = 0x50474431; crashCount = 0; }
  if (crashed) crashCount++;
  safeMode = crashCount >= 3;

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

  tgToken = prefs.getString("tgtoken", "");
  tgChat = prefs.getString("tgchat", "");
  motionWanted = prefs.getBool("motion", false);
  loadTrusted();

  MDNS.begin(HOSTNAME);
  MDNS.addService("http", "tcp", 80);
  setupRoutes();
  server.begin();
  if (!safeMode) setupHoneypot();

  Serial.println("\n=== Pocket Guard " + String(VERSION) + (safeMode ? " (SAFE MODE) ===" : " ==="));
  Serial.println("hotspot: " + String(AP_SSID) + "  password: " + password);
  Serial.println("page: http://192.168.4.1  user: " + String(WEB_USER) + "  (same password)");
  joinHomeWiFi();
}

void loop() {
  server.handleClient();
  readSerial();
  watchHomeWiFi();
  if (!safeMode) {
    honeyWeb.handleClient();
    telnetTick();
    netWatchTick();
    motionTick();
    telegramTick();
  }
  if (ledOffAt && (long)(millis() - ledOffAt) >= 0) { digitalWrite(LED_PIN, LOW); ledOffAt = 0; }
  if (millis() > 60000) crashCount = 0;
  delay(2);
}
