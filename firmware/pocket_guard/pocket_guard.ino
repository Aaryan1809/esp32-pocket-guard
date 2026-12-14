// Pocket Guard: a small home watchdog on a single ESP32.
//   - watches who is on your Wi-Fi (ARP sweep), with names and "who's home"
//   - senses movement from changes in the Wi-Fi signal (CSI)
//   - keeps a fake router page (port 8080) and fake telnet (port 23)
//   - shows it all on a web dashboard and in Telegram
//   - updates itself over Wi-Fi, with a safe mode if it keeps crashing
// Use it only on a network you own.
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Update.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <cJSON.h>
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
#include "ui.h"

// ---------------------------------------------------------------- settings
const char *VERSION = "2.0";
const char *AP_SSID = "PocketGuard";
const char *WEB_USER = "guard";
const char *HOSTNAME = "pocketguard";
const int LED_PIN = 2;
const unsigned long JOIN_TIMEOUT_MS = 20000;
const unsigned long RETRY_EVERY_MS = 60000;
const unsigned long LEARN_MS = 5UL * 60 * 1000;
const unsigned long AWAY_AFTER_MS = 10UL * 60 * 1000;  // a family phone unseen this long has left
const unsigned long BOOT_GRACE_MS = 3UL * 60 * 1000;   // time to find phones after connecting
const int SUMMARY_HOUR = 21;                           // daily summary, India time
const int MAX_DEVICES = 32;
const int MAX_KNOWN = 24;
const int MAX_EVENTS = 30;
const int ARP_BATCH = 6;  // the board's address table only holds 10 entries
const int HIST = 120;     // seconds shown in the movement graph
const char *KEYBOARD = "{\"keyboard\":[[\"Status\",\"Who's home?\"],[\"Today\",\"Away mode\"]],\"resize_keyboard\":true,\"is_persistent\":true}";

