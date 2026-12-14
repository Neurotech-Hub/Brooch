/*
  PulsePetal — flower brooch on a Seeed XIAO nRF52840 Sense.

  Live heart rate comes from a strap advertising 0x180D (Amazfit Helio).
  The disk pulses at 60000/bpm. The strap sends one BPM sample a second
  and no beat-to-beat intervals, so the beat is generated here.

  LEDs turn fully on and off. Each beat visits every LED once, then lets
  it go dark, so the motion stays visible and no part of the disk sits
  out. The heart-rate band sets the main hue. About one LED in ten uses
  a nearby accent, on every motion. Default bands are low below 55, calm 55-94, raised
  95-129, hard 130-159, very high 160 and up. Serial can change them;
  the new edges are stored in on-chip flash.

  No strap, or no fresh sample for 5 seconds: the disk stays off and the
  red user LED blinks. Demo holds a chosen rate, or sweeps scenes, without
  dropping the radio link.

  Wiring: D10 data, 5V, GND. 64x SK6805 as WS2812B GRB.
  Serial 115200.
*/

#include <bluefruit.h>
#include <FastLED.h>
#include <InternalFileSystem.h>

using namespace Adafruit_LittleFS_Namespace;

#define DATA_PIN            10
#define LED_TYPE            WS2812B
#define COLOR_ORDER         GRB
#define NUM_LEDS            64
#define BRIGHTNESS          40
#define MILLI_AMPS          500
#define FRAME_MS            33
#define SCENE_MS            8000
#define STALE_MS            5000
#define MOTION_FILE         "/motion.bin"
#define MOTION_MAGIC        0xA5
#define BAND_FILE           "/bands.bin"
#define BAND_MAGIC          0xB7
#define BAND_COUNT          5
#define DEFAULT_DEMO_BPM    72

#include "Map.h"

enum MotionId : uint8_t {
  MOTION_BREATH = 1,
  MOTION_BLOOM  = 2,
  MOTION_HALO   = 3,
  MOTION_DOUBLE = 4
};

struct Scene {
  uint16_t bpm;
  const char* name;
};

static const Scene kScenes[] = {
  { 72,  "calm" },
  { 108, "raised" },
  { 150, "hard" },
  { 172, "very high" },
  { 44,  "low" },
  { 0,   "waiting" }
};
static const uint8_t kSceneCount = sizeof(kScenes) / sizeof(kScenes[0]);

struct BandLimit {
  uint8_t lo;
  uint8_t hi;
};

const char* bandName(uint8_t index) {
  switch (index) {
    case 0: return "low";
    case 1: return "calm";
    case 2: return "raised";
    case 3: return "hard";
    default: return "very high";
  }
}

BandLimit bands[BAND_COUNT];
bool bandsRestored = false;

void defaultBands() {
  bands[0] = { 30, 54 };
  bands[1] = { 55, 94 };
  bands[2] = { 95, 129 };
  bands[3] = { 130, 159 };
  bands[4] = { 160, 220 };
}

bool bandsOk(const BandLimit next[BAND_COUNT]) {
  for (uint8_t i = 0; i < BAND_COUNT; i++) {
    if (next[i].lo < 30 || next[i].hi > 220 || next[i].lo > next[i].hi) return false;
    if (i > 0 && next[i].lo != (uint8_t)(next[i - 1].hi + 1)) return false;
  }
  return true;
}

uint16_t sceneRate(uint8_t index) {
  static const int8_t which[6] = { 1, 2, 3, 4, 0, -1 };
  if (index >= kSceneCount || which[index] < 0) return 0;
  uint8_t band = (uint8_t)which[index];
  return (uint16_t)(((uint16_t)bands[band].lo + bands[band].hi) / 2);
}

CRGB leds[NUM_LEDS];

BLEClientService        hrms(UUID16_SVC_HEART_RATE);
BLEClientCharacteristic hrmc(UUID16_CHR_HEART_RATE_MEASUREMENT);

uint8_t motion = MOTION_BREATH;
bool motionRestored = false;
bool fsReady = false;

bool demoMode = false;
bool sweeping = false;
bool sweepPaused = false;
uint8_t sceneIndex = 0;
uint16_t demoBpm = DEFAULT_DEMO_BPM;
uint32_t sceneDeadline = 0;
uint32_t beatAt = 0;
bool diskDark = true;

