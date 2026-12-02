# Firmware

| Folder | Board | What it does |
|---|---|---|
| `arrow_rover/` | ESP32 Dev Module | Motors, sensors, safety, AUTO / RETURN, WebSocket + Firebase |
| `arrow_cam/` | AI Thinker ESP32-CAM | Video stream, publishes its IP to Firebase |

## Files in `arrow_rover/`

| File | Contents |
|---|---|
| `arrow_rover.ino` | Pins, motor control, sonars, commands, safety, setup/loop |
| `arrow_autonomy.h` | AUTO (explore + avoid) and RETURN (GPS trail) |
| `arrow_planner.h` | A* and Greedy path planning on a 41 × 41 grid |
| `arrow_telemetry.h` | GPS, INA219, MQ-6, LDR and Firebase telemetry |
| `arrow_ws.h` | WebSocket server on port 81 |
| `arrow_wifi_setup.h` | Saved Wi-Fi networks and the setup hotspot |
| `arrow_types.h` | Shared data types |
| `secrets_example.h` | Template for your `secrets.h` |

## Build

1. Create `secrets.h` in each folder (copy `secrets_example.h`, or run `python tools/configure.py`).
2. Board settings and upload steps: [docs/SETUP.md](../docs/SETUP.md#3-rover-firmware).

Serial Monitor (115200): `g` = sensor and battery report, `W` = open Wi-Fi setup.
