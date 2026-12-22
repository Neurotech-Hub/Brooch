# PulsePetal

PulsePetal is the light inside the flower brooch. It listens to an Amazfit Helio strap. Put the band on your wrist and the flower starts to follow your heart rate.

The flower stays dark until the strap is found. A small red light on the board blinks while it is waiting. Once the band is on and connected, that red light turns off and the flower takes over.

Only one thing can listen to the strap at a time. Close the phone app, or nRF Connect, before using the brooch.

## What you see

The color follows how fast your heart is beating.

| Heart rate | Beats per minute | Color |
|---|---|---|
| Low | 30–54 | Blue |
| Calm | 55–94 | Green |
| Raised | 95–129 | Gold |
| Hard | 130–159 | Orange |
| Very high | 160–220 | Red |

The motion follows the beat. A calm rate moves slowly. A faster rate moves more quickly. Each picture takes about two heartbeats, so it stays easy to see.

## Motions

You can switch the picture at any time. The brooch remembers the last one you picked.

| Type this | What the flower does |
|---|---|
| `1` or `breath` | The whole flower swells and settles |
| `2` or `bloom` | A bright ring moves out from the center |
| `3` or `halo` | A light travels around the edge |
| `4` or `double` | Two quick pulses, one after the other |

## How to type commands

Open the Serial Monitor for the board at **115200**. Type a command and press Enter. Capital letters are fine.

## Try it without the strap

Demo mode plays heart rates on the flower while the strap can stay connected.

| Type this | What happens |
|---|---|
| `demo` | Hold the last real heart rate. If there isn't one yet, it uses 72. |
| `bpm 90` | Set the demo rate. Use a number from 30 to 220. |
| `+` or `-` | Raise or lower that rate by 5. |
| `demo sweep` | Walk through calm, raised, hard, very high, low, then waiting. About 8 seconds each. |
| `a` | Pause or resume the sweep. |
| `n` | Skip to the next step in the sweep. |
| `demo off` | Go back to the live strap. |

## Color ranges

Type `bands` to see the heart-rate numbers for each color. To change one, type the name and two numbers, low then high. For example: `calm 55 94`. The new ranges are remembered.

## Other

| Type this | What happens |
|---|---|
| `?` | Show the command list and what the brooch is doing now. |
| `r` | Restart the board. |
