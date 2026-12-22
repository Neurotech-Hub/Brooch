/*
  LED playground for the Fibonacci64 disk behind flower petals.

  Color follows a simulated heart-rate band. Motion is one of four
  patterns, chosen over serial and restored after reset.

  Seeed nRF52 core 1.1.13 has no EEPROM.h. The motion id is stored in
  the on-chip LittleFS volume (InternalFS), which survives reset.

  Wiring: D10 data, 5V, GND. 64x SK6805 as WS2812B GRB.
  Serial 115200.
*/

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
#define MOTION_FILE         "/motion.bin"
#define MOTION_MAGIC        0xA5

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
  { 0,   "no signal" }
};
static const uint8_t kSceneCount = sizeof(kScenes) / sizeof(kScenes[0]);

CRGB leds[NUM_LEDS];

uint8_t motion = MOTION_BREATH;
bool motionRestored = false;
bool fsReady = false;

uint8_t sceneIndex = 0;
uint16_t bpm = 72;
bool autoCycle = true;
uint32_t sceneDeadline = 0;
uint32_t beatAt = 0;

char lineBuf[16];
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

void printHelp() {
  Serial.println(F("Commands:"));
  Serial.println(F("  1 breath   2 bloom   3 halo   4 double"));
  Serial.println(F("  a  pause/resume scene cycle (8 s)"));
  Serial.println(F("  n  next scene"));
  Serial.println(F("  +  bpm +5, pause cycle"));
  Serial.println(F("  -  bpm -5, pause cycle"));
  Serial.println(F("  r  reboot (checks that the motion was saved)"));
  Serial.println(F("  ?  help"));
}

void printStatus() {
  Serial.print(F("motion="));
  Serial.print(motion);
  Serial.print(F(" "));
  Serial.print(motionName(motion));
  Serial.print(F(" | scene="));
  Serial.print(autoCycle ? kScenes[sceneIndex].name : "manual");
  Serial.print(F(" | bpm="));
  Serial.print(bpm);
  Serial.print(F(" | auto="));
  Serial.println(autoCycle ? F("on") : F("off"));
}

void announce() {
  Serial.println(F("LED playground"));
  Serial.print(F("motion="));
  Serial.print(motion);
  Serial.print(F(" "));
  Serial.print(motionName(motion));
  Serial.println(motionRestored ? F(" (restored)") : F(" (default)"));
  printStatus();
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

void nextScene() {
  sceneIndex = (sceneIndex + 1) % kSceneCount;
  bpm = kScenes[sceneIndex].bpm;
  sceneDeadline = millis() + SCENE_MS;
  printStatus();
}

void nudgeBpm(int delta) {
  autoCycle = false;
  int next = (int)bpm + delta;
  if (next < 0) next = 0;
  if (next > 220) next = 220;
  bpm = (uint16_t)next;
  printStatus();
}

void handleLine(char* line) {
  if (line[0] == '\0') return;
  if (line[1] == '\0' && line[0] >= '1' && line[0] <= '4') {
    setMotion((uint8_t)(line[0] - '0'));
  } else if (line[0] == 'a' || line[0] == 'A') {
    autoCycle = !autoCycle;
    sceneDeadline = millis() + SCENE_MS;
    if (autoCycle) bpm = kScenes[sceneIndex].bpm;
    printStatus();
  } else if (line[0] == 'n' || line[0] == 'N') {
    nextScene();
  } else if (line[0] == '+') {
    nudgeBpm(5);
  } else if (line[0] == '-') {
    nudgeBpm(-5);
  } else if (line[0] == 'r' || line[0] == 'R') {
    Serial.println(F("rebooting"));
    Serial.flush();
    delay(40);
    NVIC_SystemReset();
  } else if (line[0] == '?') {
    printHelp();
  }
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

uint8_t bump(uint32_t age, uint32_t start, uint32_t width) {
  if (width < 2 || age < start || age >= start + width) return 0;
  uint32_t x = age - start;
  uint32_t half = width / 2;
  if (x < half) return (uint8_t)(x * 255UL / half);
  uint32_t tail = width - half;
  return (uint8_t)((width - x) * 255UL / tail);
}

uint8_t breathEnv(uint32_t age, uint32_t period) {
  uint32_t attack = period / 8;
  if (attack < 30) attack = 30;
  if (attack >= period) attack = period / 2;
  if (age < attack) return (uint8_t)(age * 255UL / attack);
  uint32_t fade = period - attack;
  if (fade == 0) return 0;
  return (uint8_t)((period - age) * 255UL / fade);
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
  return breathEnv(age, period);
}

void bandColor(uint16_t rate, uint8_t& hue, uint8_t& sat) {
  if (rate == 0) {
    hue = 160;
    sat = 40;
  } else if (rate < 55) {
    hue = 160;
    sat = 255;
  } else if (rate < 95) {
    hue = 96;
    sat = 230;
  } else if (rate < 130) {
    hue = 36;
    sat = 210;
  } else if (rate < 160) {
    hue = 20;
    sat = 255;
  } else {
    hue = 0;
    sat = 255;
  }
}

uint8_t scaleEnv(uint8_t env, uint8_t base, uint8_t peak) {
  return base + (uint8_t)((uint16_t)(peak - base) * env / 255);
}

void render() {
  uint32_t now = millis();
  uint32_t period = (bpm == 0) ? 3000UL : (60000UL / bpm);
  if (period < 280) period = 280;

  uint32_t age = now - beatAt;
  if (age >= period) {
    uint32_t steps = age / period;
    beatAt += steps * period;
    age -= steps * period;
  }

  uint8_t env = motionEnv(age, period);
  uint8_t hue, sat;
  bandColor(bpm, hue, sat);
  uint8_t base = (bpm == 0) ? 10 : 22;
  uint8_t peak = (bpm == 0) ? 64 : 255;
  uint8_t disk = scaleEnv(env, base, peak);

  uint32_t travel = period * 45 / 100;
  if (travel < 80) travel = 80;
  uint16_t ring = (age >= travel) ? 230 : (uint16_t)(age * 230UL / travel);

  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    uint8_t v = disk;
    if (motion == MOTION_BLOOM) {
      int16_t d = (int16_t)radius[i] - (int16_t)ring;
      if (d > 20) v = base;
      else if (d >= -16) v = disk;
      else v = scaleEnv(env, base, (uint8_t)(base + 70));
    } else if (motion == MOTION_HALO) {
      v = (radius[i] >= 170) ? disk : base;
    }
    leds[i] = CHSV(hue, sat, v);
  }
}

void setup() {
  Serial.begin(115200);

  loadMotion();
  bpm = kScenes[0].bpm;
  beatAt = millis();
  sceneDeadline = millis() + SCENE_MS;

  FastLED.addLeds<LED_TYPE, DATA_PIN, COLOR_ORDER>(leds, NUM_LEDS);
  FastLED.setBrightness(BRIGHTNESS);
  FastLED.setMaxPowerInVoltsAndMilliamps(5, MILLI_AMPS);
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  FastLED.show();
}

void loop() {
  bool portOpen = (bool)Serial;
  if (portOpen && !serialAnnounced) {
    announce();
    serialAnnounced = true;
  }
  if (!portOpen) serialAnnounced = false;

  handleSerial();

  if (autoCycle && (int32_t)(millis() - sceneDeadline) >= 0) {
    nextScene();
  }

  static uint32_t nextFrame = 0;
  uint32_t now = millis();
  if ((int32_t)(now - nextFrame) >= 0) {
    nextFrame = now + FRAME_MS;
    render();
    FastLED.show();
  }
}
