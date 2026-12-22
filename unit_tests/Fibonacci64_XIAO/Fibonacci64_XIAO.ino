/*
  Fibonacci64_XIAO — patterns + brightness/current test for the
  One Inch Fibonacci64 (64x SK6805-1515) on a Seeed XIAO.

  Board: https://lectronz.com/products/inch-fibonacci64
  Demo reference: https://github.com/jasoncoon/fibonacci64-one-inch
  Library: FastLED (Library Manager → "FastLED")

  Wiring (XIAO soldered to matching pads, or jumpered):
    XIAO 5V  → board 5V
    XIAO GND → board GND
    XIAO D10 (MOSI) → board Data In   // same pad as QT Py A10/MOSI

  Serial (115200): pattern name, brightness, and rough current estimate.
  Open Serial Monitor, then use the commands listed in printHelp().
*/

// Seeed nRF52 Boards does not link USB Serial unless the sketch includes this.
#include <Adafruit_TinyUSB.h>
#include <FastLED.h>

FASTLED_USING_NAMESPACE

#define DATA_PIN        10          // XIAO D10 / MOSI — QT Py A10 on this PCB
#define LED_TYPE        WS2812B     // SK6805 is WS2812B-compatible
#define COLOR_ORDER     GRB
#define NUM_LEDS        64

#define FRAMES_PER_SECOND  120
#define DEFAULT_BRIGHTNESS 64
#define MILLI_AMPS         1000     // USB / supply ceiling for FastLED power mgmt

// SK6805-1515: ~5 mA per channel → 15 mA full white per LED @ brightness 255
#define MA_PER_LED_FULL_WHITE  15

#include "Map.h"

CRGB leds[NUM_LEDS];

uint8_t gHue = 0;
uint8_t brightness = DEFAULT_BRIGHTNESS;
bool autoplay = true;
uint16_t autoplayMs = 12000;
uint32_t autoplayDeadline = 0;

// ---- pattern index ---------------------------------------------------------
enum PatternId : uint8_t {
  PAT_SPIRAL = 0,
  PAT_RADIAL,
  PAT_ANGLE,
  PAT_PRIDE,
  PAT_TWINKLE,
  PAT_SPARSE30,       // ~30% of LEDs lit
  PAT_CURRENT_TEST,   // stepped brightness for ammeter / USB meter
  PATTERN_COUNT
};

uint8_t currentPattern = PAT_SPIRAL;

const char* patternName(uint8_t id) {
  switch (id) {
    case PAT_SPIRAL:       return "spiral (Fibonacci color waves)";
    case PAT_RADIAL:       return "radial palette";
    case PAT_ANGLE:        return "angle swirl";
    case PAT_PRIDE:        return "pride Fibonacci";
    case PAT_TWINKLE:      return "twinkle";
    case PAT_SPARSE30:     return "sparse ~30%";
    case PAT_CURRENT_TEST: return "CURRENT TEST (dimming sweep)";
    default:               return "?";
  }
}

// Rough LED-array draw estimate (excludes MCU). Useful for relative comparisons.
uint16_t estimateLedMilliamps() {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    sum += leds[i].r + leds[i].g + leds[i].b;
  }
  // 765 = 255*3; scale by global brightness and per-LED full-white budget
  uint32_t ma = (sum * (uint32_t)brightness * MA_PER_LED_FULL_WHITE) / (765UL * 255UL);
  return (uint16_t)ma;
}

void printStatus() {
  Serial.print(F("pattern="));
  Serial.print(currentPattern);
  Serial.print(F(" "));
  Serial.print(patternName(currentPattern));
  Serial.print(F(" | brightness="));
  Serial.print(brightness);
  Serial.print(F(" | est LED mA≈"));
  Serial.print(estimateLedMilliamps());
  Serial.print(F(" | autoplay="));
  Serial.println(autoplay ? F("on") : F("off"));
}

void printHelp() {
  Serial.println();
  Serial.println(F("Commands (type + Enter):"));
  Serial.println(F("  n / p     next / previous pattern"));
  Serial.println(F("  0-6       jump to pattern"));
  Serial.println(F("  + / -     brightness up / down"));
  Serial.println(F("  bN        set brightness (e.g. b32, b128)"));
  Serial.println(F("  a         toggle autoplay"));
  Serial.println(F("  c         jump to CURRENT TEST"));
  Serial.println(F("  s         jump to sparse ~30%"));
  Serial.println(F("  ?         help"));
  Serial.println();
  for (uint8_t i = 0; i < PATTERN_COUNT; i++) {
    Serial.print(F("  "));
    Serial.print(i);
    Serial.print(F(": "));
    Serial.println(patternName(i));
  }
  Serial.println();
  Serial.println(F("CURRENT TEST: solid white, brightness steps 8→255,"));
  Serial.println(F("  8 s each — read your USB meter / ammeter at each step."));
  Serial.println();
}

void applyBrightness() {
  FastLED.setBrightness(brightness);
}