// ---------------------------------------------------------------- types
enum Kind { EV_SYSTEM, EV_DEVICE, EV_ARRIVE, EV_LEAVE, EV_MOTION, EV_DOOR, EV_LOGIN };
struct Event {
  time_t when;
  uint32_t ms;  // used for the time when the clock was not set yet
  uint8_t kind;
  String text;
};
struct Device {
  uint8_t mac[6];
  uint32_t ip;
  uint32_t lastSeen;
  bool used;
  bool alerted;
};
struct Known {  // saved in flash
  uint8_t mac[6];
  uint8_t person;  // 1 = a phone that leaves the house with someone
  char name[25];
};
struct Today {
  uint32_t day;
  uint16_t movements, devices, door;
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
unsigned long joinStarted = 0, lastRetry = 0, connectedAt = 0, ledOffAt = 0;
bool wasConnected = false, otaOk = false;
volatile bool updating = false;

Event events[MAX_EVENTS];
int eventNext = 0, eventTotal = 0;

String tgToken, tgChat;  // changed only by the main loop; the Telegram task reads them under tgLock
SemaphoreHandle_t tgLock;
QueueHandle_t outbox, inbox;  // messages waiting to be sent, and button presses received
volatile int tgCode = 0;

Device devices[MAX_DEVICES];
uint8_t trusted[MAX_DEVICES][6];
int trustedCount = 0;
Known known[MAX_KNOWN];
int knownCount = 0;
uint8_t presence[MAX_KNOWN];  // 0 not sure yet, 1 home, 2 away
uint32_t personSeen[MAX_KNOWN];
uint8_t forgotten[6];  // last device the user asked to be alerted about again
const int MAX_ALERTED = 24;
uint8_t alertedMacs[MAX_ALERTED][6];  // unknown devices already reported today, kept across restarts
int alertedCount = 0;
TaskHandle_t tgTask = nullptr;
const char *startReason = "";
unsigned long measureStart = 0, retryAt = 0;
unsigned long learnUntil = 0;  // 0 means not learning
int sweepHost = 1;
unsigned long sweepAt = 0;
ArpJob arp;

Today today;
uint32_t summaryDay = 0;
bool awayOnly = false;
uint8_t missions = 0;  // bit 0 fake login, 1 telnet scan, 2 new-device alarm, 3 sneak

IPAddress visitIp;
unsigned long visitAt = 0, loginAt = 0;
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
bool motionWanted = false, motionRunning = false, calibrating = false, moving = false;
bool reported = false, reportedOngoing = false;
unsigned long calibrateStart = 0, motionTickAt = 0, secondAt = 0, quietUntil = 0;
unsigned long moveStart = 0, lastMovement = 0, lastMotionAlert = 0;
float calSum = 0, calSumSq = 0;
int calN = 0, overCount = 0, moveEvent = 0;
float threshold = 0, baseThreshold = 0, sens = 1.0f, peakRatio = 0, secondMax = 0;
uint16_t history[HIST];  // movement level each second, 100 = the alert line
int historyNext = 0;
uint32_t packetsBefore = 0, packetRate = 0;
String lastMoveText;
esp_ping_handle_t pinger = nullptr;

int sneakState = 0;  // 0 idle, 1 get ready, 2 watching, 3 finished
unsigned long sneakAt = 0;
bool sneakCaught = false;

// ---------------------------------------------------------------- small helpers
// Text from strangers must not be able to forge lines or send control codes.
String clean(const String &in) {
  String out;
  for (unsigned i = 0; i < in.length() && out.length() < 30; i++) {
    char c = in[i];
    out += (c >= 32 && c < 127) ? c : '?';
  }
  return out;
}

// Stops a stranger's text turning into a clickable link in Telegram.
String defang(String s) {
  s.replace(".", "[.]");
  return s;
}

// A name typed by the owner: any language, at most 24 bytes.
String cleanName(const String &in) {
  String out;
  unsigned i = 0;
  for (; i < in.length() && out.length() < 24; i++) {
    uint8_t c = in[i];
    if (c >= 32 && c != 127) out += (char)c;
  }
  if (i < in.length() && ((uint8_t)in[i] & 0xC0) == 0x80) {  // do not cut a character in half
    while (out.length() && ((uint8_t)out[out.length() - 1] & 0xC0) == 0x80) out.remove(out.length() - 1);
    if (out.length()) out.remove(out.length() - 1);
  }
  out.trim();
  return out;
}

String quoted(const String &in) {  // a JSON string
  String out = "\"";
  for (unsigned i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else out += ((uint8_t)c < 32) ? ' ' : c;
  }
  out += '"';
  return out;
}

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

String timeText(time_t when, const char *format) {
  if (when < 1700000000) return "";  // clock not set yet
  struct tm t;
  localtime_r(&when, &t);
  char buf[24];
  strftime(buf, sizeof buf, format, &t);
  String s = buf;
  if (s.startsWith("0")) s.remove(0, 1);
  s.replace("AM", "am");
  s.replace("PM", "pm");
  return s;
}

String lasted(unsigned long seconds) {
  if (seconds < 2) return "just a moment";
  if (seconds < 60) return "lasted " + String(seconds) + " s";
  return "lasted " + String(seconds / 60) + " min " + String(seconds % 60) + " s";
}

String macText(const uint8_t *m) {
  char buf[18];
  snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return String(buf);
}

// ---------------------------------------------------------------- events
void sendPhone(const String &text) {
  if (tgChat.isEmpty() || !outbox) return;
  char *copy = strdup(text.c_str());
  if (copy && xQueueSend(outbox, &copy, 0) != pdTRUE) free(copy);
}

int addEvent(int kind, const String &text, bool tellPhone) {
  const char *icons[] = {"\xF0\x9F\x9B\xA1", "\xF0\x9F\x93\xB1", "\xF0\x9F\x8F\xA0", "\xF0\x9F\x91\x8B",
                         "\xF0\x9F\x9A\xB6", "\xF0\x9F\x9A\xAA", "\xF0\x9F\x94\x91"};
  int at = eventNext;
  events[at].when = time(nullptr);
  events[at].ms = millis();
  events[at].kind = kind;
  events[at].text = text;
  eventNext = (eventNext + 1) % MAX_EVENTS;
  if (eventTotal < MAX_EVENTS) eventTotal++;
  Serial.println("event: " + text);
  if (tellPhone) sendPhone(String(icons[kind]) + " " + text);
  return at;
}

// Events from before the clock was set get their time worked out afterwards.
time_t eventTime(const Event &e) {
  if (e.when >= 1700000000) return e.when;
  time_t now = time(nullptr);
  return now >= 1700000000 ? now - (millis() - e.ms) / 1000 : 0;
}

String showLog() {
  if (!eventTotal) return "log is empty\n";
  String s;
  for (int i = 0; i < eventTotal; i++) {
    Event &e = events[(eventNext - eventTotal + i + MAX_EVENTS) % MAX_EVENTS];
    s += timeText(eventTime(e), "%d/%m %I:%M %p") + "  " + e.text + "\n";
  }
  return s;
}

void completeMission(int bit) {
  const char *names[] = {"you knocked on the fake door", "the honeypot caught your scan", "you set off the new-device alarm",
                         "you sneaked past the sensor"};
  if (missions & (1 << bit)) return;
  missions |= 1 << bit;
  prefs.putUChar("missions", missions);
  addEvent(EV_SYSTEM, String("Mission complete: ") + names[bit], false);
}

void saveToday() {
  prefs.putBytes("today", &today, sizeof today);
}

// ---------------------------------------------------------------- devices: trust, names, people
int trustedIndex(const uint8_t *mac) {
  for (int i = 0; i < trustedCount; i++)
    if (memcmp(trusted[i], mac, 6) == 0) return i;
  return -1;
}

void saveTrusted() {
  if (trustedCount) prefs.putBytes("trusted", trusted, trustedCount * 6);
  else prefs.remove("trusted");
}

bool trustMac(const uint8_t *mac) {
  if (trustedIndex(mac) >= 0) return true;
  if (trustedCount >= MAX_DEVICES) return false;
  memcpy(trusted[trustedCount++], mac, 6);
  saveTrusted();
  return true;
}

int findKnown(const uint8_t *mac) {
  for (int k = 0; k < knownCount; k++)
    if (memcmp(known[k].mac, mac, 6) == 0) return k;
  return -1;
}

int addKnown(const uint8_t *mac) {
  int k = findKnown(mac);
  if (k >= 0) return k;
  if (knownCount < MAX_KNOWN) k = knownCount++;
  else
    for (int i = 0; i < MAX_KNOWN && k < 0; i++)
      if (!known[i].name[0] && !known[i].person) k = i;
  if (k < 0) return -1;
  memset(&known[k], 0, sizeof(Known));
  memcpy(known[k].mac, mac, 6);
  presence[k] = 0;
  return k;
}

void saveKnown() {
  prefs.putBytes("known", known, knownCount * sizeof(Known));
}

void loadSaved() {
  size_t n = prefs.getBytesLength("trusted");
  if (n && n <= sizeof trusted && n % 6 == 0) {
    prefs.getBytes("trusted", trusted, n);
    trustedCount = n / 6;
  }
  n = prefs.getBytesLength("known");
  if (n && n <= sizeof known && n % sizeof(Known) == 0) {
    prefs.getBytes("known", known, n);
    knownCount = n / sizeof(Known);
  }
  if (prefs.getBytesLength("today") == sizeof today) prefs.getBytes("today", &today, sizeof today);
  summaryDay = prefs.getUInt("summary", 0);
  awayOnly = prefs.getBool("away", false);
  missions = prefs.getUChar("missions", 0);
  sens = prefs.getFloat("sens", 1.0f);
  n = prefs.getBytesLength("alerted");
  if (n && n <= sizeof alertedMacs && n % 6 == 0) {
    prefs.getBytes("alerted", alertedMacs, n);
    alertedCount = n / 6;
  }
}

void saveAlerted() {
  if (alertedCount) prefs.putBytes("alerted", alertedMacs, alertedCount * 6);
  else prefs.remove("alerted");
}

int alertedIndex(const uint8_t *mac) {
  for (int i = 0; i < alertedCount; i++)
    if (memcmp(alertedMacs[i], mac, 6) == 0) return i;
  return -1;
}

void rememberAlerted(const uint8_t *mac) {
  if (alertedCount == MAX_ALERTED) {  // drop the oldest
    memmove(alertedMacs[0], alertedMacs[1], (MAX_ALERTED - 1) * 6);
    alertedCount--;
  }
  memcpy(alertedMacs[alertedCount++], mac, 6);
  saveAlerted();
}

void forgetAlerted(const uint8_t *mac) {
  int i = alertedIndex(mac);
  if (i < 0) return;
  memmove(alertedMacs[i], alertedMacs[i + 1], (alertedCount - i - 1) * 6);
  alertedCount--;
  saveAlerted();
}

// A friendly name for a device that has not been named.
String guessKind(const uint8_t *mac, uint32_t ip) {
  if (ip == (uint32_t)WiFi.gatewayIP()) return "Your router";
  if (mac[0] == 0x08 && mac[1] == 0x00 && mac[2] == 0x27) return "Virtual machine";
  if (mac[0] & 0x02) return "Phone or laptop";  // private address, as modern phones use
  return "Unnamed device";
}

String nameOf(const uint8_t *mac, uint32_t ip) {
  int k = findKnown(mac);
  if (k >= 0 && known[k].name[0]) return String(known[k].name);
  return guessKind(mac, ip) + " (." + String(ip >> 24) + ")";
}

String nameForIp(const IPAddress &ip) {
  for (int i = 0; i < MAX_DEVICES; i++)
    if (devices[i].used && devices[i].ip == (uint32_t)ip) return nameOf(devices[i].mac, devices[i].ip);
  return "an unknown device (." + String(ip[3]) + ")";
}

String personName(int k) {
  return known[k].name[0] ? String(known[k].name) : "A family phone";
}

bool hasPeople() {
  for (int k = 0; k < knownCount; k++)
    if (known[k].person) return true;
  return false;
}

bool anyoneHome() {  // "not sure yet" counts as home
  for (int k = 0; k < knownCount; k++)
    if (known[k].person && presence[k] != 2) return true;
  return false;
}

void personAnswered(const uint8_t *mac) {
  int k = findKnown(mac);
  if (k < 0 || !known[k].person) return;
  personSeen[k] = millis();
  if (presence[k] == 2) addEvent(EV_ARRIVE, personName(k) + " came home", true);
  presence[k] = 1;
}

void presenceTick() {
  static unsigned long at = 0;
  if (WiFi.status() != WL_CONNECTED || millis() - at < 2000) return;
  at = millis();
  for (int k = 0; k < knownCount; k++) {
    if (!known[k].person) continue;
    if (presence[k] == 1 && millis() - personSeen[k] > AWAY_AFTER_MS) {
      presence[k] = 2;
      addEvent(EV_LEAVE, personName(k) + " left home", true);
    } else if (presence[k] == 0 && millis() - connectedAt > BOOT_GRACE_MS) {
      presence[k] = 2;  // never answered since start: away, without a message
    }
  }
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
  personAnswered(mac);
  if (trustedIndex(mac) >= 0) return;
  if (learnUntil) {
    trustMac(mac);
  } else if (!devices[slot].alerted) {
    devices[slot].alerted = true;
    if (alertedIndex(mac) >= 0) return;  // already reported today
    rememberAlerted(mac);
    today.devices++;
    saveToday();
    addEvent(EV_DEVICE, "New device on your Wi-Fi: " + nameOf(mac, ip) + ". Is it yours?", true);
    if (memcmp(mac, forgotten, 6) == 0) completeMission(2);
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
    addEvent(EV_SYSTEM, "Finished learning: " + String(trustedCount) + " devices are on your list", true);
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
    int k = findKnown(devices[i].mac);
    s += String(i + 1) + "  " + nameOf(devices[i].mac, devices[i].ip) + (k >= 0 && known[k].person ? "  [family phone]" : "") +
         "\n     " + IPAddress(devices[i].ip).toString() + "  " + macText(devices[i].mac) + "  " +
         (trustedIndex(devices[i].mac) >= 0 ? "trusted" : "NEW") + "  " + String((millis() - devices[i].lastSeen) / 1000) +
         "s ago" + (sharesMac(i) ? "  (shared MAC)" : "") + "\n";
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
  return "Added to your list\n";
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
  forgetAlerted(devices[i].mac);
  memcpy(forgotten, devices[i].mac, 6);
  return "Removed from your list. You get an alert when it is next seen (within a minute)\n";
}

String nameCommand(const String &number, const String &text) {
  int i = deviceNumber(number);
  if (i < 0) return "use: name <number from devices> <name>\n";
  int k = addKnown(devices[i].mac);
  if (k < 0) return "the name list is full\n";
  String name = cleanName(text);
  strlcpy(known[k].name, name.c_str(), sizeof known[k].name);
  saveKnown();
  if (name.isEmpty()) return "Name removed\n";
  trustMac(devices[i].mac);  // naming a device means it is yours
  return "Saved: " + name + "\n";
}

String personCommand(const String &number, const String &value) {
  int i = deviceNumber(number);
  if (i < 0 || (value != "on" && value != "off")) return "use: person <number from devices> on|off\n";
  int k = addKnown(devices[i].mac);
  if (k < 0) return "the name list is full\n";
  known[k].person = value == "on";
  presence[k] = 1;
  personSeen[k] = devices[i].lastSeen;
  saveKnown();
  if (known[k].person) trustMac(devices[i].mac);
  else if (awayOnly && !hasPeople()) { awayOnly = false; prefs.putBool("away", false); }
  return known[k].person ? "Marked as a family phone\n" : "No longer a family phone\n";
}

String awayText() {
  if (!hasPeople()) return "Mark a family phone first (Devices tab, or: person <n> on).\n";
  return awayOnly ? "Away mode ON: movement messages only when no family phone is home.\n"
                  : "Away mode OFF: you get every movement message.\n";
}

void setAway(bool on) {
  if (on && !hasPeople()) return;
  awayOnly = on;
  prefs.putBool("away", on);
}

// ---------------------------------------------------------------- what Telegram and the terminal can ask
String whoText() {
  if (!hasPeople()) return "No family phones marked yet. Open the dashboard, tap Devices, and turn on Family phone.\n";
  String s;
  const char *words[] = {"checking", "home", "away"};
  for (int k = 0; k < knownCount; k++)
    if (known[k].person) s += personName(k) + ": " + words[presence[k]] + "\n";
  return s;
}

String todayText() {
  return "Today: " + String(today.movements) + " movements, " + String(today.devices) + " new devices, " +
         String(today.door) + " fake-door visits.\n";
}

String statusText() {
  String s;
  if (!motionRunning) s = "Movement sensor is off.";
  else if (calibrating) s = "Still learning the room.";
  else if (threshold <= 0) s = "The sensor could not learn the room.";
  else s = moving ? "Movement right now." : "All quiet.";
  if (lastMoveText.length()) s += "\nLast: " + lastMoveText;
  s += "\n" + whoText() + awayText();
  return s;
}

void inboxTick() {
  char *message;
  if (!inbox || xQueueReceive(inbox, &message, 0) != pdTRUE) return;
  String t = message;
  free(message);
  t.trim();
  t.toLowerCase();
  String reply;
  if (t.endsWith("status")) reply = statusText();
  else if (t.startsWith("who") || t == "/who") reply = whoText();
  else if (t.endsWith("today")) reply = todayText();
  else if (t.startsWith("away") || t == "/away") { setAway(!awayOnly); reply = awayText(); }
  else reply = "Tap a button below: Status, Who's home?, Today or Away mode.";
  sendPhone(reply);
}

// Once a day, at SUMMARY_HOUR, and a fresh count after midnight.
void dayTick() {
  static unsigned long at = 0;
  if (millis() - at < 10000) return;
  at = millis();
  time_t now = time(nullptr);
  if (now < 1700000000) return;
  uint32_t day = (now + 19800) / 86400;
  if (day != today.day) {
    today = {day, 0, 0, 0};
    saveToday();
    alertedCount = 0;  // a new day: remind about unknown devices once more
    saveAlerted();
    for (int i = 0; i < MAX_DEVICES; i++) devices[i].alerted = false;
  }
  struct tm t;
  localtime_r(&now, &t);
  if (t.tm_hour >= SUMMARY_HOUR && summaryDay != day && !tgChat.isEmpty()) {
    summaryDay = day;
    prefs.putUInt("summary", day);
    sendPhone("\xF0\x9F\x93\x8A " + todayText());
  }
}

// ---------------------------------------------------------------- telegram
int telegramPost(NetworkClientSecure &client, HTTPClient &http, const String &token, const char *method,
                 const String &body, String *reply) {
  if (!http.begin(client, "https://api.telegram.org/bot" + token + "/" + method)) return -100;
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  int code = http.POST(body);
  if (code > 0) {
    String answer = http.getString();  // read it all so the connection can be used again
    if (reply) *reply = answer;
  }
  http.end();
  return code;
}

// Picks the newest entry out of a getUpdates answer.
bool readUpdate(const String &reply, long long &updateId, String &chat, String &text) {
  cJSON *root = cJSON_Parse(reply.c_str());
  cJSON *list = cJSON_GetObjectItem(root, "result");
  cJSON *item = cJSON_GetArrayItem(list, cJSON_GetArraySize(list) - 1);
  cJSON *id = cJSON_GetObjectItem(item, "update_id");
  cJSON *message = cJSON_GetObjectItem(item, "message");
  cJSON *chatId = cJSON_GetObjectItem(cJSON_GetObjectItem(message, "chat"), "id");
  cJSON *body = cJSON_GetObjectItem(message, "text");
  bool found = cJSON_IsNumber(id);
  if (found) updateId = (long long)id->valuedouble;
  if (cJSON_IsNumber(chatId)) {
    char buf[24];
    snprintf(buf, sizeof buf, "%.0f", chatId->valuedouble);
    chat = buf;
  }
  if (cJSON_IsString(body)) text = body->valuestring;
  cJSON_Delete(root);
  return found;
}

// Talks to Telegram on the second core so a slow network never freezes the board.
void telegramTask(void *) {
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();  // really check Telegram's certificate
  HTTPClient http;
  http.setReuse(true);
  http.setTimeout(9000);
  long long next = 0;
  bool skipOld = true;  // do not act on presses made while the board was off
  int fails = 0;
  char *pending = nullptr;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(200));
    xSemaphoreTake(tgLock, portMAX_DELAY);
    String token = tgToken, chat = tgChat;
    xSemaphoreGive(tgLock);
    if (updating || token.isEmpty() || chat.isEmpty() || WiFi.status() != WL_CONNECTED) {
      client.stop();
      skipOld = true;
      continue;
    }
    if (!pending && xQueueReceive(outbox, &pending, 0) != pdTRUE) pending = nullptr;
    if (pending) {
      String body = "chat_id=" + chat + "&text=" + urlEncode(pending) + "&reply_markup=" + urlEncode(KEYBOARD);
      tgCode = telegramPost(client, http, token, "sendMessage", body, nullptr);
      if (tgCode == 200 || ++fails >= 4) {
        free(pending);
        pending = nullptr;
        fails = 0;
      } else {
        client.stop();
        vTaskDelay(pdMS_TO_TICKS(5000));
      }
      continue;
    }
    String reply;
    String body = skipOld ? String("offset=-1&limit=1&timeout=0") : "limit=1&timeout=4&offset=" + String((unsigned long)next);
    tgCode = telegramPost(client, http, token, "getUpdates", body, &reply);
    if (tgCode != 200) {
      client.stop();
      vTaskDelay(pdMS_TO_TICKS(10000));
      continue;
    }
    long long id = 0;
    String from, text;
    bool found = readUpdate(reply, id, from, text);
    if (found) next = id + 1;
    // Only the linked owner may ask anything.
    if (found && !skipOld && from == chat && text.length()) {
      char *copy = strdup(text.c_str());
      if (copy && xQueueSend(inbox, &copy, 0) != pdTRUE) free(copy);
    }
    skipOld = false;
  }
}