volatile uint16_t liveBpm = 0;
volatile uint32_t liveMs = 0;
volatile bool haveLive = false;
volatile bool bpmChanged = false;

bool connecting = false;
bool linkUp = false;
uint32_t scanHitMs = 0;
char peerName[32];

ble_gap_addr_t skipAddr;
bool haveSkip = false;
uint32_t skipUntil = 0;

char lineBuf[32];
uint8_t lineLen = 0;
bool serialAnnounced = false;

const char* motionName(uint8_t id) {
  switch (id) {
    case MOTION_BREATH: return "breath";
    case MOTION_BLOOM:  return "bloom";
    case MOTION_HALO:   return "halo";
    case MOTION_DOUBLE: return "double";
    default:            return "?";
  }
}

bool loadMotion() {
  if (!InternalFS.begin()) return false;
  fsReady = true;
  File file(InternalFS);
  if (!file.open(MOTION_FILE, FILE_O_READ)) return false;
  uint8_t buf[2] = { 0, 0 };
  int n = file.read(buf, 2);
  file.close();
  if (n == 2 && buf[0] == MOTION_MAGIC && buf[1] >= MOTION_BREATH && buf[1] <= MOTION_DOUBLE) {
    motion = buf[1];
    motionRestored = true;
    return true;
  }
  return false;
}

bool saveMotion() {
  if (!fsReady) return false;
  File file(InternalFS);
  if (!file.open(MOTION_FILE, FILE_O_WRITE)) return false;
  file.truncate(0);
  file.seek(0);
  uint8_t buf[2] = { MOTION_MAGIC, motion };
  size_t wrote = file.write(buf, 2);
  file.close();
  return wrote == 2;
}

bool ensureFs() {
  if (fsReady) return true;
  if (!InternalFS.begin()) return false;
  fsReady = true;
  return true;
}

bool loadBands() {
  if (!ensureFs()) return false;
  File file(InternalFS);
  if (!file.open(BAND_FILE, FILE_O_READ)) return false;
  uint8_t buf[1 + BAND_COUNT * 2];
  int n = file.read(buf, sizeof(buf));
  file.close();
  if (n != (int)sizeof(buf) || buf[0] != BAND_MAGIC) return false;
  BandLimit next[BAND_COUNT];
  for (uint8_t i = 0; i < BAND_COUNT; i++) {
    next[i].lo = buf[1 + i * 2];
    next[i].hi = buf[2 + i * 2];
  }
  if (!bandsOk(next)) return false;
  memcpy(bands, next, sizeof(bands));
  bandsRestored = true;
  return true;
}

bool saveBands() {
  if (!ensureFs()) return false;
  File file(InternalFS);
  if (!file.open(BAND_FILE, FILE_O_WRITE)) return false;
  file.truncate(0);
  file.seek(0);
  uint8_t buf[1 + BAND_COUNT * 2];
  buf[0] = BAND_MAGIC;
  for (uint8_t i = 0; i < BAND_COUNT; i++) {
    buf[1 + i * 2] = bands[i].lo;
    buf[2 + i * 2] = bands[i].hi;
  }
  size_t wrote = file.write(buf, sizeof(buf));
  file.close();
  return wrote == sizeof(buf);
}

void printBands() {
  for (uint8_t i = 0; i < BAND_COUNT; i++) {
    Serial.print(bandName(i));
    Serial.print(F(" "));
    Serial.print(bands[i].lo);
    Serial.print(F("-"));
    Serial.println(bands[i].hi);
  }
}

void lowerInPlace(char* s) {
  for (; *s; s++) {
    if (*s >= 'A' && *s <= 'Z') *s = (char)(*s - 'A' + 'a');
  }
}

bool sameText(const char* a, const char* b) {
  return strcmp(a, b) == 0;
}

bool sameAddr(const ble_gap_addr_t& a, const ble_gap_addr_t& b) {
  return a.addr_type == b.addr_type && memcmp(a.addr, b.addr, 6) == 0;
}

bool nameMatches(const char* name) {
  char lower[32];
  strncpy(lower, name, sizeof(lower) - 1);
  lower[sizeof(lower) - 1] = '\0';
  lowerInPlace(lower);
  return strstr(lower, "helio") != NULL || strstr(lower, "amazfit") != NULL;
}

