#pragma once
#include <Arduino.h>

// Sensor pins
const int GPS_RX_PIN = 16;
const int GPS_TX_PIN = 17;
const uint32_t GPS_BAUD = 9600;
const uint32_t GPS_BAUDS[] = {9600, 38400, 4800, 57600, 115200};
const int GPS_NBAUD = 5;
const unsigned long GPS_TRY_MS = 2500;
const int LDR_PIN = 39;
const int MQ_PIN = 36;
const float MQ_DIVIDER = 2.0f;
const int I2C_SDA = 5, I2C_SCL = 15;
const uint8_t INA_ADDR = 0x40;
const float INA_SHUNT_OHM = 0.1f;

const unsigned long GPS_NODATA_MS   = 3000;
const unsigned long MQ_WARMUP_MS    = 60000;
const unsigned long MQ_BASELINE_MS  = 20000;
const float MQ_TRACK_BELOW = 1.25f;
const float MQ_TRACK_ALPHA = 0.00017f;
const float         MQ_ALERT_RATIO  = 1.6f;
const unsigned long MQ_ALERT_HOLD_MS = 3000;
const float BATT_SAG_OHM = 0.25f;
const float BATT_LOW_V   = 6.8f;
const float BATT_CRIT_V  = 6.3f;
const float BATT_EMPTY_V = 6.0f;
const float SAG_GUARD_V  = 6.2f;

struct Telemetry {
  bool gpsSeen; bool gpsFix; bool gpsLocked; uint32_t gpsBaud; bool gpsSwapped; double lat, lon; float speedKmh, courseDeg, altM, hdop; int sats;
  unsigned long gpsFixAgeMs; char utc[24]; uint32_t nmeaOk, nmeaBad;
  bool mqPresent; bool mqWarm; bool mqAlert; float mqAoMv, mqBaseMv, mqRatio; unsigned long mqWarmLeftMs;
  bool inaPresent; float battV, currentMa, powerW; int battPct; bool battLow, battCrit, battEmpty, onBattery;
  float ldrMv; bool ldrPresent;
  float battRestV, battMinV;
};

Telemetry telem;
TaskHandle_t telemTaskHandle = nullptr;
volatile float battFastV = 0;
volatile bool  battOnBattery = false;
SemaphoreHandle_t telemMutex;

static char nmeaBuf[100]; static int nmeaLen = 0;
static unsigned long gpsLastByteMs = 0, gpsLastFixMs = 0, gpsTryStart = 0;
static int gpsTry = 0; static uint32_t gpsOkAtTry = 0;
volatile unsigned long gpsDumpUntil = 0;
volatile int gpsDumpSetting = -1;

static void gpsOpen(int attempt) {
  uint32_t baud = GPS_BAUDS[(attempt / 2) % GPS_NBAUD];
  bool swapped = attempt % 2;
  Serial2.end();
  Serial2.setRxBufferSize(1024);
  Serial2.begin(baud, SERIAL_8N1, swapped ? GPS_TX_PIN : GPS_RX_PIN, swapped ? GPS_RX_PIN : GPS_TX_PIN);
  telem.gpsBaud = baud; telem.gpsSwapped = swapped;
  nmeaLen = 0; gpsTryStart = millis(); gpsOkAtTry = telem.nmeaOk;
}

static double nmeaDeg(const char* v, const char* hemi) {
  if (!v[0]) return NAN;
  double raw = atof(v); int deg = (int)(raw / 100); double minutes = raw - deg * 100;
  double d = deg + minutes / 60.0;
  if (hemi[0] == 'S' || hemi[0] == 'W') d = -d;
  return d;
}

static bool nmeaChecksumOk(const char* s) {
  const char* star = strchr(s, '*'); if (!star) return false;
  uint8_t c = 0; for (const char* p = s; p < star; p++) c ^= (uint8_t)*p;
  return (uint8_t)strtol(star + 1, nullptr, 16) == c;
}

