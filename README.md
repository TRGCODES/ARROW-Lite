# ARROW Lite — IoT + AI Rescue Rover

**ARROW Lite** is a low-cost search-and-rescue rover. It drives into places that are unsafe for people, streams live video, finds people with AI, checks gas levels and battery, and can drive by itself or return home.

Built with two ESP32 boards, a laptop ground station, a web dashboard and a phone app.

![Dashboard](docs/images/dashboard.png)

---

## Features

| Feature | How |
|---|---|
| Manual drive | Dashboard joystick, keyboard (W/A/S/D), game controller or phone app |
| Live video | ESP32-CAM MJPEG stream |
| Person detection | YOLOv8s + ByteTrack on the laptop; each new person saved with photo + GPS |
| Obstacle avoidance | 3 × HC-SR04 (front, left, right); forward guard stops under 20 cm |
| AUTO mode | Explores alone: stop → back up → look → turn to the open side |
| RETURN mode | Drives back to HOME on the GPS trail, A* path planning around blocked cells |
| Emergency return | On low battery or lost link |
| Gas monitoring | MQ-6 with warm-up, baseline tracking and a 0–100 hazard score |
| Battery | INA219 voltage/current, low-battery speed limit and cut-off |
| Headlight | Off / On / Auto (LDR) with brightness |
| Fail-safe | Wheels stop after 0.9 s without commands, disarm after 3 s |
| Two links | Fast direct WebSocket + Firebase cloud backup, used in parallel |
| Wi-Fi setup | No re-flashing: setup hotspot + web page, remembers 6 networks |

## Screenshots

| Dashboard — live camera with AI | Phone app (ARROW Pilot) |
|---|---|
| ![Camera with AI](docs/images/dashboard_camera_ai.png) | ![Phone app](docs/images/phone_app.png) |

## System architecture

![Architecture](docs/images/architecture.png)

- **Rover ESP32** — motors, sonars, GPS, gas, light, battery, autonomy. Talks over WebSocket (port 81) and Firebase.
- **ESP32-CAM** — video stream; publishes its IP to Firebase so the laptop can find it.
- **Laptop ground station** — Python server (port 8100) serving the dashboard and phone app, plus the AI detector (port 8101).
- **Firebase Realtime Database** — cloud link for commands, status, telemetry and detections.

---

## Components required

| # | Part | Qty | Notes |
|---|---|---|---|
| 1 | ESP32 DevKit (38-pin, WROOM-32) | 1 | Main controller |
| 2 | ESP32-CAM (AI-Thinker) + USB programmer | 1 | OV2640 / OV3660 camera |
| 3 | TB6612FNG motor driver | 1 | Drives both sides |
| 4 | TT gear motors + wheels | 4 | Skid-steer (2 per side) |
| 5 | HC-SR04 ultrasonic sensor | 3 | Front, left, right |
| 6 | NEO-6M GPS + antenna | 1 | UART |
| 7 | INA219 current/voltage sensor | 1 | I²C, address 0x40 |
| 8 | MQ-6 gas sensor module | 1 | Analog out |
| 9 | LDR module | 1 | Analog out |
| 10 | IRLZ44N MOSFET + LED strip | 1 | Headlight |
| 11 | 2S 7.4 V Li-ion pack | 1 | Motors only |
| 12 | 5 V 2 A power bank + USB breakout | 1 | Electronics only |
| 13 | 2 A fuse + 2 switches | 1 + 2 | Electronics and motor switches |
| 14 | 10 kΩ resistors | 6 | Echo/MQ-6 series, gate and STBY pull-downs |
| 15 | 470 µF + 100 nF capacitors | 3 + 5 | Rail and motor decoupling |
| 16 | Mini breadboards + jumper wires | — | |
| 17 | 3D-printed chassis | 1 | STL files in `hardware/chassis` |

---

## Wiring

![Wiring](docs/images/wiring.png)

### ESP32 pin map

| Module | Module pin | ESP32 pin | Note |
|---|---|---|---|
| Front sonar | TRIG / ECHO | G26 / G34 | 10 kΩ in series on ECHO |
| Left sonar | TRIG / ECHO | G27 / G35 | 10 kΩ in series on ECHO |
| Right sonar | TRIG / ECHO | G14 / G4 | 10 kΩ in series on ECHO |
| TB6612FNG | PWMA / AIN1 / AIN2 | G25 / G32 / G33 | Left motors (A01, A02) |
| TB6612FNG | PWMB / BIN1 / BIN2 | G13 / G19 / G18 | Right motors (B01, B02) |
| TB6612FNG | STBY | G23 | 10 kΩ to GND |
| INA219 | SDA / SCL | G5 / G15 | VCC 3.3 V |
| NEO-6M GPS | TX / RX | G16 / G17 | 9600 baud, VCC 3.3 V |
| MQ-6 | AO | G36 (VP) | 10 kΩ in series, VCC 5 V |
| LDR | AO | G39 (VN) | VCC 3.3 V only |
| Headlight | IRLZ44N gate | G2 | 10 kΩ gate to GND |