uint8_t readAdvName(const ble_gap_evt_adv_report_t* report, char* out, uint8_t outLen) {
  if (outLen == 0) return 0;
  uint8_t raw[31];
  uint8_t n = Bluefruit.Scanner.parseReportByType(report, BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME, raw, sizeof(raw));
  if (n == 0) {
    n = Bluefruit.Scanner.parseReportByType(report, BLE_GAP_AD_TYPE_SHORT_LOCAL_NAME, raw, sizeof(raw));
  }
  if (n >= outLen) n = outLen - 1;
  memcpy(out, raw, n);
  out[n] = '\0';
  return n;
}

bool skipped(const ble_gap_evt_adv_report_t* report) {
  return haveSkip && (int32_t)(millis() - skipUntil) < 0 && sameAddr(skipAddr, report->peer_addr);
}

void rememberSkip(uint16_t conn_handle) {
  skipAddr = Bluefruit.Connection(conn_handle)->getPeerAddr();
  haveSkip = true;
  skipUntil = millis() + 20000;
}

bool freshLive() {
  if (!haveLive || !linkUp) return false;
  if ((int32_t)(millis() - liveMs) >= STALE_MS) return false;
  return liveBpm >= 30 && liveBpm <= 220;
}

bool flowerRate(uint16_t& rate) {
  if (demoMode) {
    if (sweeping) {
      uint16_t sceneBpm = sceneRate(sceneIndex);
      if (sceneBpm == 0) return false;
      rate = sceneBpm;
      return true;
    }
    rate = demoBpm;
    return true;
  }
  if (!freshLive()) return false;
  rate = liveBpm;
  return true;
}

void printStatus() {
  uint16_t rate = 0;
  bool flower = flowerRate(rate);
  if (demoMode) Serial.print(F("mode=demo"));
  else if (flower) Serial.print(F("mode=live"));
  else Serial.print(F("mode=wait"));

  Serial.print(F(" motion="));
  Serial.print(motion);
  Serial.print(F(" "));
  Serial.print(motionName(motion));

  if (flower) {
    Serial.print(F(" bpm="));
    Serial.print(rate);
  }
  if (demoMode && sweeping) {
    Serial.print(F(" scene="));
    Serial.print(kScenes[sceneIndex].name);
    Serial.print(F(" sweep="));
    Serial.print(sweepPaused ? F("paused") : F("on"));
  }
  Serial.print(F(" strap="));
  Serial.println(linkUp ? F("linked") : F("searching"));
}

void printHelp() {
  Serial.println(F("Commands:"));
  Serial.println(F("  1 breath   2 bloom   3 halo   4 double"));
  Serial.println(F("  demo       hold the last live bpm"));
  Serial.println(F("  bpm N      set demo bpm (30-220), stops sweep"));
  Serial.println(F("  + / -      nudge demo bpm by 5, stops sweep"));
  Serial.println(F("  demo sweep scene list, 8 s each"));
  Serial.println(F("  a / n      pause sweep / next scene"));
  Serial.println(F("  demo off   back to the strap"));
  Serial.println(F("  bands      show bpm ranges"));
  Serial.println(F("  low 30 54  set a range (calm, raised, hard, very high)"));
  Serial.println(F("  r          reboot"));
  Serial.println(F("  ?          help"));
  printBands();
  printStatus();
}

bool readTwoBpm(const char* s, int& lo, int& hi) {
  while (*s == ' ') s++;
  if (*s < '0' || *s > '9') return false;
  lo = atoi(s);
  while (*s >= '0' && *s <= '9') s++;
  while (*s == ' ') s++;
  if (*s < '0' || *s > '9') return false;
  hi = atoi(s);
  while (*s >= '0' && *s <= '9') s++;
  while (*s == ' ') s++;
  return *s == '\0';
}

int bandIndexFrom(const char* line, const char*& rest) {
  if (strncmp(line, "very high", 9) == 0) { rest = line + 9; return 4; }
  if (strncmp(line, "veryhigh", 8) == 0) { rest = line + 8; return 4; }
  if (strncmp(line, "very", 4) == 0) { rest = line + 4; return 4; }
  if (strncmp(line, "high", 4) == 0) { rest = line + 4; return 4; }
  if (strncmp(line, "raised", 6) == 0) { rest = line + 6; return 2; }
  if (strncmp(line, "calm", 4) == 0) { rest = line + 4; return 1; }
  if (strncmp(line, "hard", 4) == 0) { rest = line + 4; return 3; }
  if (strncmp(line, "low", 3) == 0) { rest = line + 3; return 0; }
  rest = NULL;
  return -1;
}