static int nmeaSplit(char* s, char* f[], int maxF) {
  int n = 0; f[n++] = s;
  for (char* p = s; *p && n < maxF; p++) {
    if (*p == ',' || *p == '*') { *p = 0; f[n++] = p + 1; }
  }
  return n;
}

static void nmeaSentence(char* s) {
  if (!nmeaChecksumOk(s)) { telem.nmeaBad++; return; }
  telem.nmeaOk++;
  char* f[24]; int n = nmeaSplit(s, f, 24);
  const char* type = f[0] + 2;
  if (!strcmp(type, "RMC") && n >= 10) {
    bool valid = f[2][0] == 'A';
    if (valid) {
      telem.lat = nmeaDeg(f[3], f[4]); telem.lon = nmeaDeg(f[5], f[6]);
      telem.speedKmh = atof(f[7]) * 1.852f; telem.courseDeg = atof(f[8]);
      gpsLastFixMs = millis();
    }
    if (strlen(f[1]) >= 6 && strlen(f[9]) == 6)
      snprintf(telem.utc, sizeof(telem.utc), "20%.2s-%.2s-%.2sT%.2s:%.2s:%.2sZ", f[9] + 4, f[9] + 2, f[9], f[1], f[1] + 2, f[1] + 4);
  } else if (!strcmp(type, "GGA") && n >= 10) {
    int q = atoi(f[6]);
    telem.sats = atoi(f[7]); telem.hdop = f[8][0] ? atof(f[8]) : 99.9f; telem.altM = atof(f[9]);
    if (q > 0) gpsLastFixMs = millis();
  }
}

void gpsPoll() {
  while (Serial2.available()) {
    char c = (char)Serial2.read(); gpsLastByteMs = millis();
    if (millis() < gpsDumpUntil) Serial.write((c >= 32 && c < 127) || c == '\n' ? c : '~');
    if (c == '$') { nmeaLen = 0; continue; }
    if (c == '\r') continue;
    if (c == '\n') { nmeaBuf[nmeaLen] = 0; if (nmeaLen > 6) nmeaSentence(nmeaBuf); nmeaLen = 0; continue; }
    if (nmeaLen < (int)sizeof(nmeaBuf) - 1) nmeaBuf[nmeaLen++] = c; else nmeaLen = 0;
  }
  if (gpsDumpSetting >= 0) { gpsTry = gpsDumpSetting; gpsDumpSetting = -1; gpsOpen(gpsTry); }
  if (!telem.gpsLocked && millis() >= gpsDumpUntil) {
    if (telem.nmeaOk - gpsOkAtTry >= 3) {
      telem.gpsLocked = true;
      Serial.printf("[gps] locked: %lu baud, %s\n", (unsigned long)telem.gpsBaud,
                    telem.gpsSwapped ? "wires SWAPPED (GPS TX on GPIO 17) — works, no need to rewire" : "GPS TX on GPIO 16");
    } else if (millis() - gpsTryStart >= GPS_TRY_MS) {
      gpsOpen(++gpsTry);
    }
  }
  telem.gpsSeen = gpsLastByteMs && millis() - gpsLastByteMs < GPS_NODATA_MS && telem.gpsLocked;
  telem.gpsFixAgeMs = gpsLastFixMs ? millis() - gpsLastFixMs : 0;
  telem.gpsFix = telem.gpsSeen && gpsLastFixMs && telem.gpsFixAgeMs < 3000;
}

static unsigned long mqBaseStart = 0, mqAboveSince = 0; static double mqBaseSum = 0; static uint32_t mqBaseN = 0;
static float mqEma = -1;

SemaphoreHandle_t adcMutex = nullptr;
static float ldrEma = -1;
void ldrPoll() {
  static unsigned long last = 0;
  if (millis() - last < 200) return;
  if (adcMutex && xSemaphoreTake(adcMutex, 0) != pdTRUE) return;
  float mv = analogReadMilliVolts(LDR_PIN);
  if (adcMutex) xSemaphoreGive(adcMutex);
  last = millis();
  ldrEma = ldrEma < 0 ? mv : ldrEma + 0.2f * (mv - ldrEma);
  telem.ldrMv = ldrEma;
  telem.ldrPresent = ldrEma > 20.0f && ldrEma < 3250.0f;
}

