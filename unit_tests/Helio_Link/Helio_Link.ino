/*
  Helio strap link test for the Seeed XIAO nRF52840.

  Connects as a BLE central to Heart Rate Service 0x180D and logs
  notification timing and packet layout. Serial commands turn on
  FastLED updates so a later sketch can see whether show() disturbs
  the link.

  Disconnect nRF Connect and the phone app first. The strap accepts
  one central.

  Serial 115200. s = LED show at 30 fps, f = 60 fps, q = LEDs off.
*/

#include <bluefruit.h>
#include <FastLED.h>

#define DATA_PIN        10
#define LED_TYPE        WS2812B
#define COLOR_ORDER     GRB
#define NUM_LEDS        64
#define BRIGHTNESS      40
#define MILLI_AMPS      500

#define NOTE_MAX        20
#define NOTE_SLOTS      8
#define SEEN_MAX        16

struct HrNote {
  uint32_t tMs;
  uint32_t gapMs;
  bool hasGap;
  uint8_t len;
  uint8_t data[NOTE_MAX];
};

CRGB leds[NUM_LEDS];

BLEClientService        hrms(UUID16_SVC_HEART_RATE);
BLEClientCharacteristic hrmc(UUID16_CHR_HEART_RATE_MEASUREMENT);

HrNote notes[NOTE_SLOTS];
volatile uint8_t noteHead = 0;
volatile uint8_t noteTail = 0;
volatile uint32_t noteDrops = 0;

volatile uint32_t notifyCount = 0;
volatile uint32_t gapCount = 0;
volatile uint32_t gapSum = 0;
volatile uint32_t gapMin = 0;
volatile uint32_t gapMax = 0;
volatile bool haveLastNotify = false;
volatile uint32_t lastNotifyMs = 0;

uint32_t windowDrops = 0;
uint32_t showSum = 0;
uint32_t showCount = 0;
uint32_t showLast = 0;

uint32_t cycleCount() {
  if ((DWT->CTRL & DWT_CTRL_CYCCNTENA_Msk) == 0) {
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  }
  return DWT->CYCCNT;
}
uint32_t statsAt = 0;
uint8_t stressFps = 0;

bool connecting = false;
bool linkUp = false;
bool connectViaService = false;
uint32_t scanHitMs = 0;
int8_t advRssi = 0;
char advName[32];
char statusLine[96];
char linkReport[240];

ble_gap_addr_t seen[SEEN_MAX];
uint8_t seenCount = 0;
bool seenFullNoted = false;

ble_gap_addr_t skipAddr;
bool haveSkip = false;
uint32_t skipUntil = 0;

char lineBuf[12];
uint8_t lineLen = 0;
bool serialAnnounced = false;

bool sameAddr(const ble_gap_addr_t& a, const ble_gap_addr_t& b) {
  return a.addr_type == b.addr_type && memcmp(a.addr, b.addr, 6) == 0;
}

void setStatus(const char* text) {
  strncpy(statusLine, text, sizeof(statusLine) - 1);
  statusLine[sizeof(statusLine) - 1] = '\0';
}