void setBandRange(uint8_t index, int lo, int hi) {
  if (lo < 30 || hi > 220 || lo > hi) {
    Serial.println(F("use two bpm values, low then high, from 30 to 220"));
    return;
  }
  BandLimit next[BAND_COUNT];
  memcpy(next, bands, sizeof(next));
  next[index].lo = (uint8_t)lo;
  next[index].hi = (uint8_t)hi;
  if (index > 0) next[index - 1].hi = (uint8_t)(lo - 1);
  if (index < BAND_COUNT - 1) next[index + 1].lo = (uint8_t)(hi + 1);
  if (!bandsOk(next)) {
    Serial.println(F("ranges must stay in order with no gaps"));
    printBands();
    return;
  }
  memcpy(bands, next, sizeof(bands));
  bandsRestored = true;
  Serial.println(saveBands() ? F("saved") : F("save failed"));
  printBands();
}

void setMotion(uint8_t id) {
  if (id < MOTION_BREATH || id > MOTION_DOUBLE) return;
  if (id == motion) {
    Serial.print(F("already "));
    Serial.println(motionName(motion));
    return;
  }
  motion = id;
  if (saveMotion()) {
    motionRestored = true;
    Serial.println(F("saved"));
  } else {
    Serial.println(F("save failed"));
  }
  printStatus();
}

uint8_t motionFromName(const char* name) {
  if (sameText(name, "breath")) return MOTION_BREATH;
  if (sameText(name, "bloom")) return MOTION_BLOOM;
  if (sameText(name, "halo")) return MOTION_HALO;
  if (sameText(name, "double")) return MOTION_DOUBLE;
  return 0;
}

void enterDemo() {
  demoMode = true;
  sweeping = false;
  sweepPaused = false;
  demoBpm = haveLive ? liveBpm : DEFAULT_DEMO_BPM;
  if (demoBpm < 30 || demoBpm > 220) demoBpm = DEFAULT_DEMO_BPM;
  printStatus();
}

void leaveDemo() {
  if (!demoMode) {
    Serial.println(F("already live"));
    return;
  }
  demoMode = false;
  sweeping = false;
  sweepPaused = false;
  printStatus();
}

void startSweep() {
  if (!demoMode) {
    Serial.println(F("demo only"));
    return;
  }
  sweeping = true;
  sweepPaused = false;
  sceneIndex = 0;
  sceneDeadline = millis() + SCENE_MS;
  printStatus();
}

void setDemoBpm(uint16_t bpm) {
  if (!demoMode) {
    Serial.println(F("demo only"));
    return;
  }
  if (bpm < 30 || bpm > 220) {
    Serial.println(F("bpm 30-220"));
    return;
  }
  sweeping = false;
  sweepPaused = false;
  demoBpm = bpm;
  printStatus();
}

void nudgeDemo(int delta) {
  if (!demoMode) {
    Serial.println(F("demo only"));
    return;
  }
  int base = sweeping ? (int)sceneRate(sceneIndex) : (int)demoBpm;
  int next = base + delta;
  if (next < 30) next = 30;
  if (next > 220) next = 220;
  sweeping = false;
  sweepPaused = false;
  demoBpm = (uint16_t)next;
  printStatus();
}

void nextScene() {
  if (!demoMode || !sweeping) {
    Serial.println(demoMode ? F("not sweeping") : F("demo only"));
    return;
  }
  sceneIndex = (sceneIndex + 1) % kSceneCount;
  sceneDeadline = millis() + SCENE_MS;
  printStatus();
}

void toggleSweep() {
  if (!demoMode || !sweeping) {
    Serial.println(demoMode ? F("not sweeping") : F("demo only"));
    return;
  }
  sweepPaused = !sweepPaused;
  if (!sweepPaused) sceneDeadline = millis() + SCENE_MS;
  printStatus();
}