void mqPoll() {
  if (adcMutex && xSemaphoreTake(adcMutex, 0) != pdTRUE) return;
  float pinMv = analogReadMilliVolts(MQ_PIN);
  if (adcMutex) xSemaphoreGive(adcMutex);
  float ao = pinMv * MQ_DIVIDER;
  mqEma = mqEma < 0 ? ao : mqEma + 0.15f * (ao - mqEma);
  telem.mqAoMv = mqEma;
  telem.mqPresent = mqEma > 40.0f;
  unsigned long up = millis();
  telem.mqWarm = up >= MQ_WARMUP_MS;
  telem.mqWarmLeftMs = telem.mqWarm ? 0 : MQ_WARMUP_MS - up;
  if (!telem.mqPresent) { telem.mqAlert = false; telem.mqRatio = 0; return; }
  if (telem.mqWarm && telem.mqBaseMv <= 0) {
    if (!mqBaseStart) mqBaseStart = up;
    mqBaseSum += mqEma; mqBaseN++;
    if (up - mqBaseStart >= MQ_BASELINE_MS) telem.mqBaseMv = mqBaseSum / mqBaseN;
  }
  telem.mqRatio = telem.mqBaseMv > 0 ? mqEma / telem.mqBaseMv : 0;
  if (telem.mqBaseMv > 0 && telem.mqRatio < MQ_TRACK_BELOW && !telem.mqAlert) telem.mqBaseMv += (mqEma - telem.mqBaseMv) * MQ_TRACK_ALPHA;
  bool above = telem.mqBaseMv > 0 && telem.mqRatio >= MQ_ALERT_RATIO;
  if (above) { if (!mqAboveSince) mqAboveSince = up; } else mqAboveSince = 0;
  telem.mqAlert = above && up - mqAboveSince >= MQ_ALERT_HOLD_MS;
}

