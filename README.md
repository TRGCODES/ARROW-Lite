<div align="center">

# ARROW Lite

**IoT + AI search-and-rescue rover**

Drives into unsafe places, streams live video, finds people with AI, checks gas and battery, and can drive itself or return home.

![ESP32](https://img.shields.io/badge/ESP32-Arduino-00979D?logo=arduino&logoColor=white)
![Python](https://img.shields.io/badge/Python-3.10+-3776AB?logo=python&logoColor=white)
![YOLOv8](https://img.shields.io/badge/AI-YOLOv8%20%2B%20ByteTrack-purple)
![Firebase](https://img.shields.io/badge/Firebase-Realtime%20DB-FFCA28?logo=firebase&logoColor=black)
![License](https://img.shields.io/badge/license-MIT-green)

[**Setup guide**](docs/SETUP.md) · [**User guide**](docs/USER_GUIDE.md) · [**Hardware build**](docs/HARDWARE.md) · [**Wiring**](#wiring)

![Dashboard](docs/images/dashboard.png)

</div>

---

## Contents

[Abstract](#abstract) · [Problem statement](#problem-statement) · [Objectives](#objectives) · [Get started](#get-started) · [Controls](#controls) · [Features](#features) · [Architecture](#system-architecture) · [Components](#components-required) · [Wiring](#wiring) · [How it works](#how-it-works) · [Results](#results) · [Applications](#applications) · [Future scope](#future-scope) · [Limitations](#known-limitations) · [References](#references) · [Team](#team)

## In 30 seconds

| You need | You get |
|---|---|
| ESP32 + ESP32-CAM + TB6612 + 4 TT motors + 3 sonars + GPS + INA219 + MQ-6 | A rover you drive from a laptop or phone |
| A laptop with Python | Live video with person detection, map, gas and battery |
| A free Firebase project | Control and data even when the direct Wi-Fi link drops |

## Abstract

Rescue teams often have to enter a collapsed, smoky or gas-filled space before anyone knows what is inside. **ARROW Lite** is a low-cost ground rover that goes in first. It streams live video, measures distance, gas, light, GPS position and battery state, finds people in the video automatically, and can drive itself back to where it started.

An ESP32 controls the motors and sensors, a separate ESP32-CAM sends video, and a laptop runs **YOLOv8s** person detection with **ByteTrack** tracking. Every command travels over two paths at once — a direct WebSocket link and Firebase Realtime Database — and the rover uses whichever copy arrives first. A safety layer stops the rover when commands stop. **AUTO** mode drives like a simple self-driving car (stop, back up, look both ways, turn to the open side, check, go), and **RETURN** mode plans a route home with **A\*** on a 41 × 41 grid the rover builds as it drives.

In tests, the direct link answered in **22 ms** (95 ms over the cloud alone), every AUTO avoidance turn completed in about **1.5 s**, and the controller kept about **100 kB** of free memory with all services running. Splitting the power — a 5 V power bank for the electronics and a 2S pack for the motors — removed the resets caused by motor load.

---

## Problem statement

> Design, build and test a **low-cost rescue scout rover** that an operator can drive from a laptop or phone, that streams live video and reports distance, gas, light, GPS position and battery state, that **detects people** in its video and logs each one with a photo and location, and that **stops or returns home on its own** when commands stop or the battery runs low — using only hobby-grade components.

### Motivation

Since rescue robots were first used at the World Trade Center in 2001, the lesson has been the same: driving the robot is rarely the hard part — understanding what the camera sees, knowing where the robot is and keeping the link alive are. Research platforms solve this with thermal cameras, lidar and on-board computers that cost far more than a local response team, college lab or training centre can spend. Most low-cost projects stop at a remote-controlled car with a camera. ARROW Lite adds the parts that actually help: reliable control, automatic person finding, a location log, hazard readings and a safe way back.

### What is new

1. Automatic person detection with a **GPS-tagged photo log**, on hobby parts.
2. Every command sent over **two links at once** — the faster copy wins.
3. An **on-board A\* planner** on a grid the rover builds itself.
4. Self-driving obstacle avoidance with turns **timed from real wheel movement**.
5. A **split power design** that keeps motor current away from the controller.

---

## Objectives

| # | Objective | Target | Result |
|---|---|---|---|
| O1 | Remote driving with emergency stop | Round trip < 100 ms; E-STOP in every mode | ✅ 22 ms direct, 95 ms cloud |
| O2 | Live video | ≥ 8 frames/s at 640 × 480 | ✅ about 10 frames/s |
| O3 | Obstacle sensing front and sides | Report within 0.5 s; block forward < 20 cm | ✅ about 0.25 s |
| O4 | Hazard and position telemetry | Gas, light, GPS, battery on dashboard | ✅ (GPS outdoors only) |
| O5 | Automatic person detection | Each person saved once with photo, time, GPS | ✅ |
| O6 | Fail-safe behaviour | Stop on lost commands, disarm after 3 s, low-battery return | ✅ |
| O7 | Route back home | Plan on self-built grid, re-plan on new obstacles | ✅ A* and Greedy |
| O8 | Stable power | No resets from motor load | ✅ split supply |
| O9 | Self-driving avoidance | Every turn completes | ✅ simulation and floor |
| O10 | Phone control | One-screen app, Android + iPhone, no install | ✅ ARROW Pilot |

### Scope

- Indoor and outdoor driving on flat or gently uneven ground (no stairs or heavy rubble).
- 2.4 GHz Wi-Fi (router, phone or laptop hotspot); captive-login networks are not supported.
- Person detection on the laptop with a pre-trained model (no custom training).
- Relative gas indication (MQ-6), not calibrated ppm.
- RETURN needs GPS, so it works outdoors with open sky.

---

## Get started

```text
1. Build      → docs/HARDWARE.md     (wire one block at a time, test each)
2. Firebase   → docs/SETUP.md §2     (create a Realtime Database, paste the rules)
3. Configure  → python tools/configure.py   (writes your private Wi-Fi + Firebase files)
4. Flash      → firmware/arrow_rover and firmware/arrow_cam in Arduino IDE
5. Run        → Windows: install.bat then ARROW.vbs   ·   macOS/Linux: ./ground_station/start.sh
6. Drive      → http://localhost:8100   (phone: http://localhost:8100/phone)
```

## Documentation

| Guide | Read it when you want to |
|---|---|
| [SETUP.md](docs/SETUP.md) | Install the software, create Firebase, flash the boards |
| [HARDWARE.md](docs/HARDWARE.md) | Build and wire the rover step by step |
| [USER_GUIDE.md](docs/USER_GUIDE.md) | Drive, use the modes, dashboard and phone app |
| [firmware/README.md](firmware/README.md) | Find your way around the ESP32 code |
| [ground_station/README.md](ground_station/README.md) | Find your way around the laptop code |

---

## Controls

| Key | Action |
|---|---|
| `W` `A` `S` `D` / arrows | Drive |
| `Shift` | Boost |
| `Space` | **E-STOP** |

Modes: **MANUAL** (you drive) · **AUTO** (explores and avoids) · **RETURN** (drives back home). More in the [User guide](docs/USER_GUIDE.md).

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
│   ├── install.bat         Windows: install Python packages
│   ├── ARROW.vbs           Windows: start
│   ├── Stop ARROW.bat      Windows: stop
│   ├── start.sh            macOS / Linux: start
│   └── web/                Dashboard (index.html) and phone app (app.html)
├── firebase/
│   └── database.rules.json
├── hardware/chassis/       3D-print STL files
├── tools/configure.py      Creates your private config files
└── docs/
    ├── SETUP.md            Software setup
    ├── HARDWARE.md         Build and wiring
    ├── USER_GUIDE.md       How to use it
    └── images/
```

---

## Results

| Measurement | Value |
|---|---|
| Direct WebSocket round trip | 22 ms (dashboard shows 14–17 ms) |
| Cloud-only round trip | 95 ms |
| Lost commands in a session | 0 |
| Camera stream | 640 × 480, about 10 frames/s |
| AI detection rate (laptop CPU) | 1–3 frames/s, shown over the full-speed video |
| New obstacle detected | about 0.25 s |
| Free memory on the ESP32 | about 99–104 kB |
| AUTO avoidance time | about 1.5 s per obstacle |
| Motor pack reading (charged 2S) | 8.51 V |
| 5 V rail from power bank | 5.16 V |

**AUTO mode in simulation** (rover's real code, 180 s per run):

| Room | Old version (v14.0) | Final version (v14.2) |
|---|---|---|
| Empty | 0 of 37 turns moved | 18 of 18, 1.52 s each |
| 2 obstacles | 0 of 38 | 24 of 24, 1.57 s each |
| 4 obstacles | 0 of 38 | 35 of 35, 1.41 s each |

**Planner benchmark** (2,000 random maps): A* keeps routes on ground the rover has already driven; Greedy expands 6–16× fewer cells. A* is the default, Greedy is a dashboard switch.

![Planner benchmark](docs/images/planner.png)

---

## Applications

- First look inside collapsed or fire-damaged buildings before rescuers enter.
- Gas-leak checks in industrial sites, basements and tunnels.
- Search for people in dark or smoky rooms (camera + headlight).
- Training platform for rescue teams, robotics clubs and college labs.
- Low-cost base for research on detection, navigation and IoT links.

## Future scope

- Measure detection accuracy on a labelled rescue dataset; compare YOLOv8n, YOLOv8s and a thermal model.
- Add a thermal sensor (e.g. AMG8833) to find people in smoke and darkness.
- Wheel encoders + IMU fused with GPS so RETURN works indoors.
- Run a small detector on the rover so it keeps searching without the link.
- Move from breadboards to a PCB; add a rear sonar.

---

## Chassis

![Chassis](docs/images/chassis_top.png)

Open-top 4WD base in two halves plus small parts (motor mounts, antenna tray). Printed in ABS. Files are in `hardware/chassis/`.

---

## Known limitations

- GPS needs open sky; indoors it stays on "searching" and RETURN is not available.
- Person detection runs on the laptop, so nothing is detected while the link is down.
- Detection accuracy has not yet been measured on a labelled rescue dataset.
- MQ-6 gas reading is relative, not calibrated in ppm.
- AUTO turns are timed (no compass or wheel encoders); no rear sensor, so reversing is short and blind.
- Firebase rules are open for demos — add authentication before real use.
- Wi-Fi with a login page will not work; use a laptop or phone hotspot (2.4 GHz).

## References

1. R. R. Murphy, *Disaster Robotics*. MIT Press, 2014.
2. J. Casper and R. R. Murphy, "Human–robot interactions during the robot-assisted urban search and rescue response at the World Trade Center," *IEEE Trans. SMC-B*, vol. 33, no. 3, pp. 367–385, 2003.
3. J. Delmerico *et al.*, "The current state and future outlook of rescue robotics," *J. Field Robotics*, vol. 36, no. 7, pp. 1171–1191, 2019.
4. C. Cruz Ulloa *et al.*, "Autonomous thermal vision robotic system for victims recognition in search and rescue missions," *Sensors*, vol. 21, no. 21, 2021.
5. B. Valarmathi *et al.*, "Human detection and action recognition for search and rescue in disasters using YOLOv3," *J. Electr. Comput. Eng.*, 2023.
6. J. Redmon *et al.*, "You only look once: Unified, real-time object detection," *CVPR*, 2016.
7. G. Jocher, A. Chaurasia and J. Qiu, "Ultralytics YOLOv8," 2023. https://github.com/ultralytics/ultralytics
8. Y. Zhang *et al.*, "ByteTrack: Multi-object tracking by associating every detection box," *ECCV*, 2022.

## Team

RV University — B.Tech CSE, Internet of Things project

| Name | USN |
|---|---|
| Rishabh Gotawat | 1RUA25CSE0381 |
| Shreyas M Gautham | 1RUA25CSE0440 |
| Rohit Kumar Golla | 1RUA25CSE0388 |
| Sai Aarav N Shetty | 1RUA25CSE0406 |

**Guide:** Prof. Shilpa A Hiremath

## Contributing

Found a bug? Open an [issue](../../issues/new/choose). Pull requests are welcome.

## License

MIT — see [LICENSE](LICENSE).