void handleLine(char* line) {
  lowerInPlace(line);
  if (line[0] == '\0') return;

  if (line[1] == '\0' && line[0] >= '1' && line[0] <= '4') {
    setMotion((uint8_t)(line[0] - '0'));
    return;
  }
  uint8_t named = motionFromName(line);
  if (named) {
    setMotion(named);
    return;
  }
  if (sameText(line, "demo")) {
    enterDemo();
    return;
  }
  if (sameText(line, "demo off")) {
    leaveDemo();
    return;
  }
  if (sameText(line, "demo sweep")) {
    startSweep();
    return;
  }
  if (strncmp(line, "bpm", 3) == 0) {
    const char* num = line + 3;
    while (*num == ' ') num++;
    if (*num == '\0') {
      Serial.println(F("bpm 30-220"));
      return;
    }
    setDemoBpm((uint16_t)atoi(num));
    return;
  }
  if (sameText(line, "+")) {
    nudgeDemo(5);
    return;
  }
  if (sameText(line, "-")) {
    nudgeDemo(-5);
    return;
  }
  if (sameText(line, "a")) {
    toggleSweep();
    return;
  }
  if (sameText(line, "n")) {
    nextScene();
    return;
  }
  if (sameText(line, "r")) {
    Serial.println(F("rebooting"));
    Serial.flush();
    delay(40);
    NVIC_SystemReset();
    return;
  }
  if (sameText(line, "?")) {
    printHelp();
    return;
  }
  if (sameText(line, "bands")) {
    printBands();
    return;
  }
  const char* rest = NULL;
  int band = bandIndexFrom(line, rest);
  if (band >= 0) {
    while (rest && *rest == ' ') rest++;
    if (!rest || *rest == '\0') {
      printBands();
      return;
    }
    int lo = 0;
    int hi = 0;
    if (!readTwoBpm(rest, lo, hi)) {
      Serial.println(F("example: calm 55 94"));
      return;
    }
    setBandRange((uint8_t)band, lo, hi);
    return;
  }
  Serial.println(F("? for help"));
}

void handleSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      lineBuf[lineLen] = '\0';
      handleLine(lineBuf);
      lineLen = 0;
    } else if (lineLen + 1 < sizeof(lineBuf)) {
      lineBuf[lineLen++] = c;
    }
  }
}

void hrm_notify_cb(BLEClientCharacteristic* chr, uint8_t* data, uint16_t len) {
  (void)chr;
  if (len < 2) return;
  uint8_t flags = data[0];
  uint16_t bpm;
  if (flags & 0x01) {
    if (len < 3) return;
    bpm = data[1] | ((uint16_t)data[2] << 8);
  } else {
    bpm = data[1];
  }
  if (bpm < 30 || bpm > 220) return;
  if (!haveLive || bpm != liveBpm) bpmChanged = true;
  liveBpm = bpm;
  liveMs = millis();
  haveLive = true;
}

void scan_callback(ble_gap_evt_adv_report_t* report) {
  if (linkUp || connecting || Bluefruit.Central.connected() || skipped(report)) {
    Bluefruit.Scanner.resume();
    return;
  }

  char name[32];
  readAdvName(report, name, sizeof(name));
  bool hrs = Bluefruit.Scanner.checkReportForService(report, hrms);
  if (!hrs && !nameMatches(name)) {
    Bluefruit.Scanner.resume();
    return;
  }

  scanHitMs = millis();
  strncpy(peerName, name, sizeof(peerName) - 1);
  peerName[sizeof(peerName) - 1] = '\0';

  if (!Bluefruit.Central.connect(report)) {
    Serial.println(F("connect() failed"));
    Bluefruit.Scanner.resume();
    return;
  }
  connecting = true;
}

void connect_callback(uint16_t conn_handle) {
  connecting = false;
  linkUp = true;

  BLEConnection* conn = Bluefruit.Connection(conn_handle);
  char peer[32];
  memset(peer, 0, sizeof(peer));
  conn->getPeerName(peer, sizeof(peer) - 1);
  if (!peer[0] && peerName[0]) strncpy(peer, peerName, sizeof(peer) - 1);

  if (!hrms.discover(conn_handle) || !hrmc.discover() || !hrmc.enableNotify()) {
    Serial.println(F("Heart Rate Measurement missing"));
    rememberSkip(conn_handle);
    Bluefruit.disconnect(conn_handle);
    return;
  }

  Serial.print(F("linked "));
  Serial.println(peer[0] ? peer : "strap");
  if (peer[0]) {
    strncpy(peerName, peer, sizeof(peerName) - 1);
    peerName[sizeof(peerName) - 1] = '\0';
  }
}