bool containsIgnore(const char* hay, const char* needle) {
  if (!hay || !needle || !needle[0]) return false;
  size_t nlen = strlen(needle);
  for (const char* p = hay; *p; p++) {
    size_t i = 0;
    while (i < nlen) {
      char a = p[i];
      char b = needle[i];
      if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
      if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
      if (a != b) break;
      i++;
    }
    if (i == nlen) return true;
    if (p[i] == '\0' && i < nlen) return false;
  }
  return false;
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

bool advHasHrs(const ble_gap_evt_adv_report_t* report) {
  uint8_t buf[31];
  const uint8_t types[] = {
    BLE_GAP_AD_TYPE_16BIT_SERVICE_UUID_COMPLETE,
    BLE_GAP_AD_TYPE_16BIT_SERVICE_UUID_MORE_AVAILABLE
  };
  for (uint8_t t = 0; t < 2; t++) {
    uint8_t n = Bluefruit.Scanner.parseReportByType(report, types[t], buf, sizeof(buf));
    for (uint8_t i = 0; i + 1 < n; i += 2) {
      uint16_t uuid = buf[i] | ((uint16_t)buf[i + 1] << 8);
      if (uuid == UUID16_SVC_HEART_RATE) return true;
    }
  }
  return false;
}

void printAddr(const ble_gap_addr_t& addr) {
  for (int i = 5; i >= 0; i--) {
    if (addr.addr[i] < 16) Serial.print('0');
    Serial.print(addr.addr[i], HEX);
    if (i) Serial.print(':');
  }
}

void logAdvertiser(const ble_gap_evt_adv_report_t* report) {
  for (uint8_t i = 0; i < seenCount; i++) {
    if (sameAddr(seen[i], report->peer_addr)) return;
  }
  if (seenCount >= SEEN_MAX) {
    if (!seenFullNoted) {
      seenFullNoted = true;
      Serial.println(F("adv list full"));
    }
    return;
  }
  seen[seenCount++] = report->peer_addr;

  char name[32];
  readAdvName(report, name, sizeof(name));
  bool hrs = advHasHrs(report) || Bluefruit.Scanner.checkReportForService(report, hrms);

  Serial.print(F("adv "));
  printAddr(report->peer_addr);
  Serial.print(F(" rssi="));
  Serial.print(report->rssi);
  Serial.print(F(" name='"));
  Serial.print(name[0] ? name : "-");
  Serial.print(F("' hrs="));
  Serial.println(hrs ? F("yes") : F("no"));
}

bool nameMatches(const char* name) {
  return containsIgnore(name, "helio") || containsIgnore(name, "amazfit");
}

bool skipped(const ble_gap_evt_adv_report_t* report) {
  return haveSkip && (int32_t)(millis() - skipUntil) < 0 && sameAddr(skipAddr, report->peer_addr);
}

void rememberSkip(uint16_t conn_handle) {
  skipAddr = Bluefruit.Connection(conn_handle)->getPeerAddr();
  haveSkip = true;
  skipUntil = millis() + 20000;
}

void hrm_notify_cb(BLEClientCharacteristic* chr, uint8_t* data, uint16_t len) {
  (void)chr;
  uint32_t now = millis();
  uint32_t gap = 0;
  bool hasGap = false;
  if (haveLastNotify) {
    gap = now - lastNotifyMs;
    hasGap = true;
    if (gapCount == 0 || gap < gapMin) gapMin = gap;
    if (gap > gapMax) gapMax = gap;
    gapSum += gap;
    gapCount++;
  }
  haveLastNotify = true;
  lastNotifyMs = now;
  notifyCount++;

  uint8_t next = (uint8_t)((noteHead + 1) % NOTE_SLOTS);
  if (next == noteTail) {
    noteDrops++;
    return;
  }
  HrNote& note = notes[noteHead];
  note.tMs = now;
  note.gapMs = gap;
  note.hasGap = hasGap;
  note.len = (len > NOTE_MAX) ? NOTE_MAX : (uint8_t)len;
  if (note.len) memcpy(note.data, data, note.len);
  noteHead = next;
}

void scan_callback(ble_gap_evt_adv_report_t* report) {
  logAdvertiser(report);

  if (linkUp || connecting || Bluefruit.Central.connected() || skipped(report)) {
    Bluefruit.Scanner.resume();
    return;
  }

  char name[32];
  readAdvName(report, name, sizeof(name));
  bool hrs = Bluefruit.Scanner.checkReportForService(report, hrms);
  bool named = nameMatches(name);
  if (!hrs && !named) {
    Bluefruit.Scanner.resume();
    return;
  }

  connectViaService = hrs;
  advRssi = report->rssi;
  scanHitMs = millis();
  strncpy(advName, name, sizeof(advName) - 1);
  advName[sizeof(advName) - 1] = '\0';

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
  haveLastNotify = false;

  uint32_t linkMs = millis() - scanHitMs;
  BLEConnection* conn = Bluefruit.Connection(conn_handle);
  char peer[32];
  memset(peer, 0, sizeof(peer));
  conn->getPeerName(peer, sizeof(peer) - 1);

  uint16_t interval = conn->getConnectionInterval();
  uint16_t latency = conn->getSlaveLatency();
  uint16_t supervision = conn->getSupervisionTimeout();

  const char* who = peer[0] ? peer : (advName[0] ? advName : "(no name)");
  snprintf(linkReport, sizeof(linkReport),
           "link %lu ms via %s | peer=%s | adv_rssi=%d | interval=%u (%lu ms) latency=%u supervision=%u (%lu ms)",
           (unsigned long)linkMs,
           connectViaService ? "service" : "name",
           who,
           (int)advRssi,
           interval,
           (unsigned long)interval * 5 / 4,
           latency,
           supervision,
           (unsigned long)supervision * 10);
  Serial.println(linkReport);

  uint32_t t0 = millis();
  if (!hrms.discover(conn_handle) || !hrmc.discover()) {
    Serial.println(F("Heart Rate Measurement missing"));
    setStatus("discover failed");
    rememberSkip(conn_handle);
    Bluefruit.disconnect(conn_handle);
    return;
  }
  uint32_t discoverMs = millis() - t0;
  bool notified = hrmc.enableNotify();
  char extra[48];
  snprintf(extra, sizeof(extra), " | discover=%lu ms notify=%s",
           (unsigned long)discoverMs, notified ? "on" : "failed");
  strncat(linkReport, extra, sizeof(linkReport) - strlen(linkReport) - 1);
  Serial.println(extra);

  if (notified) setStatus("connected, notifications on");
  else setStatus("enableNotify failed");
}

void disconnect_callback(uint16_t conn_handle, uint8_t reason) {
  (void)conn_handle;
  linkUp = false;
  connecting = false;
  haveLastNotify = false;
  Serial.print(F("disconnected reason=0x"));
  Serial.println(reason, HEX);
  snprintf(statusLine, sizeof(statusLine), "disconnected reason=0x%02X", reason);
}

void printHexByte(uint8_t v) {
  if (v < 16) Serial.print('0');
  Serial.print(v, HEX);
}

void printNote(const HrNote& note) {
  Serial.print(F("notify"));
  if (note.hasGap) {
    Serial.print(F(" gap="));
    Serial.print(note.gapMs);
    Serial.print(F(" ms"));
  } else {
    Serial.print(F(" gap=-"));
  }

  if (note.len < 2) {
    Serial.println(F(" short"));
    return;
  }

  uint8_t flags = note.data[0];
  uint16_t bpm;
  uint8_t i = 1;
  if (flags & 0x01) {
    if (note.len < 3) {
      Serial.println(F(" truncated"));
      return;
    }
    bpm = note.data[1] | ((uint16_t)note.data[2] << 8);
    i = 3;
  } else {
    bpm = note.data[1];
    i = 2;
  }

  Serial.print(F(" bpm="));
  Serial.print(bpm);
  Serial.print(F(" flags=0x"));
  printHexByte(flags);
  Serial.print(F(" contact="));
  if (flags & 0x04) Serial.print((flags & 0x02) ? F("yes") : F("no"));
  else Serial.print(F("n/a"));

  if (flags & 0x08) i = (uint8_t)(i + 2);

  Serial.print(F(" rr="));
  if (!(flags & 0x10) || i + 1 >= note.len) {
    Serial.print(F("none"));
  } else {
    bool first = true;
    while (i + 1 < note.len) {
      uint16_t rr = note.data[i] | ((uint16_t)note.data[i + 1] << 8);
      uint32_t rrMs = (uint32_t)rr * 1000UL / 1024UL;
      if (!first) Serial.print(',');
      Serial.print(rrMs);
      first = false;
      i = (uint8_t)(i + 2);
    }
  }

  Serial.print(F(" raw"));
  for (uint8_t b = 0; b < note.len; b++) {
    Serial.print(' ');
    printHexByte(note.data[b]);
  }
  Serial.println();
}

void drainNotes() {
  while (noteTail != noteHead) {
    printNote(notes[noteTail]);
    noteTail = (uint8_t)((noteTail + 1) % NOTE_SLOTS);
  }
}

void resetWindow() {
  gapCount = 0;
  gapSum = 0;
  gapMin = 0;
  gapMax = 0;
  showSum = 0;
  showCount = 0;
  showLast = 0;
  windowDrops = noteDrops;
}

void printStats() {
  uint32_t drops = noteDrops - windowDrops;
  Serial.print(F("stats notifies="));
  Serial.print(notifyCount);
  Serial.print(F(" gaps="));
  Serial.print(gapCount);
  if (gapCount) {
    Serial.print(F(" gap_ms min="));
    Serial.print(gapMin);
    Serial.print(F(" max="));
    Serial.print(gapMax);
    Serial.print(F(" avg="));
    Serial.print(gapSum / gapCount);
  }
  Serial.print(F(" drops="));
  Serial.print(drops);
  Serial.print(F(" show_n="));
  Serial.print(showCount);
  Serial.print(F(" show_us_avg="));
  Serial.print(showCount ? (showSum / showCount) : 0);
  Serial.print(F(" show_us_last="));
  Serial.print(showLast);
  Serial.print(F(" stress="));
  Serial.println(stressFps);
  resetWindow();
}

void setStress(uint8_t fps) {
  stressFps = fps;
  resetWindow();
  if (fps == 0) {
    fill_solid(leds, NUM_LEDS, CRGB::Black);
    FastLED.show();
    Serial.println(F("stress=0 leds off"));
  } else {
    Serial.print(F("stress="));
    Serial.println(fps);
  }
}

void handleLine(const char* line) {
  if (line[0] == 's' || line[0] == 'S') setStress(30);
  else if (line[0] == 'f' || line[0] == 'F') setStress(60);
  else if (line[0] == 'q' || line[0] == 'Q') setStress(0);
  else if (line[0] == '?') {
    Serial.println(F("s 30 fps LED show, f 60 fps, q LEDs off"));
  }
}

void handleSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      lineBuf[lineLen] = '\0';
      if (lineLen) handleLine(lineBuf);
      lineLen = 0;
    } else if (lineLen + 1 < sizeof(lineBuf)) {
      lineBuf[lineLen++] = c;
    }
  }
}