void nextPattern(int8_t delta) {
  int8_t next = (int8_t)currentPattern + delta;
  while (next < 0) next += PATTERN_COUNT;
  while (next >= PATTERN_COUNT) next -= PATTERN_COUNT;
  currentPattern = (uint8_t)next;
  autoplayDeadline = millis() + autoplayMs;
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  printStatus();
}

void setPattern(uint8_t id) {
  if (id >= PATTERN_COUNT) return;
  currentPattern = id;
  autoplay = false;
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  printStatus();
}

// ---- patterns --------------------------------------------------------------

void patternSpiral() {
  static uint16_t pseudotime = 0;
  static uint16_t lastMillis = 0;
  static uint16_t hue16 = 0;

  uint8_t brightdepth = beatsin88(341, 96, 224);
  uint16_t brightnessthetainc16 = beatsin88(203, (25 * 256), (40 * 256));
  uint8_t msmultiplier = beatsin88(147, 23, 60);

  uint16_t ms = millis();
  uint16_t deltams = ms - lastMillis;
  lastMillis = ms;
  pseudotime += deltams * msmultiplier;
  hue16 += deltams * beatsin88(400, 5, 9);

  uint16_t brightnesstheta16 = pseudotime;
  uint16_t h16 = hue16;
  uint16_t hueinc16 = beatsin88(113, 300, 1500);

  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    h16 += hueinc16;
    uint8_t hue8 = h16 / 256;
    uint16_t h16_128 = h16 >> 7;
    if (h16_128 & 0x100) {
      hue8 = 255 - (h16_128 >> 1);
    } else {
      hue8 = h16_128 >> 1;
    }

    brightnesstheta16 += brightnessthetainc16;
    uint16_t b16 = sin16(brightnesstheta16) + 32768;
    uint16_t bri16 = (uint32_t)((uint32_t)b16 * (uint32_t)b16) / 65536;
    uint8_t bri8 = (uint32_t)(((uint32_t)bri16) * brightdepth) / 65536;
    bri8 += (255 - brightdepth);

    CRGB c = CHSV(hue8, 240, bri8);
    uint16_t pixel = fibonacciToPhysical[i];
    pixel = (NUM_LEDS - 1) - pixel;
    nblend(leds[pixel], c, 128);
  }
}

void patternRadial() {
  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    uint8_t r = physicalToFibonacci[i];
    leds[i] = CHSV(beat8(24) - (r * 4), 255, 255);
  }
}

void patternAngle() {
  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    leds[i] = CHSV(beat8(20) - angles[i], 255, 255);
  }
}

void patternPride() {
  static uint16_t pseudotime = 0;
  static uint16_t lastMillis = 0;
  static uint16_t hue16 = 0;

  uint8_t sat8 = beatsin88(87, 220, 250);
  uint8_t brightdepth = beatsin88(341, 96, 224);
  uint16_t brightnessthetainc16 = beatsin88(203, (25 * 256), (40 * 256));
  uint8_t msmultiplier = beatsin88(147, 23, 60);

  uint16_t hueinc16 = beatsin88(113, 1, 3000);
  uint16_t ms = millis();
  uint16_t deltams = ms - lastMillis;
  lastMillis = ms;
  pseudotime += deltams * msmultiplier;
  hue16 += deltams * beatsin88(400, 5, 9);
  uint16_t brightnesstheta16 = pseudotime;
  uint16_t h16 = hue16;

  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    h16 += hueinc16;
    uint8_t hue8 = h16 / 256;

    brightnesstheta16 += brightnessthetainc16;
    uint16_t b16 = sin16(brightnesstheta16) + 32768;
    uint16_t bri16 = (uint32_t)((uint32_t)b16 * (uint32_t)b16) / 65536;
    uint8_t bri8 = (uint32_t)(((uint32_t)bri16) * brightdepth) / 65536;
    bri8 += (255 - brightdepth);

    CRGB c = CHSV(hue8, sat8, bri8);
    uint16_t pixel = fibonacciToPhysical[i];
    pixel = (NUM_LEDS - 1) - pixel;
    nblend(leds[pixel], c, 64);
  }
}

void patternTwinkle() {
  fadeToBlackBy(leds, NUM_LEDS, 20);
  if (random8() < 40) {
    uint8_t i = random8(NUM_LEDS);
    leds[i] += CHSV(gHue + random8(64), 200, 255);
  }
  if (random8() < 20) {
    leds[fibonacciToPhysical[random8(NUM_LEDS)]] += CRGB::White;
  }
}

// Light ~30% of LEDs (19 of 64), spaced along the Fibonacci spiral.
void patternSparse30() {
  const uint8_t ON_COUNT = 19;   // 19/64 ≈ 29.7%
  fill_solid(leds, NUM_LEDS, CRGB::Black);

  for (uint8_t k = 0; k < ON_COUNT; k++) {
    // Evenly sample the spiral index space
    uint8_t fibIndex = (uint8_t)((uint16_t)k * NUM_LEDS / ON_COUNT);
    uint8_t phys = fibonacciToPhysical[fibIndex];
    // Soft hue drift along the spiral; full channel value so brightness
    // alone controls perceived / measured intensity.
    leds[phys] = CHSV(gHue + fibIndex * 4, 200, 255);
  }
}

