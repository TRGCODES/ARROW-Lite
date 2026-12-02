# ARROW Lite — Setup Guide

Follow these steps in order. Total time: about 1 hour.

1. [Prerequisites](#1-prerequisites)
2. [Firebase Realtime Database](#2-firebase-realtime-database)
3. [Rover firmware](#3-rover-firmware)
4. [Camera firmware](#4-camera-firmware)
5. [Ground station (laptop)](#5-ground-station-laptop)
6. [Wi-Fi setup without re-flashing](#6-wi-fi-setup-without-re-flashing)
7. [First test](#7-first-test)
8. [Troubleshooting](#8-troubleshooting)

---

## 1. Prerequisites

### Software

| Tool | Version | Get it |
|---|---|---|
| Arduino IDE | 2.x | https://www.arduino.cc/en/software |
| ESP32 board package (Espressif) | 2.x or 3.x | Arduino IDE → Boards Manager → search **esp32** → install *esp32 by Espressif Systems* |
| ArduinoJson library | 7.x | Arduino IDE → Library Manager → search **ArduinoJson** (by Benoit Blanchon) |
| Python | 3.10 or newer | https://www.python.org (on Windows tick **Add Python to PATH**) |
| Google account | — | For Firebase (free Spark plan is enough) |
| USB driver | CP210x or CH340 | Needed if the ESP32 does not show up as a COM port |

Tested with Arduino IDE 2.3.10. No other Arduino libraries are needed. Wi-Fi, WebServer, mDNS, OTA and the camera driver come with the ESP32 board package.

### Hardware

See the components list and wiring in the [README](../README.md#components-required). You also need:

- A USB cable for the ESP32 and a USB-to-serial programmer (or ESP32-CAM-MB board) for the ESP32-CAM.
- A 2.4 GHz Wi-Fi network (ESP32 cannot use 5 GHz). A phone or laptop hotspot works.

---

## 2. Firebase Realtime Database

The rover, camera, dashboard and AI share data through Firebase.

### 2.1 Create the project

1. Go to https://console.firebase.google.com and click **Create a project**.
2. Give it a name (for example `arrow-rover`). Google Analytics is not needed.
3. Click **Create project** and wait.

### 2.2 Create the database

1. Left menu → **Build → Realtime Database** → **Create Database**.
2. Pick a location close to you (for example *Singapore (asia-southeast1)* in India).
3. Choose **Start in locked mode** → **Enable**.
4. At the top of the Data tab you will see the database URL, like:
   ```
   https://arrow-rover-default-rtdb.asia-southeast1.firebasedatabase.app/
   ```
   The **host** is the same text without `https://` and the last `/`:
   ```
   arrow-rover-default-rtdb.asia-southeast1.firebasedatabase.app
   ```

### 2.3 Paste the rules

1. Open the **Rules** tab.
2. Delete everything and paste the contents of [`firebase/database.rules.json`](../firebase/database.rules.json).
3. Click **Publish**.

These rules allow reading and writing under `/rover` and check that drive commands are valid.

> ⚠️ The rules have no login, so anyone who knows your database URL can read and write `/rover`. This is fine for a class demo. For real use, add Firebase Authentication and change `true` to `auth != null`.

The database uses these paths:

| Path | Written by | Contains |
|---|---|---|
| `/rover/command` | Dashboard, phone app | Mode, left/right motor, E-stop |
| `/rover/status` | Rover | Armed, mode, IP, Wi-Fi, faults |
| `/rover/telemetry` | Rover | Sonars, GPS, gas, battery, light |
| `/rover/camera` | ESP32-CAM | Camera IP and stream URL |
| `/rover/ai` | AI detector | People count, FPS |
| `/rover/detections` | AI detector | Saved sightings with GPS |

### 2.4 Register the web app (for the dashboard)

> **Shortcut:** after step 2 below, run `python tools/configure.py`. It asks for your Wi-Fi and the Firebase block and writes all three private files (`secrets.h` × 2 and `firebase-config.js`). Then go to [section 3](#3-rover-firmware) and start at its step 3.


1. Project overview → click the **`</>` (Web)** icon → give it a nickname → **Register app**. Hosting is not needed.
2. Firebase shows a `firebaseConfig = { ... }` block. Keep this page open.
3. In the repo, copy:
   ```
   ground_station/web/firebase-config.example.js  →  ground_station/web/firebase-config.js
   ```
4. Paste your values into `firebase-config.js`. Make sure `databaseURL` is filled.

`firebase-config.js` is in `.gitignore`, so it will not be pushed to GitHub.

---

## 3. Rover firmware

1. Copy `firmware/arrow_rover/secrets_example.h` → `firmware/arrow_rover/secrets.h`.
2. Edit `secrets.h`:
   ```c
   #define WIFI_SSID          "your-wifi-name"
   #define WIFI_PASSWORD      "your-wifi-password"
   #define FIREBASE_HOST      "arrow-rover-default-rtdb.asia-southeast1.firebasedatabase.app"
   #define SETUP_AP_PASSWORD  "arrow1234"
   ```
   `SETUP_AP_PASSWORD` is the password of the rover's own setup hotspot (at least 8 characters).
3. Open `firmware/arrow_rover/arrow_rover.ino` in Arduino IDE. All the `.h` files open as tabs.
4. **Tools** menu:

   | Setting | Value |
   |---|---|
   | Board | ESP32 Dev Module |
   | Partition Scheme | Huge APP (3MB No OTA/1MB SPIFFS) |
   | Upload Speed | 921600 (use 115200 if upload fails) |
   | Port | Your ESP32 COM port |

5. **Turn the battery and power bank OFF**, plug in USB, click **Upload**.
   The sketch uses about 1.21 MB, so the default 1.2 MB partition is too tight (92 %); use Huge APP.
6. Open Serial Monitor at **115200 baud**. You should see the Wi-Fi connect and the IP address.

Useful Serial Monitor keys: `g` prints sensors and battery, `W` opens Wi-Fi setup.

---

## 4. Camera firmware

1. Copy `firmware/arrow_cam/secrets_example.h` → `firmware/arrow_cam/secrets.h` and fill it in. Use the **same** Wi-Fi and Firebase host as the rover. Choose any `OTA_PASSWORD`.
2. Open `firmware/arrow_cam/arrow_cam.ino`.
3. **Tools** menu:

   | Setting | Value |
   |---|---|
   | Board | AI Thinker ESP32-CAM |
   | Partition Scheme | Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS) |
   | Port | Programmer COM port |

4. Upload. On a plain programmer, hold IO0 to GND while pressing reset to enter flash mode, then remove it and reset after upload.
5. Later uploads can be done over Wi-Fi: the board shows up as network port **arrow-cam**.

The camera stream is at `http://<camera-ip>:81/stream`.

---

## 5. Ground station (laptop)

### 5.1 Install Python packages

**Windows:** double-click `ground_station/install.bat`.

**Any OS:**
```bash
cd ground_station
pip install -r requirements.txt
```

The first AI run downloads the YOLOv8s model (`yolov8s.pt`, about 22 MB) automatically, so it needs internet once.

### 5.2 Start

**Windows:** double-click `ground_station/ARROW.vbs`. It starts the server in the background and opens the dashboard and the phone QR page. Stop it with `Stop ARROW.bat`.

**macOS / Linux:** `./ground_station/start.sh`

**Any OS:**
```bash
python ground_station/arrow_server.py
```
Then open **http://localhost:8100**.

The server finds the rover and camera on its own (through Firebase, then a LAN scan). The AI starts from the dashboard's Camera card.

### 5.3 Phone app

1. Phone and laptop on the same Wi-Fi.
2. Open **http://localhost:8100/phone** on the laptop and scan the QR code.
3. The app opens at `http://<laptop-ip>:8100/app`. Turn the phone sideways.

If the phone says *site can't be reached*: allow Python through Windows Firewall (Private networks), or use a hotspot — some college networks block devices from talking to each other.

### 5.4 Optional settings

| Setting | How |
|---|---|
| Firebase URL for Python | Set env var `ARROW_FIREBASE_URL`, otherwise it is read from `web/firebase-config.js` |
| Faster AI on a weak laptop | `python arrow_person_detect.py --model yolov8n.pt` |
| 2–3× faster AI on Intel laptops | `pip install openvino` (model is converted once on first run) |

---

## 6. Wi-Fi setup without re-flashing

Both boards remember up to 6 networks.

1. If a board cannot find a known network, it opens its own hotspot:
   - Rover: **ARROW-Rover-Setup**
   - Camera: **ARROW-Cam-Setup**
   - Password: the `SETUP_AP_PASSWORD` you set (default `arrow1234`).
2. Join it with your phone. A page opens (or go to http://192.168.4.1).
3. Pick your Wi-Fi, type the password, tap **Save & connect**.
4. Do the same on the other board. Rover and camera must be on the **same** Wi-Fi.

To change Wi-Fi later: press the board's reset button **twice within 4 seconds**.

Wi-Fi with a login page (college Sophos/captive portal) will not work. Connect the laptop to it, then turn on the laptop's **Mobile hotspot** (2.4 GHz) and put the rover and camera on that.

Without internet the boards can be reached as `arrow-rover.local` and `arrow-cam.local`.

---

## 7. First test

Do this with the **wheels off the ground**.

1. Electronics switch ON (motor switch OFF). Dashboard shows the rover **ONLINE** within about 15 s.
2. Check the top bar: Direct link in ms, Cloud LIVE, Gas warming up.
3. Proximity card: move your hand in front of each sonar — the reading changes.
4. Motor switch ON. Battery card shows 7.0–8.4 V.
5. Drive with W/A/S/D. Both sides should spin the right way.
6. Camera card: video shows. Start AI — a box appears around a person.
7. Press **Space** (E-STOP). Wheels stop at once.
8. Put it on the floor and try **AUTO**.

---

## 8. Troubleshooting

| Problem | Fix |
|---|---|
| `secrets.h: No such file` | Copy `secrets_example.h` to `secrets.h` in that sketch folder |
| ESP32 not on any COM port | Install CP210x/CH340 driver; try another USB cable (some are charge-only) |
| Upload fails "Failed to connect" | Hold BOOT while upload starts; lower upload speed |
| Dashboard says CLOUD OFF | `web/firebase-config.js` is missing or `databaseURL` is empty |
| Firebase writes fail (401/permission denied) | Rules not published, or wrong host in `secrets.h` |
| One side of wheels runs backwards | Flip `LEFT_INVERT` / `RIGHT_INVERT` in `arrow_rover.ino` |
| Rover resets when motors start | Motors must run from the 2S pack, not the 5 V rail; check common GND and the 470 µF capacitor |
| Battery voltage drops while driving | Normal under load (voltage sag); check the pack at rest |
| GPS always "searching" | Go outside with open sky; first fix can take several minutes |
| INA219 shows nothing | Check SDA → G5, SCL → G15, and 3.3 V on VCC |
| Camera not found | Camera must be on the same Wi-Fi as the laptop; check `/rover/camera` in Firebase |
| AI says missing library | `pip install -r requirements.txt` |