void setup() {
  Serial.begin(115200);
  setStatus("scanning");

  FastLED.addLeds<LED_TYPE, DATA_PIN, COLOR_ORDER>(leds, NUM_LEDS);
  FastLED.setBrightness(BRIGHTNESS);
  FastLED.setMaxPowerInVoltsAndMilliamps(5, MILLI_AMPS);
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  FastLED.show();

  Bluefruit.begin(0, 1);
  Bluefruit.setTxPower(4);
  Bluefruit.setName("BroochHR");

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

  statsAt = millis() + 10000;
}

void loop() {
  bool portOpen = (bool)Serial;
  if (portOpen && !serialAnnounced) {
    Serial.println(F("Helio link test"));
    Serial.println(statusLine);
    if (linkReport[0]) Serial.println(linkReport);
    Serial.println(F("s = 30 fps, f = 60 fps, q = LEDs off"));
    serialAnnounced = true;
  }
  if (!portOpen) serialAnnounced = false;

  if (connecting && !linkUp && (int32_t)(millis() - scanHitMs) > 8000) {
    connecting = false;
    Serial.println(F("connect timeout"));
    if (!Bluefruit.Scanner.isRunning()) Bluefruit.Scanner.start(0);
  }

  handleSerial();
  drainNotes();

  if ((int32_t)(millis() - statsAt) >= 0) {
    statsAt = millis() + 10000;
    printStats();
  }

  if (stressFps) {
    static uint32_t nextFrame = 0;
    uint32_t now = millis();
    if ((int32_t)(now - nextFrame) >= 0) {
      uint32_t frameMs = (stressFps >= 60) ? 16 : 33;
      nextFrame = now + frameMs;
      fill_solid(leds, NUM_LEDS, CRGB(80, 0, 0));
      uint32_t t0 = cycleCount();
      FastLED.show();
      uint32_t dt = (cycleCount() - t0) / 64;
      showSum += dt;
      showCount++;
      showLast = dt;
    }
  }
}