static inline void i2cDelay() { delayMicroseconds(6); }
// Software I2C for the INA219 (cannot crash the board on a noisy bus)
static inline void sdaRel() { pinMode(I2C_SDA, INPUT_PULLUP); }
static inline void sdaLow() { pinMode(I2C_SDA, OUTPUT); digitalWrite(I2C_SDA, LOW); }
static inline bool sclRel() {
  pinMode(I2C_SCL, INPUT_PULLUP);
  for (int i = 0; i < 200 && !digitalRead(I2C_SCL); i++) delayMicroseconds(5);
  return digitalRead(I2C_SCL);
}
static inline void sclLow() { pinMode(I2C_SCL, OUTPUT); digitalWrite(I2C_SCL, LOW); }
static void i2cRecover() {
  sdaRel();
  for (int i = 0; i < 9 && !digitalRead(I2C_SDA); i++) { sclLow(); i2cDelay(); sclRel(); i2cDelay(); }
  sdaLow(); i2cDelay(); sclRel(); i2cDelay(); sdaRel(); i2cDelay();
}
static bool i2cStart() {
  sdaRel(); if (!sclRel()) return false; i2cDelay();
  if (!digitalRead(I2C_SDA)) { i2cRecover(); if (!digitalRead(I2C_SDA)) return false; }
  sdaLow(); i2cDelay(); sclLow(); i2cDelay(); return true;
}
static void i2cStop() { sdaLow(); i2cDelay(); sclRel(); i2cDelay(); sdaRel(); i2cDelay(); }
static bool i2cWriteByte(uint8_t b) {
  for (int i = 7; i >= 0; i--) {
    if (b & (1 << i)) sdaRel(); else sdaLow();
    i2cDelay(); if (!sclRel()) return false; i2cDelay(); sclLow();
  }
  sdaRel(); i2cDelay(); if (!sclRel()) return false; i2cDelay();
  bool ack = !digitalRead(I2C_SDA); sclLow(); return ack;
}
static uint8_t i2cReadByte(bool ack) {
  uint8_t b = 0; sdaRel();
  for (int i = 7; i >= 0; i--) { i2cDelay(); sclRel(); i2cDelay(); if (digitalRead(I2C_SDA)) b |= 1 << i; sclLow(); }
  if (ack) sdaLow(); else sdaRel();
  i2cDelay(); sclRel(); i2cDelay(); sclLow(); sdaRel(); return b;
}
static bool inaWrite(uint8_t reg, uint16_t v) {
  bool ok = i2cStart() && i2cWriteByte(INA_ADDR << 1) && i2cWriteByte(reg) && i2cWriteByte(v >> 8) && i2cWriteByte(v & 0xFF);
  i2cStop(); return ok;
}
static bool inaRead(uint8_t reg, uint16_t& v) {
  bool ok = i2cStart() && i2cWriteByte(INA_ADDR << 1) && i2cWriteByte(reg);
  i2cStop(); if (!ok) return false;
  if (!(i2cStart() && i2cWriteByte((INA_ADDR << 1) | 1))) { i2cStop(); return false; }
  uint8_t hi = i2cReadByte(true), lo = i2cReadByte(false);
  i2cStop(); v = ((uint16_t)hi << 8) | lo; return true;
}
uint32_t inaErrors = 0;
static int liIon2sPercent(float v) {
  const float cv[] = {3.00, 3.30, 3.50, 3.60, 3.70, 3.80, 3.90, 4.00, 4.10, 4.20};
  const int   pc[] = {0,    3,    10,   20,   35,   50,   65,   80,   90,   100};
  float c = v / 2.0f;
  if (c <= cv[0]) return 0; if (c >= cv[9]) return 100;
  for (int i = 1; i < 10; i++) if (c < cv[i]) return pc[i - 1] + (int)((c - cv[i - 1]) / (cv[i] - cv[i - 1]) * (pc[i] - pc[i - 1]));
  return 100;
}
static unsigned long inaRetryMs = 0;

// Motor battery voltage and current from the INA219
void inaPoll() {
  if (!telem.inaPresent) {
    if (millis() < inaRetryMs) return;
    inaRetryMs = millis() + 5000;
    telem.inaPresent = inaWrite(0x00, 0x3FFF);
    if (!telem.inaPresent) return;
  }
  static unsigned long lastRead = 0; static int fails = 0;
  if (millis() - lastRead < 100) return;
  lastRead = millis();
  uint16_t bus, sh;
  if (!inaRead(0x02, bus) || !inaRead(0x01, sh) || !(bus & 0x02)) {
    inaErrors++;
    if (++fails >= 20) { telem.inaPresent = false; fails = 0; }
    return;
  }
  fails = 0;
  float busV = (bus >> 3) * 0.004f;
  float shuntMv = (int16_t)sh * 0.01f;
  float rawI = shuntMv / INA_SHUNT_OHM;
  float rawV = busV + shuntMv / 1000.0f;
  static float fV = 0, dV = 0, dI = 0, rV = 0, minV = 99; static unsigned long minAt = 0;
  bool onBatt = rawV >= 5.0f;
  static int odd = 0;
  if (fV > 5.0f && fabsf(rawV - fV) > 1.2f && ++odd < 3) { inaErrors++; return; }
  odd = 0;
  if (!onBatt || fV == 0) { fV = dV = rawV; dI = rawI; rV = rawV + rawI / 1000.0f * BATT_SAG_OHM; }
  fV += (rawV - fV) * 0.22f;
  dV += (rawV - dV) * 0.033f;
  dI += (rawI - dI) * 0.033f;
  float restNow = rawV + (rawI > 0 ? rawI : 0) / 1000.0f * BATT_SAG_OHM;
  rV += (restNow - rV) * 0.0033f;
  if (rawV < minV || millis() - minAt > 10000) { minV = rawV; minAt = millis(); }
  battFastV = fV; battOnBattery = onBatt;
  telem.currentMa = dI; telem.battV = dV; telem.battRestV = rV; telem.battMinV = minV;
  telem.powerW = dV * dI / 1000.0f;
  telem.onBattery = onBatt;
  telem.battPct = onBatt ? liIon2sPercent(rV) : 0;
  telem.battLow = onBatt && rV < BATT_LOW_V;
  telem.battCrit = onBatt && rV < BATT_CRIT_V;
  telem.battEmpty = onBatt && rV < BATT_EMPTY_V;
}