void setTelegram(const String &token, const String &chat) {
  xSemaphoreTake(tgLock, portMAX_DELAY);
  tgToken = token;
  tgChat = chat;
  xSemaphoreGive(tgLock);
  if (token.length()) prefs.putString("tgtoken", token);
  else prefs.remove("tgtoken");
  if (chat.length()) prefs.putString("tgchat", chat);
  else prefs.remove("tgchat");
}

String telegramCommand(const String &arg) {
  if (safeMode) return "safe mode: Telegram is off\n";
  if (arg == "") {
    if (tgToken.isEmpty()) return "not set up. Make a bot with @BotFather, then type: telegram <token>\n";
    if (tgChat.isEmpty()) return "token saved. Send your bot a message, then type: telegram link\n";
    return "linked (last answer from Telegram: " + String(tgCode) + ")\n";
  }
  if (arg == "off") {
    setTelegram("", "");
    char *old;
    while (xQueueReceive(outbox, &old, 0) == pdTRUE) free(old);
    return "telegram removed\n";
  }
  if (arg == "test") {
    if (tgChat.isEmpty()) return "not linked yet\n";
    sendPhone("\xE2\x9C\x85 Pocket Guard test message. Try the buttons below.");
    return "on its way, check Telegram in a few seconds\n";
  }
  if (arg == "link") {
    if (tgToken.isEmpty()) return "first type: telegram <token>\n";
    if (tgChat.length()) return "already linked. To start over type: telegram off\n";
    if (WiFi.status() != WL_CONNECTED) return "needs home Wi-Fi\n";
    NetworkClientSecure client;
    client.useBuiltinCACertBundle();
    HTTPClient http;
    http.setTimeout(6000);
    String reply, chat, text;
    long long id = 0;
    int code = telegramPost(client, http, tgToken, "getUpdates", "offset=-1", &reply);
    if (code == 401 || code == 404) return "Telegram says the token is wrong. Copy it again from BotFather\n";
    if (code != 200) return "could not reach Telegram (code " + String(code) + "), try again\n";
    readUpdate(reply, id, chat, text);
    if (chat.isEmpty()) return "no message found. Send your bot 'hi', then try again\n";
    setTelegram(tgToken, chat);
    sendPhone("Pocket Guard linked. Alerts will arrive here.");
    return "linked, check Telegram\n";
  }
  String token = arg;  // forgive "<token>" typed with the brackets
  token.replace("<", "");
  token.replace(">", "");
  token.trim();
  if (token.indexOf(':') < 0 || token.length() < 30 || token.indexOf(' ') >= 0) return "that does not look like a bot token\n";
  setTelegram(token, "");
  return "token saved. Now send your bot 'hi' in Telegram, then type: telegram link\n";
}

