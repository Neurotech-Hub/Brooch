# Fibonacci64_XIAO

Arduino sketch for the [One Inch Fibonacci64](https://lectronz.com/products/inch-fibonacci64) on a Seeed Studio XIAO, using **FastLED** (the library used by [jasoncoon/fibonacci64-one-inch](https://github.com/jasoncoon/fibonacci64-one-inch) — not “FestLED”).

## Hardware

| Signal | XIAO pin | Board pad |
|--------|----------|-----------|
| 5V     | 5V       | 5V        |
| GND    | GND      | GND       |
| Data   | **D10 (MOSI)** | Data In (same pad as QT Py **A10/MOSI**) |

The PCB footprint matches Adafruit QT Py / Seeed XIAO. Solder the XIAO on, or jumper those three nets.

LEDs are **SK6805-1515** (~15 mA max each at full white). Treat them as WS2812B in FastLED (`GRB`).

At 100% white on all 64: theoretical **~960 mA**. Prefer USB that can supply ≥1 A, or keep brightness ≤64 for wearables.

## Setup (Arduino IDE)

1. Install board support for your XIAO (Seeed SAMD / RP2040 / etc.).
2. Install **FastLED** from Library Manager (3.6+ recommended).
3. Open `Fibonacci64_XIAO/Fibonacci64_XIAO.ino`.
4. Select your XIAO board + port, upload.
5. Open Serial Monitor at **115200**.

If LEDs don’t respond on a non-SAMD XIAO, confirm `DATA_PIN` is still the physical MOSI pad for that variant.

## Patterns

| # | Name | Notes |
|---|------|--------|
| 0 | spiral | Fibonacci color waves |
| 1 | radial | Hue by spiral radius |
| 2 | angle | Hue by angle |
| 3 | pride | Soft pride-style blend on spiral order |
| 4 | twinkle | Sparse sparkles |
| 5 | sparse ~30% | **19 of 64** LEDs lit along the spiral |
| 6 | CURRENT TEST | Solid white brightness sweep for current measurement |

Autoplay cycles 0→5 every 12 s (skips the current test).

## Serial commands

```
n / p     next / previous pattern
0-6       jump to pattern
+ / -     brightness ±8
bN        set brightness (e.g. b32)
a         toggle autoplay
c         start CURRENT TEST
s         sparse ~30%
?         help
```

## Measuring dimming vs current

1. Put a USB power meter inline, or an ammeter on the 5V feed to the LED board.
2. Send `c` (or select pattern 6).
3. The sketch holds **solid white** at brightness 8, 16, 32, 48, 64, 96, 128, 192, 255 — **8 seconds each**.
4. Record mA at each step from Serial prompts.

Compare with pattern `s` (~30% lit) at the same brightness (`b64`, etc.) to separate “fewer pixels” from “dimmer PWM.”

Serial also prints a rough `est LED mA≈` from pixel + brightness math (MCU draw not included). Use the meter for truth; the estimate is for relative checks.

`FastLED.setMaxPowerInVoltsAndMilliamps(5, 1000)` caps draw near 1 A — raise `MILLI_AMPS` in the sketch if your supply allows and you want brighter full-white tests.