// Hold solid white at each brightness so you can read current draw.
void patternCurrentTest() {
  static const uint8_t steps[] = { 8, 16, 32, 48, 64, 96, 128, 192, 255 };
  static const uint8_t stepCount = sizeof(steps) / sizeof(steps[0]);
  static uint8_t step = 0;
  static uint32_t stepStarted = 0;
  static bool announced = false;
  const uint32_t holdMs = 8000;

  if (stepStarted == 0) {
    step = 0;
    stepStarted = millis();
    announced = false;
  }

  brightness = steps[step];
  applyBrightness();
  fill_solid(leds, NUM_LEDS, CRGB::White);

  if (!announced) {
    uint16_t theoryMa = (uint16_t)((uint32_t)NUM_LEDS * MA_PER_LED_FULL_WHITE * brightness / 255);
    Serial.println(F("---------- CURRENT TEST ----------"));
    Serial.print(F("step "));
    Serial.print(step + 1);
    Serial.print(F("/"));
    Serial.print(stepCount);
    Serial.print(F("  brightness="));
    Serial.print(brightness);
    Serial.print(F("  theory full-white mA≈"));
    Serial.print(theoryMa);
    Serial.println(F("  (measure now for ~8s)"));
    announced = true;
  }

  if (millis() - stepStarted >= holdMs) {
    step++;
    if (step >= stepCount) {
      Serial.println(F("CURRENT TEST complete — returning to spiral."));
      step = 0;
      stepStarted = 0;
      announced = false;
      brightness = DEFAULT_BRIGHTNESS;
      applyBrightness();
      setPattern(PAT_SPIRAL);
      return;
    }
    stepStarted = millis();
    announced = false;
  }
}

void runPattern() {
  switch (currentPattern) {
    case PAT_SPIRAL:       patternSpiral(); break;
    case PAT_RADIAL:       patternRadial(); break;
    case PAT_ANGLE:        patternAngle(); break;
    case PAT_PRIDE:        patternPride(); break;
    case PAT_TWINKLE:      patternTwinkle(); break;
    case PAT_SPARSE30:     patternSparse30(); break;
    case PAT_CURRENT_TEST: patternCurrentTest(); break;
  }
}

// ---- serial control --------------------------------------------------------

void handleSerial() {
  if (!Serial.available()) return;

  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line.length() == 0) return;

  char c = line.charAt(0);

  if (c == '?' || line == "help") {
    printHelp();
  } else if (c == 'n') {
    autoplay = false;
    nextPattern(1);
  } else if (c == 'p') {
    autoplay = false;
    nextPattern(-1);
  } else if (c == '+') {
    if (brightness < 248) brightness += 8;
    else brightness = 255;
    applyBrightness();
    printStatus();
  } else if (c == '-') {
    if (brightness > 8) brightness -= 8;
    else brightness = 1;
    applyBrightness();
    printStatus();
  } else if (c == 'a') {
    autoplay = !autoplay;
    autoplayDeadline = millis() + autoplayMs;
    printStatus();
  } else if (c == 'c') {
    setPattern(PAT_CURRENT_TEST);
  } else if (c == 's') {
    setPattern(PAT_SPARSE30);
  } else if (c == 'b' && line.length() > 1) {
    int v = line.substring(1).toInt();
    if (v < 1) v = 1;
    if (v > 255) v = 255;
    brightness = (uint8_t)v;
    applyBrightness();
    printStatus();
  } else if (c >= '0' && c <= '9') {
    setPattern((uint8_t)(c - '0'));
  }
}

// ---- Arduino entry ---------------------------------------------------------

void setup() {
  Serial.begin(115200);
  delay(500);

  FastLED.addLeds<LED_TYPE, DATA_PIN, COLOR_ORDER>(leds, NUM_LEDS);
  FastLED.setDither(true);
  FastLED.setCorrection(TypicalSMD5050);
  FastLED.setMaxPowerInVoltsAndMilliamps(5, MILLI_AMPS);
  applyBrightness();
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  FastLED.show();

  autoplayDeadline = millis() + autoplayMs;

  Serial.println(F("Fibonacci64_XIAO ready."));
  printHelp();
  printStatus();
}

void loop() {
  handleSerial();

  EVERY_N_MILLISECONDS(20) { gHue++; }

  if (autoplay && currentPattern != PAT_CURRENT_TEST && millis() > autoplayDeadline) {
    // Skip current-test during autoplay
    uint8_t next = currentPattern + 1;
    if (next >= PAT_CURRENT_TEST) next = 0;
    currentPattern = next;
    autoplayDeadline = millis() + autoplayMs;
    fill_solid(leds, NUM_LEDS, CRGB::Black);
    printStatus();
  }

  runPattern();
  FastLED.show();

  EVERY_N_SECONDS(5) {
    if (currentPattern != PAT_CURRENT_TEST) {
      Serial.print(F("est LED mA≈"));
      Serial.println(estimateLedMilliamps());
    }
  }

  FastLED.delay(1000 / FRAMES_PER_SECOND);
}
