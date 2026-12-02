# ARROW Lite — Hardware Build

Build one block at a time and test it before moving on. The full pin map is in the [README](../README.md#wiring).

![Wiring](images/wiring.png)

---

## Tools

Soldering iron, multimeter, wire stripper, jumper wires, mini breadboards, hot glue or double-sided tape.

## Golden rules

- One **common ground** for everything (power bank −, 2S −, ESP32 GND, every module GND).
- Motors run from the **2S pack only**, never from the 5 V rail.
- Battery and power bank **OFF** before plugging USB into the ESP32.
- ESP32 inputs are 3.3 V: put a **10 kΩ in series** on each HC-SR04 ECHO and on MQ-6 AO.

---

## Build order

### 1. Chassis

Print the parts in `hardware/chassis/` (ABS or PLA, 20–30 % infill). Glue the two base halves, fit the 4 TT motors and wheels.

![Chassis](images/chassis_top.png)

### 2. Power

![Power](images/power.png)

1. Power bank → USB breakout → 2 A fuse → electronics switch → 5 V rail.
2. 470 µF + 100 nF across the 5 V rail.
3. 2S pack → motor switch → INA219 VIN+; INA219 VIN− → TB6612 VM; 470 µF across VM.

**Test:** switch on, multimeter on the 5 V rail → 5.0–5.2 V. Motor side → 7.0–8.4 V.

### 3. ESP32

Plug the ESP32 into the 5 V rail (5V pin) and GND. 3V3 pin → 3.3 V rail.

**Test:** flash `firmware/arrow_rover`, open the dashboard → rover **ONLINE**.

### 4. Motor driver + motors

| TB6612 | Connect to |
|---|---|
| PWMA / AIN1 / AIN2 | G25 / G32 / G33 |
| PWMB / BIN1 / BIN2 | G13 / G19 / G18 |
| STBY | G23 (+10 kΩ to GND) |
| VCC | 3.3 V |
| VM | INA219 VIN− |
| A01 / A02 | Left motors (in parallel) |
| B01 / B02 | Right motors (in parallel) |

Add a 100 nF capacitor across each motor.

**Test:** wheels up, drive with W/A/S/D. Wrong direction → swap that motor's two wires or flip `LEFT_INVERT` / `RIGHT_INVERT`.

### 5. Battery sensor (INA219)

SDA → G5, SCL → G15, VCC → 3.3 V, GND → GND.

**Test:** Power card shows the 2S voltage.

### 6. Ultrasonic sensors

| Sensor | TRIG | ECHO (via 10 kΩ) |
|---|---|---|
| Front | G26 | G34 |
| Left | G27 | G35 |
| Right | G14 | G4 |

VCC → 5 V. **Test:** Proximity card changes when you move your hand.

### 7. GPS

NEO-6M TX → G16, RX → G17, VCC → 3.3 V.

**Test:** top bar GPS shows satellites (outdoors, a few minutes for the first fix).

### 8. Gas sensor (MQ-6)

AO → 10 kΩ → G36, VCC → 5 V. **Test:** Gas reading appears after the 60 s warm-up.

### 9. Light sensor (LDR)

AO → G39, VCC → **3.3 V only**. **Test:** cover it — headlight turns on in Auto.

### 10. Headlight

G2 → IRLZ44N gate (10 kΩ gate to GND). 5 V → 1N4007 diode → LED strip +; LED strip − → drain; source → GND. Keep brightness at 60 % or less.

**Test:** Headlights **On** on the Drive card.

### 11. Camera (ESP32-CAM)

5 V and GND from the 5 V rail. Flash `firmware/arrow_cam` with a USB programmer first.

**Test:** live video on the Camera card.

---

## Final test

1. Wheels up: drive all directions, E-STOP with Space.
2. Wave a hand in front: forward is blocked under 20 cm.
3. On the floor: try **AUTO** in an open room.
4. Outdoors: set HOME, drive away, press **RETURN**.

![Breadboard](images/breadboard.png)