// ---------------------------------------------------------------- honeypot
// One event per visitor per minute, so a scanner cannot flood the log.
void honeyVisit(const IPAddress &from, const String &what) {
  if (from == visitIp && millis() - visitAt < 60000) return;
  visitIp = from;
  visitAt = millis();
  today.door++;
  saveToday();
  addEvent(EV_DOOR, nameForIp(from) + " " + what, true);
}

void honeyLogin(const IPAddress &from, const String &where, const String &user, unsigned passLength) {
  completeMission(0);
  if (loginAt && millis() - loginAt < 5000) return;
  loginAt = millis();
  addEvent(EV_LOGIN, nameForIp(from) + " tried to sign in to " + where + " as '" + defang(clean(user)) +
           "' (password of " + String(passLength) + " characters)", true);
}

void setupHoneypot() {
  honeyWeb.on("/", HTTP_GET, []() {
    honeyVisit(honeyWeb.client().remoteIP(), "opened your fake router page");
    honeyWeb.send_P(200, "text/html", HONEY_PAGE);
  });
  honeyWeb.on("/login", HTTP_POST, []() {
    // The password itself is never stored, only its length.
    honeyLogin(honeyWeb.client().remoteIP(), "the fake router", honeyWeb.arg("user"), honeyWeb.arg("pass").length());
    honeyWeb.send(401, "text/plain", "Invalid username or password\n");
  });
  honeyWeb.onNotFound([]() {
    if (honeyWeb.uri() != "/favicon.ico")
      honeyVisit(honeyWeb.client().remoteIP(), "poked around your fake router (" + defang(clean(honeyWeb.uri())) + ")");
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
    completeMission(1);
    honeyVisit(telnet.remoteIP(), "connected to your fake remote login (telnet)");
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
        honeyLogin(telnet.remoteIP(), "fake telnet", telnetUser, telnetLine.length());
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

// ---------------------------------------------------------------- movement
// Called by the radio for each packet. A still room produces a limited set of signal
// shapes. A person moving changes how the waves arrive, so new shapes appear.
void onCsi(void *ctx, wifi_csi_info_t *info) {
  // Only the router's replies to this board. Its broadcasts are sent differently and add noise.
  if (!info || !info->buf || memcmp(info->mac, routerMac, 6) != 0 || memcmp(info->dmac, selfMac, 6) != 0) return;
  // Ping replies are tiny. Larger frames (web pages, Telegram) are sent differently and shift the reading.
  if (info->rx_ctrl.sig_len > 128) return;
  // A steady number of samples a second, so that looking at the dashboard does not change the reading.
  static uint32_t lastSample = 0;
  if (millis() - lastSample < 40) return;
  lastSample = millis();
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
  calibrating = false;
  moving = false;
  sneakState = 0;
  memset(history, 0, sizeof history);
}

void startCalibration() {
  csiMode = 0;
  librarySize = 0;
  csiScore = 0;
  threshold = 0;
  baseThreshold = 0;
  calibrating = true;
  calibrateStart = millis();
  calSum = 0;
  calSumSq = 0;
  calN = 0;
  moving = false;
  sneakState = 0;
  measureStart = 0;
  retryAt = 0;
  memset(history, 0, sizeof history);
}

// 10 s to move away, then learn the still room, then measure it. Both stretch if signal is slow.
void calibrationTick(float s) {
  unsigned long t = millis() - calibrateStart;
  if (t < 10000) return;
  if (!measureStart) {
    csiMode = 1;
    if ((t < 25000 || librarySize < 64) && t < 60000) return;
    csiMode = 2;
    measureStart = millis();
    return;
  }
  unsigned long m = millis() - measureStart;
  if (m < 3000) return;  // let the score settle
  if (packetRate > 0) { calSum += s; calSumSq += s * s; calN++; }
  if ((m < 15000 || calN < 100) && m < 40000) return;
  calibrating = false;
  if (calN < 50 || librarySize < 40) {
    csiMode = 0;
    retryAt = millis() + 30000;
    addEvent(EV_SYSTEM, "Could not learn the room yet (" + String(librarySize) + " samples, " + String(calN) +
             " checks). Trying again shortly.", false);
    return;
  }
  float mean = calSum / calN;
  float sd = sqrtf(fmaxf(0.0f, calSumSq / calN - mean * mean));
  baseThreshold = mean + fmaxf(4 * sd, 0.6f * mean);
  threshold = baseThreshold * sens;
  addEvent(EV_SYSTEM, "Room learned. Watching for movement.", true);
}

String levelWord(float ratio) {
  return ratio < 1.6f ? "Faint" : ratio < 2.6f ? "Clear" : "Strong";
}

void movementTick(float ratio) {
  if (ratio > peakRatio) peakRatio = ratio;
  bool ended = millis() - lastMovement > 5000;  // 5 s of quiet ends it, so one walk is one alert
  String text = levelWord(peakRatio) + " movement, " + lasted((lastMovement - moveStart) / 1000);
  if (!reported && (ended || millis() - moveStart > 12000)) {
    reported = true;
    reportedOngoing = !ended;
    bool tell = (!awayOnly || !anyoneHome()) && (!lastMotionAlert || millis() - lastMotionAlert > 60000);
    if (tell) lastMotionAlert = millis();
    moveEvent = addEvent(EV_MOTION, ended ? text : levelWord(peakRatio) + " movement, still going", tell);
  }
  if (!ended) return;
  if (reportedOngoing && events[moveEvent].kind == EV_MOTION) events[moveEvent].text = text;
  lastMoveText = text + " at " + timeText(time(nullptr), "%I:%M %p");
  moving = false;
}

void sneakTick(float s) {
  if (sneakState == 1) {
    if (millis() - sneakAt >= 8000) { sneakState = 2; sneakAt = millis(); overCount = 0; }
    return;
  }
  overCount = s > threshold ? overCount + 1 : 0;
  if (overCount >= 5) sneakCaught = true;
  if (millis() - sneakAt < 20000) return;
  sneakState = 3;
  overCount = 0;
  quietUntil = millis() + 8000;
  addEvent(EV_SYSTEM, sneakCaught ? "Sneak test: the sensor noticed you" : "Sneak test: you got past the sensor", false);
  if (!sneakCaught) completeMission(3);
}

void motionTick() {
  if (motionRunning && WiFi.status() != WL_CONNECTED) stopMotion();
  if (motionWanted && !motionRunning && !updating && WiFi.status() == WL_CONNECTED) {
    if (startMotion()) startCalibration();  // the library lives in RAM, so learn again
  }
  if (!motionRunning || millis() - motionTickAt < 100) return;
  motionTickAt = millis();
  float s = csiScore;
  float ratio = (!calibrating && threshold > 0) ? s / threshold : 0;
  if (ratio > secondMax) secondMax = ratio;
  if (millis() - secondAt >= 1000) {
    secondAt = millis();
    packetRate = csiPackets - packetsBefore;
    packetsBefore = csiPackets;
    history[historyNext] = (uint16_t)fminf(secondMax * 100, 400);
    historyNext = (historyNext + 1) % HIST;
    secondMax = 0;
  }
  if (calibrating) { calibrationTick(s); return; }
  if (threshold <= 0 && retryAt && (long)(millis() - retryAt) >= 0) { startCalibration(); return; }
  if (threshold <= 0 || packetRate == 0) return;
  if (sneakState == 1 || sneakState == 2) { sneakTick(s); return; }
  if ((long)(millis() - quietUntil) < 0) { overCount = 0; return; }
  overCount = s > threshold ? overCount + 1 : 0;
  if (overCount >= 5) {  // above the line for half a second
    lastMovement = millis();
    if (!moving) {
      moving = true;
      moveStart = millis();
      peakRatio = ratio;
      reported = false;
      reportedOngoing = false;
      today.movements++;
      saveToday();
      digitalWrite(LED_PIN, HIGH);
      ledOffAt = millis() + 3000;
    }
  }
  if (moving) movementTick(ratio);
}

String sensitivityText() {
  return "Sensitivity is now " + String((int)lroundf(100 / sens)) + "% (100% is normal)\n";
}

String motionCommand(const String &arg) {
  if (safeMode) return "safe mode: movement sensing is off\n";
  if (arg == "on" || arg == "calibrate") {
    if (WiFi.status() != WL_CONNECTED) return "needs home Wi-Fi\n";
    motionWanted = true;
    prefs.putBool("motion", true);
    if (!motionRunning && !startMotion()) return "could not start movement sensing\n";
    startCalibration();
    return "Learning the room: move away and keep it still for 40 seconds\n";
  }
  if (arg == "off") {
    motionWanted = false;
    prefs.putBool("motion", false);
    stopMotion();
    return "Movement sensor off\n";
  }
  if (arg == "less" || arg == "more") {
    sens = constrain(sens * (arg == "less" ? 1.25f : 0.8f), 0.4f, 3.0f);
    prefs.putFloat("sens", sens);
    if (baseThreshold > 0) threshold = baseThreshold * sens;
    return sensitivityText();
  }
  if (!motionRunning) return "movement sensor is off. Type: motion on\n";
  if (arg.startsWith("limit ")) {
    float value = arg.substring(6).toFloat();
    if (value <= 0 || value > 2) return "use: motion limit 0.15 (higher is less sensitive)\n";
    threshold = value;
    baseThreshold = value / sens;
    return "alert line set to " + String(threshold, 3) + "\n";
  }
  return String(calibrating ? "learning the room" : (moving ? "movement now" : "quiet")) +
         "\nsignal samples per second: " + String(packetRate) + "\nroom samples learned: " + String((int)librarySize) +
         "\nscore: " + String((float)csiScore, 3) +
         "  alert above: " + String(threshold, 3) + "\n" + sensitivityText();
}

String sneakCommand() {
  if (!motionRunning || calibrating || threshold <= 0) return "Turn the sensor on and wait until it has learned the room\n";
  sneakState = 1;
  sneakAt = millis();
  sneakCaught = false;
  moving = false;
  overCount = 0;
  return "Get in position. The watch starts in 8 seconds.\n";
}

// ---------------------------------------------------------------- data for the dashboard
String stateJson() {
  const char *motion = !motionWanted ? "off" : !motionRunning ? "starting" : calibrating ? "learning"
                       : threshold <= 0 ? "failed" : moving ? "moving" : "quiet";
  unsigned long spent = (millis() - calibrateStart) / 1000;
  String s;
  s.reserve(1400);
  s = "{\"motion\":\"" + String(motion) + "\",\"left\":" + String(calibrating && spent < 40 ? 40 - spent : 0) + ",\"hist\":[";
  for (int i = 0; i < HIST; i++) {
    if (i) s += ',';
    s += String(history[(historyNext + i) % HIST]);
  }
  s += "],\"last\":" + quoted(lastMoveText) + ",\"people\":[";
  bool first = true;
  for (int k = 0; k < knownCount; k++) {
    if (!known[k].person) continue;
    s += String(first ? "" : ",") + "{\"n\":" + quoted(personName(k)) + ",\"s\":" + String(presence[k]) + "}";
    first = false;
  }
  unsigned long sneakSpent = (millis() - sneakAt) / 1000;
  unsigned long sneakLeft = sneakState == 1 ? (sneakSpent < 8 ? 8 - sneakSpent : 0)
                            : sneakState == 2 ? (sneakSpent < 20 ? 20 - sneakSpent : 0) : 0;
  s += "],\"today\":[" + String(today.movements) + "," + String(today.devices) + "," + String(today.door) + "]";
  s += ",\"away\":" + String(awayOnly ? "true" : "false") + ",\"safe\":" + String(safeMode ? "true" : "false");
  s += ",\"ip\":" + quoted(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String(""));
  s += ",\"missions\":" + String(missions) + ",\"sneak\":{\"s\":" + String(sneakState) + ",\"left\":" + String(sneakLeft) +
       ",\"caught\":" + String(sneakCaught ? "true" : "false") + "}}";
  return s;
}

String dataJson() {
  String s;
  s.reserve(8000);
  s = "{\"devices\":[";
  bool first = true;
  for (int i = 0; i < MAX_DEVICES; i++) {
    if (!devices[i].used) continue;
    Device &d = devices[i];
    int k = findKnown(d.mac);
    s += String(first ? "" : ",") + "{\"i\":" + String(i + 1) + ",\"name\":" + quoted(nameOf(d.mac, d.ip));
    s += ",\"named\":" + String(k >= 0 && known[k].name[0] ? "true" : "false");
    s += ",\"person\":" + String(k >= 0 && known[k].person ? "true" : "false");
    s += ",\"trusted\":" + String(trustedIndex(d.mac) >= 0 ? "true" : "false");
    s += ",\"shared\":" + String(sharesMac(i) ? "true" : "false");
    s += ",\"ip\":" + quoted(IPAddress(d.ip).toString()) + ",\"mac\":" + quoted(macText(d.mac));
    s += ",\"ago\":" + String((millis() - d.lastSeen) / 1000) + "}";
    first = false;
  }
  s += "],\"events\":[";
  for (int j = 0; j < eventTotal; j++) {  // newest first
    Event &e = events[(eventNext - 1 - j + 2 * MAX_EVENTS) % MAX_EVENTS];
    s += String(j ? "," : "") + "{\"k\":" + String(e.kind) + ",\"at\":" + quoted(timeText(eventTime(e), "%I:%M %p"));
    s += ",\"day\":" + quoted(timeText(eventTime(e), "%d %b")) + ",\"x\":" + quoted(e.text) + "}";
  }
  s += "]}";
  return s;
}

// ---------------------------------------------------------------- commands
String makePassword() {
  const char *letters = "abcdefghjkmnpqrstuvwxyz23456789";  // no look-alikes
  String p = "guard-";
  // Long, because someone who records a hotspot connection can try guesses offline.
  for (int i = 0; i < 12; i++) p += letters[esp_random() % strlen(letters)];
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

const char *HELP =
  "info | scan | who | today\n"
  "devices                what is on your Wi-Fi\n"
  "name <n> <text>        name a device\n"
  "person <n> on|off      family phone, for \"who's home\"\n"
  "trust <n> | trust all  add to your list\n"
  "forget <n> | learn     alert again | trust for 5 min\n"
  "motion on|off|less|more\n"
  "away on|off            movement messages only when nobody is home\n"
  "sneak                  try to get past the sensor\n"
  "today reset | missions reset\n"
  "log | log clear\n"
  "telegram               phone alert setup\n"
  "led on | led off\n";

String info() {
  String s = String("Pocket Guard ") + VERSION + "\n";
  s += String("chip      : ") + ESP.getChipModel() + ", " + String(ESP.getChipCores()) + " cores, " + String(ESP.getCpuFreqMHz()) + " MHz\n";
  s += "free RAM  : " + String(ESP.getFreeHeap() / 1024) + " KB (lowest " + String(ESP.getMinFreeHeap() / 1024) + ")\n";
  s += "chip temp : " + String(temperatureRead(), 1) + " C (rough)\n";
  s += "uptime    : " + String(millis() / 1000) + " s\n";
  s += "last start: " + String(startReason) + "\n";
  if (tgTask) s += "tg spare  : " + String(uxTaskGetStackHighWaterMark(tgTask)) + " bytes of stack\n";
  s += "hotspot   : " + WiFi.softAPIP().toString() + " (" + String(WiFi.softAPgetStationNum()) + " connected)\n";
  s += "home wifi : " + (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("not connected")) + "\n";
  s += "devices   : " + String(devicesSeen()) + " seen, " + String(trustedCount) + " on your list\n";
  s += "telegram  : " + String(tgChat.isEmpty() ? "not linked" : "linked, last answer " + String(tgCode)) + "\n";
  s += "summary   : " + String(today.day && summaryDay == today.day ? "sent today" : "due at 9 pm") + "\n";
  s += "motion    : " + String(motionRunning ? (calibrating ? "learning" : "watching") : "off") + "\n";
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
  String low = arg;  // names and bot tokens keep their capitals; keywords do not need them
  low.toLowerCase();
  int gap = arg.indexOf(' ');
  String first = gap < 0 ? arg : arg.substring(0, gap);
  String rest = gap < 0 ? String("") : arg.substring(gap + 1);
  rest.trim();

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
  if (cmd == "name") return nameCommand(first, rest);
  if (cmd == "person") { rest.toLowerCase(); return personCommand(first, rest); }
  if (cmd == "who") return whoText();
  if (cmd == "today") {
    if (low == "reset") { today.movements = today.devices = today.door = 0; saveToday(); return "today's counts start again\n"; }
    return todayText();
  }
  if (cmd == "missions" && low == "reset") {
    missions = 0;
    prefs.putUChar("missions", 0);
    sneakState = 0;
    return "missions cleared, play them again\n";
  }
  if (cmd == "away") {
    if (low == "on" || low == "off") setAway(low == "on");
    return awayText();
  }
  if (cmd == "sneak") return sneakCommand();
  if (cmd == "trust") return trustCommand(low);
  if (cmd == "forget") return forgetCommand(low);
  if (cmd == "learn") {
    learnUntil = millis() + LEARN_MS;
    return "learning for 5 minutes: devices seen are trusted\n";
  }
  if (cmd == "log") {
    if (low == "clear") { eventTotal = 0; eventNext = 0; return "log cleared\n"; }
    return showLog();
  }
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
    if (loggedIn()) server.send_P(200, "text/html; charset=utf-8", DASH_PAGE);
  });
  server.on("/terminal", HTTP_GET, []() {
    if (loggedIn()) server.send_P(200, "text/html; charset=utf-8", TERM_PAGE);
  });
  server.on("/state", HTTP_GET, []() {
    if (loggedIn()) server.send(200, "application/json", stateJson());
  });
  server.on("/data", HTTP_GET, []() {
    if (loggedIn()) server.send(200, "application/json", dataJson());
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
      updating = false;
    },
    []() {
      if (server.header("X-Key") != password) return;
      HTTPUpload &up = server.upload();
      if (up.status == UPLOAD_FILE_START) { otaOk = false; updating = true; stopMotion(); Update.begin(UPDATE_SIZE_UNKNOWN); }
      else if (up.status == UPLOAD_FILE_WRITE) Update.write(up.buf, up.currentSize);
      else if (up.status == UPLOAD_FILE_END) otaOk = Update.end(true);
      else if (up.status == UPLOAD_FILE_ABORTED) { Update.abort(); updating = false; }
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
    connectedAt = millis();
    memset(presence, 0, sizeof presence);  // after a gap we do not know who is home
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
const char *reasonWords(esp_reset_reason_t why) {
  switch (why) {
    case ESP_RST_POWERON: return "the power was switched off and on (or EN was pressed)";
    case ESP_RST_SW: return "restart after an update";
    case ESP_RST_BROWNOUT: return "the power supply dipped";
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "it crashed";
    default: return "other";
  }
}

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

  tgLock = xSemaphoreCreateMutex();
  outbox = xQueueCreate(8, sizeof(char *));
  inbox = xQueueCreate(4, sizeof(char *));
  tgToken = prefs.getString("tgtoken", "");
  tgChat = prefs.getString("tgchat", "");
  motionWanted = prefs.getBool("motion", false);
  loadSaved();

  MDNS.begin(HOSTNAME);
  MDNS.addService("http", "tcp", 80);
  setupRoutes();
  server.begin();
  if (!safeMode) {
    setupHoneypot();
    xTaskCreatePinnedToCore(telegramTask, "telegram", 12288, nullptr, 1, &tgTask, 0);
  }
  // Tell the owner about restarts they did not ask for: someone may have unplugged the guard.
  startReason = reasonWords(why);
  addEvent(EV_SYSTEM, String("Pocket Guard started: ") + startReason, why != ESP_RST_SW);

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
    presenceTick();
    motionTick();
    inboxTick();
    dayTick();
  }
  if (ledOffAt && (long)(millis() - ledOffAt) >= 0) { digitalWrite(LED_PIN, LOW); ledOffAt = 0; }
  if (millis() > 60000) crashCount = 0;
  delay(2);
}