void disconnect_callback(uint16_t conn_handle, uint8_t reason) {
  (void)conn_handle;
  linkUp = false;
  connecting = false;
  haveLive = false;
  Serial.print(F("disconnected reason=0x"));
  Serial.println(reason, HEX);
}

uint8_t bump(uint32_t age, uint32_t start, uint32_t width) {
  if (width < 2 || age < start || age >= start + width) return 0;
  uint32_t x = age - start;
  uint32_t half = width / 2;
  if (x < half) return (uint8_t)(x * 255UL / half);
  uint32_t tail = width - half;
  return (uint8_t)((width - x) * 255UL / tail);
}

// One smooth swell per beat. phase 0 and 255 meet, so the loop does not pop.
uint8_t breathLevel(uint8_t phase) {
  uint8_t wave = sin8(phase);
  return 48 + (uint8_t)((uint16_t)wave * 170UL / 255);
}

uint8_t motionEnv(uint32_t age, uint32_t period) {
  if (motion == MOTION_DOUBLE) {
    uint32_t w1 = period / 7;
    uint32_t w2 = period / 8;
    if (w1 < 40) w1 = 40;
    if (w2 < 30) w2 = 30;
    uint8_t e1 = bump(age, 0, w1);
    uint8_t e2 = (uint8_t)((uint16_t)bump(age, period * 3 / 10, w2) * 3 / 5);
    return e1 > e2 ? e1 : e2;
  }
  return 0;
}

void bandColor(uint16_t rate, uint8_t& hue, uint8_t& sat, uint8_t& accent) {
  if (rate <= bands[0].hi) {
    hue = 160; sat = 220; accent = 192;   // low: blue, indigo flecks
  } else if (rate <= bands[1].hi) {
    hue = 96;  sat = 200; accent = 48;    // calm: green, yellow-green flecks
  } else if (rate <= bands[2].hi) {
    hue = 36;  sat = 190; accent = 16;    // raised: gold, orange flecks
  } else if (rate <= bands[3].hi) {
    hue = 16;  sat = 220; accent = 48;    // hard: orange, gold flecks
  } else {
    hue = 0;   sat = 220; accent = 224;   // very high: red, rose flecks
  }
}

void render(uint16_t rate) {
  uint32_t now = millis();
  // One visual cycle spans two heartbeats. At ~70 bpm that is about 1.7 s,
  // slow enough to read through the petals, and it still shortens as the rate rises.
  uint32_t beat = 60000UL / rate;
  if (beat < 280) beat = 280;
  uint32_t nextPeriod = beat * 2;

  // Keep the beat's place in the cycle when BPM changes. Restarting
  // beatAt here made every strap update snap the pattern back to the start.
  static uint32_t period = 0;
  uint32_t age = now - beatAt;
  if (period == 0) {
    period = nextPeriod;
    beatAt = now;
    age = 0;
  } else if (nextPeriod != period) {
    uint32_t phase = age % period;
    age = (uint32_t)((phase * (uint64_t)nextPeriod) / period);
    beatAt = now - age;
    period = nextPeriod;
  }

  if (age >= period) {
    uint32_t steps = age / period;
    beatAt += steps * period;
    age -= steps * period;
  }

  uint8_t env = motionEnv(age, period);
  uint8_t hue, sat, accent;
  bandColor(rate, hue, sat, accent);
  // One 0–255 trip per beat. BPM changes rescale age above, so this does not jump.
  uint8_t phase = (period == 0) ? 0 : (uint8_t)(age * 255UL / period);
  uint8_t ring = phase;
  uint8_t sweep = phase;

  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    uint8_t v = 0;
    if (motion == MOTION_BLOOM) {
      int16_t d = abs((int16_t)radius[i] - (int16_t)ring);
      if (d < 42) v = (uint8_t)((42 - d) * 255 / 42);
    } else if (motion == MOTION_HALO) {
      uint8_t behind = (uint8_t)(sweep - angles[i]);
      if (behind < 56) v = (uint8_t)((56 - behind) * 255 / 56);
    } else if (motion == MOTION_BREATH) {
      v = breathLevel(phase);
    } else {
      v = env;
    }

    if (v == 0) {
      leds[i] = CRGB::Black;
      continue;
    }

    // Fixed 7 of 64 LEDs (~11%). Independent of the sweep, so a halo
    // wedge is not half accent.
    bool fleck = (i % 10) == 0;
    uint8_t h = fleck ? accent : hue;
    uint8_t s = sat;
    if (fleck && s > 30) s -= 30;
    leds[i] = CHSV(h, s, v);
  }
}