> If one side drives backwards, flip `LEFT_INVERT` or `RIGHT_INVERT` in `arrow_rover.ino`.

### Power

![Power](docs/images/power.png)

- **Electronics:** power bank 5 V → 2 A fuse → switch → 5 V rail (ESP32 5V pin, ESP32-CAM, sonars, MQ-6, headlight).
- **3.3 V rail:** from the ESP32 3V3 pin (TB6612 VCC, INA219, GPS, LDR).
- **Motors:** 2S pack → switch → INA219 VIN+ → VIN− → TB6612 VM (+470 µF).
- **One common ground** for everything.

> ⚠️ Turn the battery and power bank **off** before plugging USB into the ESP32.

### Breadboard layout

![Breadboard](docs/images/breadboard.png)

---

## How it works

**Control loop.** The dashboard sends a command on every joystick change (up to 25 per second) and a heartbeat every 150 ms while moving, over WebSocket and Firebase. The rover uses the newest copy, so if one link drops the other keeps it driving. Only one dashboard can drive at a time (owner lock).

**AUTO mode.** The rover cruises forward. When something is closer than the stop distance it stops, backs up, looks at both sides, turns about 70° to the side with more room and checks again. Turns are timed from real wheel movement.

![Auto mode](docs/images/auto.png)

**RETURN mode.** The rover saves GPS points (a trail) while driving. RETURN follows the trail home. Blocked cells are marked on a 41 × 41 grid and A* finds a way around.

![Planner](docs/images/planner.png)

**AI detection.** The laptop reads the camera stream, runs YOLOv8s with ByteTrack, counts each person once, and saves a photo with the rover's GPS position.

![AI pipeline](docs/images/ai.png)

**State machine.**

![States](docs/images/states.png)

---

## Repository layout

```
ARROW-Lite/
├── firmware/
│   ├── arrow_rover/        Rover ESP32 (Arduino sketch)
│   └── arrow_cam/          ESP32-CAM (Arduino sketch)
├── ground_station/
│   ├── arrow_server.py     Dashboard server (port 8100)
│   ├── arrow_person_detect.py   YOLOv8 + ByteTrack detector (port 8101)
│   ├── ARROW.vbs           Windows one-click start
│   ├── Stop ARROW.bat      Windows stop
│   └── web/                Dashboard (index.html) and phone app (app.html)
├── firebase/
│   └── database.rules.json
├── hardware/chassis/       3D-print STL files
└── docs/
    ├── SETUP.md            Full setup guide
    └── images/
```

---

## Quick start

Full step-by-step guide: **[docs/SETUP.md](docs/SETUP.md)**

1. Create a Firebase Realtime Database and paste the rules from `firebase/database.rules.json`.
2. Copy `secrets_example.h` → `secrets.h` in both firmware folders and fill in Wi-Fi + Firebase host.
3. Copy `ground_station/web/firebase-config.example.js` → `firebase-config.js` and paste your Firebase web config.
4. Flash `firmware/arrow_rover` (ESP32 Dev Module) and `firmware/arrow_cam` (AI Thinker ESP32-CAM).
5. `pip install -r ground_station/requirements.txt`
6. `python ground_station/arrow_server.py` → open **http://localhost:8100**
7. Phone app: open **http://localhost:8100/phone** and scan the QR code (phone on the same Wi-Fi).

---

## Chassis

![Chassis](docs/images/chassis_top.png)

Open-top 4WD base in two halves plus small parts (motor mounts, antenna tray). Printed in ABS. Files are in `hardware/chassis/`.

---

## Limitations

- GPS needs open sky; indoors it stays on "searching" and RETURN is not available.
- Person detection runs on the laptop, so the camera must be on the same network.
- Firebase rules are open for demos — add authentication before real use.
- College Wi-Fi with a login page will not work; use a laptop or phone hotspot (2.4 GHz).

## Team

RV University — B.Tech CSE, Internet of Things project

| Name | USN |
|---|---|
| Rishabh Gotawat | 1RUA25CSE0381 |
| Shreyas M Gautham | 1RUA25CSE0440 |
| Rohit Kumar Golla | 1RUA25CSE0388 |
| Sai Aarav N Shetty | 1RUA25CSE0406 |

**Guide:** Prof. Shilpa A Hiremath

## License

MIT — see [LICENSE](LICENSE).
