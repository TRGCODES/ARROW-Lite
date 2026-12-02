# ARROW Lite — User Guide

How to drive the rover and use the dashboard and phone app.
For installation see [SETUP.md](SETUP.md).

---

## Before every run

1. Wheels off the ground for the first test.
2. Electronics switch **ON**, wait about 15 s until the dashboard shows the rover **ONLINE**.
3. Motor switch **ON**. The Power card shows 7.0–8.4 V.
4. Keep a finger near **Space** (E-STOP).

> USB in the ESP32 only when the battery and power bank are **OFF**.

---

## Controls

### Keyboard (dashboard)

| Key | Action |
|---|---|
| `W` / `↑` | Forward |
| `S` / `↓` | Reverse |
| `A` / `←` | Turn left |
| `D` / `→` | Turn right |
| `Shift` (hold) | Boost (full speed) |
| `Space` | **E-STOP** — stop and disarm |

Let go of all keys and the rover stops.

### Game controller

| Input | Action |
|---|---|
| Left stick | Drive |
| Button A / ✕ | Back to MANUAL |
| Button B / ○ | **E-STOP** |

### Joystick

Drag the joystick on the Drive card (or on the phone). Release to stop.

---

## Modes

| Mode | What it does | How to stop |
|---|---|---|
| **MANUAL** | You drive | Let go / E-STOP |
| **AUTO** | Drives forward alone and turns away from obstacles | Press MANUAL or E-STOP |
| **RETURN** | Drives back to HOME along the GPS trail | Press MANUAL or E-STOP |

- **HOME** is set on the Autonomy card with **Set home here** (needs a GPS fix).
- **Stop AUTO when a person is found** — tick it on the Autonomy card.
- **Emergency return** — the rover heads home by itself on low battery or a lost link (both can be turned off).

---

## Dashboard tour

![Dashboard](images/dashboard.png)

| Card | Shows |
|---|---|
| Top bar | Rover state, battery, direct-link delay, cloud link, GPS, gas, AI |
| Camera | Live video with AI boxes, power saver, camera settings |
| Drive | Modes, joystick, max speed, obstacle guard, headlight |
| Proximity | Front / left / right distance (red under 20 cm) |
| Power | Battery voltage, current, power, percentage |
| Hazards & position | Gas level, hazard score, map with trail, HOME and people found |
| Autonomy & safety | HOME, distance home, trail, emergency-return switches |
| Route home | A* / Greedy / Trail plan on a grid (try **Planner demo**) |
| People found | Every person the AI saved, with photo, time and GPS |
| Event log | Everything that happened; **Export mission log** saves a CSV |
| Link | WebSocket and Firebase status, rover IP |

---

## Phone app

1. On the laptop open **http://localhost:8100/phone** and scan the QR code.
2. Turn the phone sideways.
3. Put your thumb anywhere on the left half to drive.
4. Tap the top pills for details; the ☰ menu has all settings.

The phone buzzes when something is close in front.

![Phone app](images/phone_app.png)

---

## Person detection

1. Open the dashboard with the camera on. The AI starts by itself (the top bar shows **AI**).
2. **POWER SAVER** turns the camera and AI off; press it again to turn them back on.
3. Each new person gets a box and is saved once in **People found** with a photo and the rover's GPS.

Photos are saved in `ground_station/detections/`. AI messages go to `ground_station/ai.log`.

---

## Safety features

| Feature | Behaviour |
|---|---|
| Command timeout | Wheels stop 0.9 s after the last command |
| Link lost | Rover disarms after 3 s (or returns home if enabled) |
| Obstacle guard | Blocks forward under 20 cm |
| Low battery | Speed limited below 6.3 V (rest), stops at 6.0 V |
| One driver | Only one dashboard / phone can drive at a time |
| E-STOP latch | After E-STOP, press MANUAL to drive again |

---

## Shutting down

1. E-STOP.
2. Motor switch **OFF**, then electronics switch **OFF**.
3. Windows: double-click `Stop ARROW.bat`. Other OS: `Ctrl+C` in the terminal.