void darkenDisk() {
  if (diskDark) return;
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  FastLED.show();
  diskDark = true;
}

void updateUserLed(bool waiting) {
  if (!waiting) {
    digitalWrite(LED_BUILTIN, 1 - LED_STATE_ON);
    return;
  }
  bool on = ((millis() / 250) & 1) == 0;
  digitalWrite(LED_BUILTIN, on ? LED_STATE_ON : (1 - LED_STATE_ON));
}

void setup() {
  Serial.begin(115200);

  pinMode(LED_BUILTIN, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  digitalWrite(LED_BUILTIN, 1 - LED_STATE_ON);
  digitalWrite(LED_GREEN, 1 - LED_STATE_ON);
  digitalWrite(LED_BLUE, 1 - LED_STATE_ON);

  defaultBands();
  loadMotion();
  loadBands();
  beatAt = millis();

  FastLED.addLeds<LED_TYPE, DATA_PIN, COLOR_ORDER>(leds, NUM_LEDS);
  FastLED.setBrightness(BRIGHTNESS);
  FastLED.setMaxPowerInVoltsAndMilliamps(5, MILLI_AMPS);
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  FastLED.show();

  Bluefruit.begin(0, 1);
  Bluefruit.autoConnLed(false);
  Bluefruit.setTxPower(4);
  Bluefruit.setName("PulsePetal");
  Bluefruit.Central.setConnectCallback(connect_callback);
  Bluefruit.Central.setDisconnectCallback(disconnect_callback);

  hrms.begin();
  hrmc.setNotifyCallback(hrm_notify_cb);
  hrmc.begin();

  Bluefruit.Scanner.setRxCallback(scan_callback);
  Bluefruit.Scanner.restartOnDisconnect(true);
  Bluefruit.Scanner.setInterval(160, 80);
  Bluefruit.Scanner.useActiveScan(true);
  Bluefruit.Scanner.start(0);
}

void loop() {
  bool portOpen = (bool)Serial;
  if (portOpen && !serialAnnounced) {
    Serial.println(F("PulsePetal"));
    Serial.print(F("motion="));
    Serial.print(motion);
    Serial.print(F(" "));
    Serial.print(motionName(motion));
    Serial.println(motionRestored ? F(" (restored)") : F(" (default)"));
    Serial.println(bandsRestored ? F("bands restored") : F("bands default"));
    printBands();
    printStatus();
    serialAnnounced = true;
  }
  if (!portOpen) serialAnnounced = false;

  if (bpmChanged) {
    bpmChanged = false;
    if (!demoMode) {
      Serial.print(F("strap bpm="));
      Serial.println(liveBpm);
    }
  }

  if (connecting && !linkUp && (int32_t)(millis() - scanHitMs) > 8000) {
    connecting = false;
    Serial.println(F("connect timeout"));
    if (!Bluefruit.Scanner.isRunning()) Bluefruit.Scanner.start(0);
  }

  handleSerial();

  if (sweeping && !sweepPaused && (int32_t)(millis() - sceneDeadline) >= 0) {
    sceneIndex = (sceneIndex + 1) % kSceneCount;
    sceneDeadline = millis() + SCENE_MS;
    printStatus();
  }

  uint16_t rate = 0;
  bool flower = flowerRate(rate);
  updateUserLed(!flower);
  if (!flower) {
    darkenDisk();
    delay(10);
    return;
  }

  static uint32_t nextFrame = 0;
  uint32_t now = millis();
  if ((int32_t)(now - nextFrame) >= 0) {
    nextFrame = now + FRAME_MS;
    render(rate);
    FastLED.show();
    diskDark = false;
  } else {
    delay(1);
  }
}