void telemetryBegin() {
  telemMutex = xSemaphoreCreateMutex();
  adcMutex = xSemaphoreCreateMutex();
  memset(&telem, 0, sizeof(telem)); telem.lat = telem.lon = NAN; telem.hdop = 99.9f;
  gpsOpen(0);
  sdaRel(); pinMode(I2C_SCL, INPUT_PULLUP); i2cRecover();
}

// GPS, gas, light and battery, read in the background
void telemetryTask(void*) {
  for (;;) {
    if (xSemaphoreTake(telemMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
      gpsPoll(); mqPoll(); ldrPoll(); inaPoll();
      xSemaphoreGive(telemMutex);
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

Telemetry telemetrySnapshot() {
  Telemetry t;
  if (xSemaphoreTake(telemMutex, pdMS_TO_TICKS(30)) == pdTRUE) { t = telem; xSemaphoreGive(telemMutex); }
  else { memset(&t, 0, sizeof(t)); }
  return t;
}

void printTelemetry() {
  Telemetry t = telemetrySnapshot();
  Serial.println("\n---------- v10 TELEMETRY ----------");
  if (!t.gpsSeen) Serial.printf("GPS     : no valid data yet (now trying %lu baud, %s; NMEA ok %lu bad %lu)\n", (unsigned long)t.gpsBaud,
                                t.gpsSwapped ? "TX on 17" : "TX on 16", (unsigned long)t.nmeaOk, (unsigned long)t.nmeaBad);
  else Serial.printf("GPS     : [%lu baud%s] %s  sats %d  hdop %.1f  %.6f, %.6f  %.1f km/h  alt %.0f m  %s  (NMEA ok %lu bad %lu)\n",
                     (unsigned long)t.gpsBaud, t.gpsSwapped ? ", swapped" : "", t.gpsFix ? "FIX" : "searching", t.sats, t.hdop, t.lat, t.lon, t.speedKmh, t.altM, t.utc,
                     (unsigned long)t.nmeaOk, (unsigned long)t.nmeaBad);
  if (!t.mqPresent) Serial.println("MQ-6    : no signal on GPIO 36");
  else Serial.printf("MQ-6    : AO %.0f mV  baseline %.0f mV  ratio %.2f  %s%s\n", t.mqAoMv, t.mqBaseMv, t.mqRatio,
                     t.mqWarm ? "" : "WARMING ", t.mqAlert ? "ALERT" : "");
  Serial.printf("Light   : %.0f mV on G39%s\n", t.ldrMv, t.ldrPresent ? "" : "  (no LDR module?)");
  if (!t.inaPresent) Serial.println("INA219  : not found at 0x40 on SDA 5 / SCL 15");
  else Serial.printf("Battery : %.2f V (resting %.2f V, lowest 10 s %.2f V)  %d %%  %.0f mA  %.2f W  %s\n", t.battV, t.battRestV, t.battMinV,
                     t.battPct, t.currentMa, t.powerW, t.battEmpty ? "EMPTY" : t.battCrit ? "CRITICAL" : t.battLow ? "LOW" : "ok");
  if (telemTaskHandle) Serial.printf("Stack   : telemetry task has %u bytes never used (of 8192)\n", (unsigned)uxTaskGetStackHighWaterMark(telemTaskHandle));
  Serial.println("-----------------------------------");
}
