#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include "secrets.h"
#include "arrow_wifi_setup.h"
#include <ESPmDNS.h>
#include "arrow_types.h"
#include "arrow_telemetry.h"
#include "arrow_ws.h"
#include "arrow_planner.h"
#include <Preferences.h>
#include "esp_system.h"
#include "esp_wifi.h"
#if __has_include("esp_core_dump.h")
#include "esp_core_dump.h"
#endif
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "driver/gpio.h"

// Firebase paths
const char* COMMAND_PATH  = "/rover/command.json";
const char* STATUS_PATH   = "/rover/status.json?print=silent";
const char* FW_VERSION    = "v14.4";
const char* TELEMETRY_PATH = "/rover/telemetry.json?print=silent";
const unsigned long TELEMETRY_EVERY_MS = 1000;
const unsigned long TELEMETRY_IDLE_MS  = 2000;

// Safety timings: stop the wheels, then disarm when commands stop
const unsigned long CMD_HOLD_MS         = 900;
const unsigned long LINK_DEAD_MS        = 3000;
const unsigned long OWNER_TIMEOUT_MS    = 3000;
const unsigned long STATUS_MIN_GAP_MS   = 300;
const unsigned long STATUS_HEARTBEAT_MS = 2000;
const int           MOTOR_LIMIT         = 100;

struct SonarPins { const char* name; int trig; int echo; };
// Ultrasonic sensors: name, TRIG pin, ECHO pin
const SonarPins SONAR[3] = { {"FRONT", 26, 34}, {"LEFT", 27, 35}, {"RIGHT", 14, 4} };
const unsigned long ECHO_FAR_US = 17500;
const float SOUND_CM_PER_US = 0.0349;
const float SONAR_MIN_CM = 2.0, SONAR_FAR_CM = 300.0;
const float OBSTACLE_STOP_CM = 20.0, OBSTACLE_CLEAR_CM = 25.0;
const unsigned long SONAR_STALE_MS = 500;
const unsigned long SONAR_SLOT_MS = 60;
const int SONAR_WIN = 3;
const int SONAR_ORDER[4] = {0, 1, 0, 2};
const float DIST_UNKNOWN = -1, DIST_FAR = -2;

// Headlight (IRLZ44N gate)
const int PIN_LIGHT = 2;
const int LIGHT_FREQ = 1000, LIGHT_BITS = 8;
int lightPct = 0;
int lightOutPct = -1;
const int LIGHT_LOWBATT_MAX = 30;

// TB6612FNG motor driver pins
const int PIN_PWMA = 25, PIN_AIN1 = 33, PIN_AIN2 = 32;
const int PIN_PWMB = 13, PIN_BIN1 = 18, PIN_BIN2 = 19;
const int PIN_STBY = 23;
const bool LEFT_INVERT = true, RIGHT_INVERT = false;
const int  PWM_FREQ = 20000, PWM_BITS = 8;
const int  MAX_DUTY_PCT  = 70;
const int  MIN_START_PCT = 48;
const int  DEADBAND_PCT  = 5;
float sagCapPct = 100;
bool  battLimit = false;
uint32_t sagEvents = 0;
const float RAMP_PCT_PER_S = 110;

WiFiClientSecure streamClient;
volatile bool streamReady = false;
volatile bool cloudPaused = false;
unsigned long lastReconnect = 0, lastActivity = 0;
bool wifiWasUp = true;
volatile uint32_t wifiDrops = 0; volatile int wifiLastReason = 0;
unsigned long wifiDownSince = 0;
String eventType, eventData;
JsonDocument currentCommand;

enum SeqClass { SEQ_BASELINE, SEQ_NEXT, SEQ_SAME, SEQ_GAP, SEQ_OLDER, SEQ_MISSING, SEQ_CLASS_COUNT };
const char* SEQ_NAMES[SEQ_CLASS_COUNT] = { "BASELINE", "NEXT", "SAME", "GAP", "OLDER", "NO-SEQ" };
String   lastSessionId = "";
uint32_t lastSeq = 0;
bool     forceBaseline = true, reconnectPending = false;
bool     storedSnapshot = false;
uint32_t classCount[SEQ_CLASS_COUNT] = {0};
uint32_t eventsTotal = 0, skippedTotal = 0, streamConnects = 0;
bool verbose = false;
enum Via { VIA_FIREBASE, VIA_WS };
Via cmdVia = VIA_FIREBASE;
uint32_t rxFb = 0, rxWs = 0, rxDup = 0, holdEvents = 0;
bool holding = false;
bool guardOn = true;
bool erActive = false; char erWhy[16] = ""; unsigned long erSince = 0;
bool rtlOnLinkLoss = false;
bool returnOnLowBatt = true;
const unsigned long ER_MAX_MS = 15UL * 60UL * 1000UL;
const char* resetReasonText = "?";
uint32_t bootsTotal = 0, brownoutsTotal = 0;
char crashInfo[200] = "";

enum Reason { R_NONE, R_BOOT, R_INVALID, R_ESTOP, R_TIMEOUT, R_LINK_LOST, R_NEW_OWNER, R_LOW_BATT, R_HOME, R_COUNT };
void readCrashRecord(bool print);
const char* REASON_NAMES[R_COUNT] = { "NONE", "BOOT", "INVALID", "ESTOP", "TIMEOUT", "LINK_LOST", "NEW_OWNER", "LOW_BATT", "HOME" };

bool     armed = false;
bool     estopLatched = false;
Reason   stopReason = R_BOOT;
int      appliedL = 0, appliedR = 0;
char     owner[40] = "";
uint32_t ownerSeq = 0;
unsigned long ownerLastMs = 0, lastCmdMs = 0;
char     activeMode[12] = "MANUAL";
char     estopBy[40] = "";
bool     holdNoticePrinted = false;

volatile float sonarCm[3] = {DIST_UNKNOWN, DIST_UNKNOWN, DIST_UNKNOWN};
volatile unsigned long sonarAt[3] = {0, 0, 0};
volatile int sonarQuality[3] = {0, 0, 0};
volatile float sonarRawDbg[3] = {0, 0, 0};
volatile unsigned long sonarRawAt[3] = {0, 0, 0};
volatile uint32_t sonarCount[3] = {0, 0, 0};
volatile uint32_t crossTalkRejects = 0;
int  requestedL = 0, requestedR = 0;
bool obstacleBlock = false;
uint32_t obstacleBlocks = 0;
bool printDistances = false, printRaw = false;

int pwmChannelA = 0, pwmChannelB = 1;
float outDutyL = 0, outDutyR = 0;
bool motorKick = false;
bool  driverEnabled = false;
uint32_t tripCount[R_COUNT] = {0};
uint32_t rejectNotOwner = 0, rejectInvalid = 0;

int lastShownL = 9999, lastShownR = 9999; bool lastShownE = false; char lastShownMode[12] = "";

struct StatusSnapshot {
  bool armed, estop; int l, r; uint32_t ownerSeq, rejectNotOwner, rejectInvalid;
  char owner[40]; char reason[12]; char mode[12]; char estopBy[40];
  float dist[3]; int quality[3]; bool obstacle; uint32_t obstacleBlocks; bool holding, guard;
  bool driverOn; int dutyL, dutyR;
  struct { char state[14]; char note[48]; bool homeSet; double homeLat, homeLon; float distHomeM, bearingHome, heading; int crumbs; uint32_t avoids; } autoR;
};
void fillAutoReport(StatusSnapshot& s);
StatusSnapshot statusShared;
SemaphoreHandle_t statusMutex;
volatile bool statusDirty = true;

void publishState() {
  if (xSemaphoreTake(statusMutex, pdMS_TO_TICKS(5)) != pdTRUE) { statusDirty = true; return; }
  statusShared.armed = armed; statusShared.estop = estopLatched;
  statusShared.l = appliedL; statusShared.r = appliedR;
  statusShared.ownerSeq = ownerSeq;
  statusShared.rejectNotOwner = rejectNotOwner; statusShared.rejectInvalid = rejectInvalid;
  strlcpy(statusShared.owner, owner, sizeof(statusShared.owner));
  strlcpy(statusShared.reason, REASON_NAMES[stopReason], sizeof(statusShared.reason));
  strlcpy(statusShared.mode, activeMode, sizeof(statusShared.mode));
  strlcpy(statusShared.estopBy, estopBy, sizeof(statusShared.estopBy));
  for (int i = 0; i < 3; i++) { statusShared.dist[i] = sonarCm[i]; statusShared.quality[i] = sonarQuality[i]; }
  statusShared.holding = holding; statusShared.guard = guardOn;
  statusShared.obstacle = obstacleBlock;
  statusShared.obstacleBlocks = obstacleBlocks;
  statusShared.driverOn = driverEnabled;
  statusShared.dutyL = (int)roundf(outDutyL); statusShared.dutyR = (int)roundf(outDutyR);
  fillAutoReport(statusShared);
  xSemaphoreGive(statusMutex);
  statusDirty = true;
}

// Set the target speed of each side, -100..100
void applyMotors(int l, int r) {
  l = constrain(l, -MOTOR_LIMIT, MOTOR_LIMIT);
  r = constrain(r, -MOTOR_LIMIT, MOTOR_LIMIT);
  if (l == appliedL && r == appliedR) return;
  appliedL = l; appliedR = r;
  if (verbose || strcmp(activeMode, "MANUAL") == 0) Serial.printf("  OUT  L=%d R=%d\n", appliedL, appliedR);
  publishState();
}

void tripStop(Reason why) {
  digitalWrite(PIN_STBY, LOW);
  outDutyL = outDutyR = 0;
  requestedL = requestedR = 0;
  bool changed = armed || appliedL || appliedR || stopReason != why;
  applyMotors(0, 0);
  armed = false;
  stopReason = why;
  holdNoticePrinted = false;
  if (changed) {
    tripCount[why]++;
    Serial.printf("  !! FAILSAFE %s -> outputs 0, DISARMED (needs neutral command)\n", REASON_NAMES[why]);
  }
  publishState();
}

void pwmSetup(int pin) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(pin, PWM_FREQ, PWM_BITS);
#else
  static int nextChannel = 0;
  int ch = nextChannel++;
  ledcSetup(ch, PWM_FREQ, PWM_BITS);
  ledcAttachPin(pin, ch);
  if (pin == PIN_PWMA) pwmChannelA = ch; else pwmChannelB = ch;
#endif
}

void pwmWrite(int pin, int duty255) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(pin, duty255);
#else
  ledcWrite(pin == PIN_PWMA ? pwmChannelA : pwmChannelB, duty255);
#endif
}

void lightSetup() {
  pinMode(PIN_LIGHT, OUTPUT); digitalWrite(PIN_LIGHT, LOW);
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(PIN_LIGHT, LIGHT_FREQ, LIGHT_BITS);
  ledcWrite(PIN_LIGHT, 0);
#else
  ledcSetup(4, LIGHT_FREQ, LIGHT_BITS);
  ledcAttachPin(PIN_LIGHT, 4); ledcWrite(4, 0);
#endif
  lightOutPct = 0;
}

void lightUpdate() {
  int want = constrain(lightPct, 0, 100);
  if (battLimit && want > LIGHT_LOWBATT_MAX) want = LIGHT_LOWBATT_MAX;
  if (want == lightOutPct) return;
  lightOutPct = want;
  int duty = (want * 255 + 50) / 100;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(PIN_LIGHT, duty);
#else
  ledcWrite(4, duty);
#endif
}

void motorPinsSetup() {
  pinMode(PIN_STBY, OUTPUT); digitalWrite(PIN_STBY, LOW);
  int dirPins[4] = {PIN_AIN1, PIN_AIN2, PIN_BIN1, PIN_BIN2};
  for (int p : dirPins) { pinMode(p, OUTPUT); digitalWrite(p, LOW); }
  pwmSetup(PIN_PWMA); pwmSetup(PIN_PWMB);
  pwmWrite(PIN_PWMA, 0); pwmWrite(PIN_PWMB, 0);
}

// Map a -100..100 command to a PWM duty the motors can actually turn at
float commandToDuty(int cmd) {
  int mag = abs(cmd);
  if (mag < DEADBAND_PCT) return 0;
  float duty = MIN_START_PCT + (mag / 100.0f) * (MAX_DUTY_PCT - MIN_START_PCT);
  return cmd > 0 ? duty : -duty;
}

void writeChannel(int pwmPin, int in1, int in2, float duty, bool invert) {
  if (invert) duty = -duty;
  if (duty > 0)      { digitalWrite(in1, HIGH); digitalWrite(in2, LOW); }
  else if (duty < 0) { digitalWrite(in1, LOW);  digitalWrite(in2, HIGH); }
  else               { digitalWrite(in1, LOW);  digitalWrite(in2, LOW); }
  pwmWrite(pwmPin, (int)roundf(fabsf(duty) * 255.0f / 100.0f));
}

float rampToward(float current, float target, float maxStep) {
  if (target == 0 || (current > 0 && target < 0) || (current < 0 && target > 0)) return 0;
  if (fabsf(target) <= fabsf(current)) return target;
  float step = constrain(target - current, -maxStep, maxStep);
  return current + step;
}

void motorDriverUpdate() {
  static unsigned long lastMs = millis();
  unsigned long now = millis();
  float dt = (now - lastMs) / 1000.0f; lastMs = now;

  bool enable = armed && !estopLatched;
  float targetL = enable ? commandToDuty(appliedL) : 0;
  float targetR = enable ? commandToDuty(appliedR) : 0;
  bool driving = outDutyL != 0 || outDutyR != 0;
  if (battOnBattery && driving && battFastV > 1 && battFastV < SAG_GUARD_V) {
    if (sagCapPct >= MAX_DUTY_PCT) { sagEvents++; Serial.printf("  SAG GUARD: pack %.2f V under load -> easing motors\n", (float)battFastV); }
    sagCapPct = max((float)MIN_START_PCT, min(sagCapPct, (float)MAX_DUTY_PCT) - 80.0f * dt);
  } else if (sagCapPct < 100) {
    sagCapPct += (battFastV > SAG_GUARD_V + 0.3f || !battOnBattery ? 20.0f : 5.0f) * dt;
  }
  float cap = min((float)MAX_DUTY_PCT, sagCapPct);
  if (battLimit) cap = min(cap, 45.0f);
  if (cap < MIN_START_PCT) cap = MIN_START_PCT;
  targetL = constrain(targetL, -cap, cap); targetR = constrain(targetR, -cap, cap);
  float maxStep = RAMP_PCT_PER_S * dt;
  if (motorKick) {
    if (outDutyL == 0 && targetL != 0) outDutyL = targetL > 0 ? min((float)MIN_START_PCT, targetL) : max(-(float)MIN_START_PCT, targetL);
    if (outDutyR == 0 && targetR != 0) outDutyR = targetR > 0 ? min((float)MIN_START_PCT, targetR) : max(-(float)MIN_START_PCT, targetR);
    maxStep *= 2;
  }
  outDutyL = rampToward(outDutyL, targetL, maxStep);
  outDutyR = rampToward(outDutyR, targetR, maxStep);
  if (!enable) { outDutyL = outDutyR = 0; }

  bool stby = enable && (outDutyL != 0 || outDutyR != 0 || targetL != 0 || targetR != 0);
  if (stby != driverEnabled) {
    driverEnabled = stby;
    digitalWrite(PIN_STBY, stby ? HIGH : LOW);
    publishState();
  }
  writeChannel(PIN_PWMA, PIN_AIN1, PIN_AIN2, outDutyL, LEFT_INVERT);
  writeChannel(PIN_PWMB, PIN_BIN1, PIN_BIN2, outDutyR, RIGHT_INVERT);
  if (!stby) digitalWrite(PIN_STBY, LOW);
}

struct EchoState { volatile int64_t rise, fall; volatile uint8_t phase; };
EchoState echoSt[3];

void IRAM_ATTR echoIsr(void* arg) {
  int i = (int)(intptr_t)arg;
  EchoState& e = echoSt[i];
  int64_t t = esp_timer_get_time();
  gpio_num_t pin = (gpio_num_t)SONAR[i].echo;
  if (gpio_get_level(pin)) {
    if (e.phase == 1) { e.rise = t; e.phase = 2; }
  } else if (e.phase == 2) {
    esp_rom_delay_us(2);
    if (gpio_get_level(pin) == 0) { e.fall = t; e.phase = 3; }
  }
}

float sonarPing(int i) {
  EchoState& e = echoSt[i];
  unsigned long w0 = millis();
  while (digitalRead(SONAR[i].echo) && millis() - w0 < 30) vTaskDelay(1);
  if (digitalRead(SONAR[i].echo)) return DIST_UNKNOWN;
  e.phase = 1;
  digitalWrite(SONAR[i].trig, LOW);  delayMicroseconds(4);
  digitalWrite(SONAR[i].trig, HIGH); delayMicroseconds(12);
  digitalWrite(SONAR[i].trig, LOW);
  unsigned long t0 = millis();
  while (e.phase != 3 && millis() - t0 < 36) vTaskDelay(1);
  uint8_t ph = e.phase; e.phase = 0;
  if (ph == 1) return DIST_UNKNOWN;
  if (ph == 2) return DIST_FAR;
  int64_t us = e.fall - e.rise;
  if (us <= 0) return DIST_UNKNOWN;
  if (us > (int64_t)ECHO_FAR_US) return DIST_FAR;
  float cm = us * SOUND_CM_PER_US / 2.0f;
  if (cm < SONAR_MIN_CM) return DIST_UNKNOWN;
  return cm;
}

float sonarFilter(const float* v) {
  float ok[SONAR_WIN]; int n = 0, far = 0;
  for (int k = 0; k < SONAR_WIN; k++) { if (v[k] > 0) ok[n++] = v[k]; else if (v[k] == DIST_FAR) far++; }
  if (n + far < 2) return DIST_UNKNOWN;
  if (far > n) return DIST_FAR;
  for (int a = 1; a < n; a++) { float x = ok[a]; int b = a - 1; while (b >= 0 && ok[b] > x) { ok[b + 1] = ok[b]; b--; } ok[b + 1] = x; }
  return ok[(n - 1) / 2];
}

// Reads the three ultrasonic sensors in turn (runs on core 0)
void sonarTask(void*) {
  float raw[3][SONAR_WIN]; int pos[3] = {0, 0, 0};
  uint32_t hist[3] = {0, 0, 0};
  float lastRawOf[3] = {DIST_UNKNOWN, DIST_UNKNOWN, DIST_UNKNOWN};
  int suspect[3] = {0, 0, 0};
  int prevI = 2;
  for (int i = 0; i < 3; i++) {
    for (int k = 0; k < SONAR_WIN; k++) raw[i][k] = DIST_UNKNOWN;
    echoSt[i].phase = 0;
    attachInterruptArg(SONAR[i].echo, echoIsr, (void*)(intptr_t)i, CHANGE);
  }
  float lastPublished[3] = {-9, -9, -9};
  int step = 0;
  for (;;) {
    int i = SONAR_ORDER[step]; step = (step + 1) % 4;
    unsigned long slot = millis();
    bool lockAdc = (SONAR[i].echo == 36 || SONAR[i].echo == 39) && adcMutex;
    if (lockAdc) xSemaphoreTake(adcMutex, pdMS_TO_TICKS(20));
    float v = sonarPing(i);
    if (lockAdc) xSemaphoreGive(adcMutex);
    float prevRaw = (prevI != i) ? lastRawOf[prevI] : DIST_UNKNOWN;
    float own = sonarCm[i];
    bool echoOfPrev = v > 0 && prevRaw > 0 && fabsf(v - prevRaw) <= 0.04f * prevRaw + 1.0f;
    bool matchesOwn = own > 0 && fabsf(v - own) <= 0.15f * own + 3.0f;
    prevI = i;
    if (echoOfPrev && !matchesOwn && suspect[i] < 2) {
      suspect[i]++; crossTalkRejects++; lastRawOf[i] = v; sonarRawDbg[i] = v;
    } else {
      suspect[i] = 0;
      lastRawOf[i] = v; sonarRawDbg[i] = v; sonarRawAt[i] = millis();
      raw[i][pos[i]] = v; pos[i] = (pos[i] + 1) % SONAR_WIN;
      hist[i] = ((hist[i] << 1) | (v != DIST_UNKNOWN ? 1 : 0)) & 0xFFFFF;
      sonarQuality[i] = __builtin_popcount(hist[i]) * 5;
      sonarCm[i] = sonarFilter(raw[i]);
      sonarAt[i] = millis();
      sonarCount[i]++;
    }
    if (step == 0) {
      bool changed = false;
      for (int j = 0; j < 3; j++) {
        float a = sonarCm[j], b = lastPublished[j];
        if ((a > 0) != (b > 0) || (a <= 0 && a != b) || (a > 0 && fabsf(a - b) >= 1.0f)) changed = true;
      }
      if (changed) { for (int j = 0; j < 3; j++) lastPublished[j] = sonarCm[j]; publishState(); }
    }
    unsigned long used = millis() - slot;
    vTaskDelay(pdMS_TO_TICKS(used < SONAR_SLOT_MS ? SONAR_SLOT_MS - used : 1));
  }
}

float distanceNow(int i) {
  return (millis() - sonarAt[i] > SONAR_STALE_MS) ? DIST_UNKNOWN : sonarCm[i];
}

bool isForward(int l, int r) { return l >= 0 && r >= 0 && (l + r) > 0; }

#include "arrow_autonomy.h"
void fillAutoReport(StatusSnapshot& s) {
  AutoReport r; autoReport(r);
  strlcpy(s.autoR.state, r.state, sizeof(s.autoR.state)); strlcpy(s.autoR.note, r.note, sizeof(s.autoR.note));
  s.autoR.homeSet = r.homeSet; s.autoR.homeLat = r.homeLat; s.autoR.homeLon = r.homeLon;
  s.autoR.distHomeM = r.distHomeM; s.autoR.bearingHome = r.bearingHome; s.autoR.heading = r.heading;
  s.autoR.crumbs = r.crumbs; s.autoR.avoids = r.avoids;
}

bool canReturnHome() { Telemetry t = telemetrySnapshot(); return homeSet && goodFix(t); }
bool tryEmergencyReturn(const char* why) {
  if (erActive) return true;
  if (estopLatched || !canReturnHome()) return false;
  erActive = true; strlcpy(erWhy, why, sizeof(erWhy)); erSince = millis();
  armed = true; stopReason = R_NONE; requestedL = requestedR = 0;
  autonomyStop();
  Serial.printf("  !! EMERGENCY RETURN (%s) -> driving home on its own (%.0f m)\n", why, lastDistHome);
  publishState();
  return true;
}
void endEmergencyReturn(const char* how, int why) {
  if (!erActive) return;
  erActive = false; erWhy[0] = 0;
  Serial.printf("  EMERGENCY RETURN ended: %s\n", how);
  strlcpy(activeMode, "MANUAL", sizeof(activeMode));
  autonomyStop();
  if (why == R_NONE) { requestedL = requestedR = 0; applyMotors(0, 0); publishState(); }
  else tripStop((Reason)why);
}
void emergencyCheck() {
  static unsigned long lowSince = 0, critSince = 0, emptySince = 0;
  Telemetry t = telemetrySnapshot();
  unsigned long now = millis();
  bool ok = t.inaPresent && t.onBattery;
  bool low = ok && t.battLow, crit = ok && t.battCrit, empty = ok && t.battEmpty;
  lowSince = low ? (lowSince ? lowSince : now) : 0;
  critSince = crit ? (critSince ? critSince : now) : 0;
  emptySince = empty ? (emptySince ? emptySince : now) : 0;
  bool lim = critSince && now - critSince >= 20000;
  if (lim != battLimit) {
    battLimit = lim;
    Serial.printf(lim ? "  !! BATTERY CRITICAL (resting %.2f V) -> motors limited to 45 %%, drive back and charge\n"
                      : "  battery limit cleared (resting %.2f V)\n", t.battRestV);
    publishState();
  }
  if (emptySince && now - emptySince >= 30000 && (armed || erActive)) {
    if (erActive) { erActive = false; erWhy[0] = 0; autonomyStop(); strlcpy(activeMode, "MANUAL", sizeof(activeMode)); }
    if (armed || appliedL || appliedR) { Serial.printf("  !! BATTERY EMPTY (resting %.2f V) -> stop (charge now)\n", t.battRestV); tripStop(R_LOW_BATT); }
    return;
  }
  if (erActive) {
    if (autoState == A_ARRIVED) { endEmergencyReturn("home reached", R_HOME); return; }
    if (now - erSince > ER_MAX_MS) { endEmergencyReturn("took longer than 15 min — gave up", R_TIMEOUT); return; }
    return;
  }
  bool inUse = armed && (strcmp(activeMode, "MANUAL") != 0 || appliedL || appliedR || millis() - lastMotionMs < 30000);
  if (lowSince && now - lowSince >= 30000 && returnOnLowBatt && inUse && strcmp(activeMode, "RETURN") != 0) {
    if (!tryEmergencyReturn("LOW BATTERY") && strcmp(activeMode, "AUTONOMOUS") == 0) {
      Serial.println("  !! BATTERY LOW and no GPS/home -> exploring stopped");
      strlcpy(activeMode, "MANUAL", sizeof(activeMode)); autonomyStop(); tripStop(R_LOW_BATT);
    }
    lowSince = now + 60000;
  }
}

void applyRequestWithObstacleRule();
void driveUpdate() {
  if (erActive) {
    if (obstacleBlock) { obstacleBlock = false; publishState(); }
    bool ok = armed && !estopLatched;
    if (!ok) { endEmergencyReturn("stopped", R_ESTOP); return; }
    autonomyUpdate("RETURN", true);
    return;
  }
  if (strcmp(activeMode, "MANUAL") == 0) { autonomyStop(); applyRequestWithObstacleRule(); return; }
  if (obstacleBlock) { obstacleBlock = false; publishState(); }
  bool allowed = armed && !estopLatched && millis() - lastCmdMs <= LINK_TIMEOUT_AUTO_MS;
  if (!allowed) autonomyStop();
  autonomyUpdate(activeMode, allowed);
}

void applyRequestWithObstacleRule() {
  int l = requestedL, r = requestedR;
  if (!armed || estopLatched || strcmp(activeMode, "MANUAL") != 0) { l = r = 0; }
  bool stale = (requestedL || requestedR) && millis() - lastCmdMs > CMD_HOLD_MS;
  if (stale != holding) {
    holding = stale;
    if (stale) { holdEvents++; Serial.printf("  HOLD: no command for %lu ms -> wheels stopped (still armed)\n", millis() - lastCmdMs); }
    publishState();
  }
  if (stale) { l = r = 0; }
  float front = distanceNow(0);
  float limit = obstacleBlock ? OBSTACLE_CLEAR_CM : OBSTACLE_STOP_CM;
  bool block = guardOn && isForward(l, r) && front > 0 && front < limit;
  if (block != obstacleBlock) {
    obstacleBlock = block;
    if (block) { obstacleBlocks++; Serial.printf("  OBSTACLE %.1f cm ahead -> forward motion BLOCKED\n", front); }
    else Serial.println("  OBSTACLE cleared -> forward motion allowed");
    publishState();
  }
  if (block) { l = r = 0; }
  applyMotors(l, r);
}

Cmd parseCommand() {
  Cmd c{}; c.valid = false; c.why = "";
  c.mode  = currentCommand["mode"] | "";
  c.input = currentCommand["input"] | "";
  c.sid   = currentCommand["sessionId"] | "";
  c.hasSeq = currentCommand["seq"].is<uint32_t>();
  c.seq = c.hasSeq ? currentCommand["seq"].as<uint32_t>() : 0;
  c.estop = currentCommand["emergencyStop"] | false;
  c.resetEstop = currentCommand["resetEstop"] | false;
  c.setHome = currentCommand["setHome"] | false;
  JsonVariantConst L = currentCommand["leftMotor"], R = currentCommand["rightMotor"];

  if (strcmp(c.mode, "MANUAL") && strcmp(c.mode, "AUTONOMOUS") && strcmp(c.mode, "RETURN")) { c.why = "bad mode"; return c; }
  if (!L.is<int>() || !R.is<int>()) { c.why = "motor value missing / not integer"; return c; }
  c.l = L.as<int>(); c.r = R.as<int>();
  if (abs(c.l) > MOTOR_LIMIT || abs(c.r) > MOTOR_LIMIT) { c.why = "motor value out of range"; return c; }
  if (!currentCommand["emergencyStop"].is<bool>()) { c.why = "emergencyStop missing"; return c; }
  if (!c.hasSeq || c.sid[0] == '\0' || strlen(c.sid) >= sizeof(owner)) { c.why = "sessionId/seq missing"; return c; }
  c.valid = true;
  return c;
}

SeqClass classify(const char* sid, bool hasSeq, uint32_t seq, uint32_t& skipped) {
  skipped = 0;
  if (!hasSeq || sid[0] == '\0') return SEQ_MISSING;
  if (forceBaseline || lastSessionId != sid) return SEQ_BASELINE;
  if (seq == lastSeq + 1) return SEQ_NEXT;
  if (seq == lastSeq) return SEQ_SAME;
  if (seq > lastSeq) { skipped = seq - lastSeq - 1; return SEQ_GAP; }
  return SEQ_OLDER;
}

void handleCommand() {
  Cmd c = parseCommand();
  unsigned long now = millis();

  uint32_t skipped;
  SeqClass cls = classify(c.sid, c.hasSeq, c.seq, skipped);
  bool afterReconnect = reconnectPending && cls == SEQ_BASELINE;
  reconnectPending = false;
  eventsTotal++; classCount[cls]++; skippedTotal += skipped;
  if (cls != SEQ_MISSING && cls != SEQ_OLDER) { lastSessionId = c.sid; lastSeq = c.seq; forceBaseline = false; }

  bool sameContent = c.valid && c.l == lastShownL && c.r == lastShownR && c.estop == lastShownE &&
                     strcmp(c.mode, lastShownMode) == 0 && cls == SEQ_NEXT;
  if (!sameContent || verbose) {
    Serial.printf("RX#%lu seq=%lu %-8s| %s %s L=%d R=%d E=%d | sid=%.8s%s\n",
                  (unsigned long)eventsTotal, (unsigned long)c.seq, SEQ_NAMES[cls],
                  c.mode, c.input, c.l, c.r, c.estop ? 1 : 0, c.sid, afterReconnect ? " (after reconnect)" : "");
  }
  if (c.valid) { lastShownL = c.l; lastShownR = c.r; lastShownE = c.estop; strlcpy(lastShownMode, c.mode, sizeof(lastShownMode)); }

  if (storedSnapshot) {
    storedSnapshot = false;
    bool fromCurrentOwner = owner[0] && strcmp(owner, c.sid) == 0;
    if (!(c.valid && c.estop) && !fromCurrentOwner) {
      Serial.println("  (stored command from before this connection: ignored until a live dashboard writes)");
      publishState();
      return;
    }
  }

  if (!c.valid && !c.sid[0] && !c.mode[0]) {
    Serial.println("  (empty command ignored — rover state unchanged)");
    return;
  }
  if (!c.valid) {
    rejectInvalid++;
    Serial.printf("  REJECT invalid command: %s\n", c.why);
    tripStop(R_INVALID);
    return;
  }

  bool fromOwner = owner[0] && strcmp(owner, c.sid) == 0;
  if (!fromOwner) {
    if (c.estop) {
      if (!estopLatched) strlcpy(estopBy, c.sid, sizeof(estopBy));
      estopLatched = true;
      Serial.printf("  E-STOP from non-owner %.8s accepted\n", c.sid);
      tripStop(R_ESTOP);
      return;
    }
    bool ownerExpired = owner[0] == '\0' || now - ownerLastMs > OWNER_TIMEOUT_MS;
    if (!ownerExpired) {
      rejectNotOwner++;
      Serial.printf("  REJECT not owner (owner=%.8s, active %lums ago)\n", owner, now - ownerLastMs);
      publishState();
      return;
    }
    strlcpy(owner, c.sid, sizeof(owner));
    ownerSeq = 0;
    Serial.printf("  OWNER -> %.8s\n", owner);
    if (armed || appliedL || appliedR) tripStop(R_NEW_OWNER);
    armed = false;
    publishState();
  }

  if (c.seq <= ownerSeq) { rxDup++; return; }
  ownerSeq = c.seq; ownerLastMs = now; lastCmdMs = now;
  if (cmdVia == VIA_WS) rxWs++; else rxFb++;
  { JsonVariantConst g = currentCommand["guard"]; bool want = g.is<bool>() ? g.as<bool>() : true;
    if (want != guardOn) { guardOn = want; Serial.printf("  OBSTACLE GUARD %s\n", guardOn ? "ON" : "OFF (operator)"); } }
  { const char* pm = currentCommand["planner"] | "";
    uint8_t want = !strcmp(pm, "greedy") ? P_GREEDY : !strcmp(pm, "trail") ? P_TRAIL : P_ASTAR;
    if (pm[0] && want != plannerMode) { plannerMode = want; replanNeeded = true; mapVer++; Serial.printf("  ROUTE PLANNER -> %s\n", PLANNER_NAMES[want]); publishState(); } }
  if ((currentCommand["planDemo"] | false) && !planDemoRequest && millis() - demoAt > 3000) planDemoRequest = true;
  { JsonVariantConst v = currentCommand["lights"];
    if (v.is<int>()) { int want = constrain(v.as<int>(), 0, 100);
      if (want != lightPct) { lightPct = want; Serial.printf("  LIGHTS %d%%\n", want); publishState(); } } }
  { JsonVariantConst v = currentCommand["rtl"]; bool want = v.is<bool>() ? v.as<bool>() : false;
    if (want != rtlOnLinkLoss) { rtlOnLinkLoss = want; Serial.printf("  RETURN ON LINK LOSS %s\n", want ? "ON" : "OFF"); publishState(); } }
  { JsonVariantConst v = currentCommand["lowRet"]; bool want = v.is<bool>() ? v.as<bool>() : true;
    if (want != returnOnLowBatt) { returnOnLowBatt = want; Serial.printf("  RETURN ON LOW BATTERY %s\n", want ? "ON" : "OFF"); publishState(); } }
  if (erActive && !c.estop) {
    if (currentCommand["cancelReturn"] | false) { endEmergencyReturn("operator took control", R_NONE); }
    else { publishState(); return; }
  }
  if (strcmp(activeMode, c.mode) != 0) { Serial.printf("  MODE %s -> %s\n", activeMode, c.mode); requestedL = requestedR = 0; }
  strlcpy(activeMode, c.mode, sizeof(activeMode));
  if (c.setHome && !homeRequest) { homeRequest = true; Serial.println("  SET HOME requested (next good GPS fix)"); }

  bool neutral = (c.l == 0 && c.r == 0);
  if (c.estop) {
    if (!estopLatched) { Serial.println("  E-STOP latched"); strlcpy(estopBy, c.sid, sizeof(estopBy)); }
    estopLatched = true;
    tripStop(R_ESTOP);
    return;
  }
  if (estopLatched) {
    bool mayClear = neutral && (strcmp(estopBy, c.sid) == 0 || c.resetEstop);
    if (!mayClear) {
      if (!holdNoticePrinted) {
        Serial.printf("  HOLD: E-stop latched by %.8s; needs neutral from it or an explicit reset\n", estopBy);
        holdNoticePrinted = true;
      }
      publishState();
      return;
    }
    estopLatched = false;
    estopBy[0] = '\0';
    holdNoticePrinted = false;
    Serial.printf("  E-STOP cleared (%s)\n", c.resetEstop ? "explicit reset" : "neutral from the dashboard that set it");
  }

  if (!armed) {
    if (!neutral) {
      applyMotors(0, 0);
      if (!holdNoticePrinted) {
        Serial.printf("  HOLD: disarmed (%s); waiting for neutral command\n", REASON_NAMES[stopReason]);
        holdNoticePrinted = true;
      }
      publishState();
      return;
    }
    armed = true;
    stopReason = R_NONE;
    holdNoticePrinted = false;
    if (stopReason != R_TIMEOUT || verbose) Serial.println("  ARMED (neutral command received)");
  }

  if (strcmp(c.mode, "MANUAL") != 0) {
    requestedL = requestedR = 0;
    publishState();
    return;
  }
  requestedL = c.l; requestedR = c.r;
  applyRequestWithObstacleRule();
  publishState();
}

void checkCommandTimeout() {
  if (!armed) return;
  unsigned long silent = millis() - lastCmdMs;
  bool manual = strcmp(activeMode, "MANUAL") == 0;
  bool parked = !requestedL && !requestedR && !appliedL && !appliedR && outDutyL == 0 && outDutyR == 0;
  if (manual && silent > LINK_DEAD_MS && parked) {
    armed = false; stopReason = R_TIMEOUT; holdNoticePrinted = true;
    if (verbose) Serial.printf("  (dashboard quiet %lu ms while parked -> disarmed until the next neutral)\n", silent);
    publishState();
    return;
  }
  if (erActive) return;
  if (silent > LINK_DEAD_MS && rtlOnLinkLoss && tryEmergencyReturn("LINK LOST")) return;
  if ((manual && silent > LINK_DEAD_MS) || (!manual && silent > LINK_TIMEOUT_AUTO_MS && (appliedL || appliedR))) {
    Serial.printf("  no command for %lu ms -> link considered dead\n", silent);
    tripStop(R_TIMEOUT);
  }
}

void wsSendAck(int idx, uint32_t seq) {
  char b[200];
  snprintf(b, sizeof(b), "{\"t\":\"ack\",\"seq\":%lu,\"armed\":%s,\"estop\":%s,\"l\":%d,\"r\":%d,\"hold\":%s,\"obst\":%s,\"up\":%lu}",
           (unsigned long)seq, armed ? "true" : "false", estopLatched ? "true" : "false", appliedL, appliedR,
           holding ? "true" : "false", obstacleBlock ? "true" : "false", (unsigned long)millis());
  wsSendFrame(idx, 0x1, b, strlen(b));
}

void onWsText(int idx, char* txt, size_t n) {
  JsonDocument doc;
  DeserializationError je = deserializeJson(doc, txt, n);
  if (je) { Serial.printf("[ws] JSON %s — skipped\n", je.c_str()); return; }
  const char* t = doc["t"] | "";
  if (strcmp(t, "ping") == 0) {
    char b[96]; snprintf(b, sizeof(b), "{\"t\":\"pong\",\"id\":%lu,\"up\":%lu}", (unsigned long)(doc["id"] | 0UL), (unsigned long)millis());
    wsSendFrame(idx, 0x1, b, strlen(b));
    return;
  }
  if (strcmp(t, "cmd") == 0) {
    doc.remove("t");
    currentCommand.clear();
    if (!currentCommand.set(doc.as<JsonObjectConst>()) || currentCommand.overflowed()) {
      Serial.println("[ws] no RAM for this command — skipped (next heartbeat brings it again)"); return;
    }
    cmdVia = VIA_WS;
    handleCommand();
    wsSendAck(idx, doc["seq"] | 0UL);
  }
}

String buildLiveStatus() {
  JsonDocument d;
  d["t"] = "st"; d["fw"] = FW_VERSION; d["uptimeMs"] = millis(); d["rssi"] = WiFi.RSSI();
  d["armed"] = armed; d["estop"] = estopLatched; d["reason"] = REASON_NAMES[stopReason]; d["mode"] = activeMode;
  d["appliedLeft"] = appliedL; d["appliedRight"] = appliedR; d["owner"] = owner; d["estopBy"] = estopBy;
  d["dutyLeft"] = (int)roundf(outDutyL); d["dutyRight"] = (int)roundf(outDutyR); d["driverOn"] = driverEnabled;
  const char* names[3] = {"front", "left", "right"};
  JsonObject dist = d["dist"].to<JsonObject>(); JsonObject q = d["distQ"].to<JsonObject>();
  for (int i = 0; i < 3; i++) { float v = distanceNow(i); dist[names[i]] = v > 0 ? roundf(v * 10) / 10 : v; q[names[i]] = sonarQuality[i]; }
  d["obstacle"] = obstacleBlock; d["obstacleBlocks"] = obstacleBlocks; d["holding"] = holding; d["guard"] = guardOn;
  d["ownerSeq"] = ownerSeq; d["ack"] = ownerSeq; d["rejectNotOwner"] = rejectNotOwner; d["rejectInvalid"] = rejectInvalid;
  d["ip"] = WiFi.localIP().toString(); d["ssid"] = arrownet::ssid(); d["wsPort"] = WS_PORT; d["ws"] = wsOpenCount(); d["boot"] = resetReasonText; d["boots"] = bootsTotal; d["brownouts"] = brownoutsTotal; if (crashInfo[0]) d["crash"] = (const char*)crashInfo;
  { JsonObject er = d["er"].to<JsonObject>(); er["active"] = erActive; er["why"] = erWhy;
    er["sinceS"] = erActive ? (millis() - erSince) / 1000 : 0; er["rtl"] = rtlOnLinkLoss; er["lowRet"] = returnOnLowBatt; }
  d["lights"] = lightOutPct < 0 ? 0 : lightOutPct; d["lightsReq"] = lightPct;
  d["wsDrops"] = wsDropped; d["wsSkip"] = wsSkippedFrames; d["wifiDrops"] = wifiDrops; d["heap"] = ESP.getFreeHeap(); d["heapMin"] = ESP.getMinFreeHeap();
  JsonObject rx = d["rx"].to<JsonObject>(); rx["ws"] = rxWs; rx["fb"] = rxFb; rx["dup"] = rxDup; rx["holds"] = holdEvents; rx["xtalk"] = crossTalkRejects;
  AutoReport a; autoReport(a);
  JsonObject au = d["auto"].to<JsonObject>();
  au["state"] = a.state; au["note"] = a.note; au["homeSet"] = a.homeSet;
  if (a.homeSet && isfinite(a.homeLat) && isfinite(a.homeLon)) { au["homeLat"] = serialized(String(a.homeLat, 6)); au["homeLon"] = serialized(String(a.homeLon, 6)); }
  if (!isnan(a.distHomeM)) { au["distHomeM"] = roundf(a.distHomeM * 10) / 10; au["bearingHome"] = roundf(a.bearingHome); }
  if (!isnan(a.heading)) au["heading"] = roundf(a.heading);
  au["crumbs"] = a.crumbs; au["avoids"] = a.avoids;
  au["planner"] = a.planner; au["planOk"] = a.planOk; au["planWps"] = a.planWps; au["planLenM"] = roundf(a.planLenM);
  au["planExp"] = a.planExpanded; au["planUs"] = a.planUs; au["replans"] = a.replans; au["blocked"] = a.blocked;
  String out; serializeJson(d, out); return out;
}

static void addPath(JsonArray arr, const planner::Result& r) {
  int step = r.pathLen > 70 ? (r.pathLen + 69) / 70 : 1;
  for (int i = 0; i < r.pathLen; i += step) { arr.add(r.px[i] - planner::C0); arr.add(r.py[i] - planner::C0); }
  if (r.pathLen && (r.pathLen - 1) % step) { arr.add(r.px[r.pathLen - 1] - planner::C0); arr.add(r.py[r.pathLen - 1] - planner::C0); }
}
String buildPlanMsg() {
  using namespace planner;
  bool demo = demoValid && millis() - demoAt < 60000;
  const uint8_t (*g)[N] = demo ? demoGrid : grid;
  int rx = demo ? demoSx : roverCx, ry = demo ? demoSy : roverCy;
  int x0 = min(rx, C0), x1 = max(rx, C0), y0 = min(ry, C0), y1 = max(ry, C0);
  for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) if (g[y][x]) { x0 = min(x0, x); x1 = max(x1, x); y0 = min(y0, y); y1 = max(y1, y); }
  x0 = max(0, x0 - 2); y0 = max(0, y0 - 2); x1 = min(N - 1, x1 + 2); y1 = min(N - 1, y1 + 2);
  const int MAXW = 25;
  if (x1 - x0 + 1 > MAXW) { int c = (rx + C0) / 2; x0 = max(0, min(N - MAXW, c - MAXW / 2)); x1 = x0 + MAXW - 1; }
  if (y1 - y0 + 1 > MAXW) { int c = (ry + C0) / 2; y0 = max(0, min(N - MAXW, c - MAXW / 2)); y1 = y0 + MAXW - 1; }
  String cells; cells.reserve((x1 - x0 + 1) * (y1 - y0 + 1));
  for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) cells += (char)('0' + g[y][x]);
  JsonDocument d;
  d["t"] = "pl"; d["ver"] = mapVer; d["demo"] = demo; d["cell"] = CELL_M;
  d["x0"] = x0 - C0; d["y0"] = y0 - C0; d["w"] = x1 - x0 + 1; d["h"] = y1 - y0 + 1; d["g"] = cells;
  d["rx"] = rx - C0; d["ry"] = ry - C0; d["home"] = homeSet || demo;
  if (demo) {
    d["algo"] = "A*"; d["len"] = roundf(demoA.lengthM); d["exp"] = demoA.expanded; d["us"] = demoUsA; addPath(d["path"].to<JsonArray>(), demoA);
    d["algo2"] = "Greedy"; d["len2"] = roundf(demoG.lengthM); d["exp2"] = demoG.expanded; d["us2"] = demoUsG; addPath(d["path2"].to<JsonArray>(), demoG);
  } else {
    d["algo"] = PLANNER_NAMES[plannerMode]; d["ok"] = planOk;
    if (planOk && plannerMode != P_TRAIL) { d["len"] = roundf(curPlan.lengthM); d["exp"] = curPlan.expanded; d["us"] = planUs; addPath(d["path"].to<JsonArray>(), curPlan); }
  }
  String out; serializeJson(d, out); return out;
}

String buildLiveTelemetry() {
  Telemetry t = telemetrySnapshot();
  JsonDocument d;
  d["t"] = "tm"; d["uptimeMs"] = millis();
  JsonObject g = d["gps"].to<JsonObject>();
  g["present"] = t.gpsSeen; g["fix"] = t.gpsFix; g["sats"] = t.sats; g["hdop"] = roundf(t.hdop * 10) / 10;
  if (t.gpsFix && isfinite(t.lat) && isfinite(t.lon)) { g["lat"] = serialized(String(t.lat, 6)); g["lon"] = serialized(String(t.lon, 6));
                  g["speedKmh"] = roundf(t.speedKmh * 10) / 10; g["courseDeg"] = roundf(t.courseDeg); g["altM"] = roundf(t.altM); }
  if (t.utc[0]) g["utc"] = t.utc;
  { JsonObject li = d["light"].to<JsonObject>(); li["mv"] = roundf(t.ldrMv); li["present"] = t.ldrPresent; }
  JsonObject q = d["gas"].to<JsonObject>();
  q["present"] = t.mqPresent; q["warm"] = t.mqWarm; q["warmLeftS"] = (int)(t.mqWarmLeftMs / 1000);
  q["aoMv"] = roundf(t.mqAoMv); q["baselineMv"] = roundf(t.mqBaseMv); q["ratio"] = roundf(t.mqRatio * 100) / 100; q["alert"] = t.mqAlert;
  JsonObject b = d["battery"].to<JsonObject>();
  b["present"] = t.inaPresent;
  if (t.inaPresent) { b["volts"] = roundf(t.battV * 100) / 100; b["currentMa"] = roundf(t.currentMa); b["watts"] = roundf(t.powerW * 100) / 100;
                      b["percent"] = t.battPct; b["low"] = t.battLow; b["critical"] = t.battCrit; b["source"] = t.onBattery ? "battery" : "usb";
                      b["restV"] = roundf(t.battRestV * 100) / 100; b["minV"] = roundf(t.battMinV * 100) / 100; b["empty"] = t.battEmpty;
                      b["limit"] = battLimit; b["sagCap"] = (int)min(sagCapPct, (float)MAX_DUTY_PCT); b["sagEvents"] = sagEvents; }
  String out; serializeJson(d, out); return out;
}

void wsService() {
  wsLoop();
  if (!wsOpenCount()) return;
  static unsigned long lastSt = 0, lastTm = 0;
  unsigned long now = millis();
  bool busy = driverEnabled || strcmp(activeMode, "MANUAL") != 0;
  if (now - lastSt >= (busy ? 250UL : 600UL)) { lastSt = now; wsBroadcast(buildLiveStatus()); }
  if (now - lastTm >= (busy ? 1000UL : 2000UL)) { lastTm = now; wsBroadcast(buildLiveTelemetry()); }
  uint32_t mv = mapVer; String pl;
  for (int i = 0; i < WS_MAX; i++) {
    if (!wsc[i].open || wsc[i].plSent == mv || now - wsc[i].plAt < 1000) continue;
    if (!pl.length()) pl = buildPlanMsg();
    wsc[i].plAt = now;
    if (wsSendText(i, pl, false)) wsc[i].plSent = mv;
  }
}

QueueHandle_t fbQueue;
JsonDocument fbCommand;

void fbPost(FbKind kind, const String* json) {
  FbItem it{kind, nullptr};
  if (json) { it.json = (char*)malloc(json->length() + 1); if (!it.json) return; memcpy(it.json, json->c_str(), json->length() + 1); }
  if (xQueueSend(fbQueue, &it, pdMS_TO_TICKS(50)) != pdTRUE && it.json) free(it.json);
}

bool applyEnvelope(bool isPatch, const String& json) {
  JsonDocument envelope;
  DeserializationError err = deserializeJson(envelope, json);
  if (err) { Serial.printf("SSE JSON parse error: %s\n", err.c_str()); return false; }
  String path(envelope["path"] | "/");
  JsonVariantConst data = envelope["data"];
  if (data.isUnbound()) return false;

  if (path == "/" || path.length() == 0) {
    if (isPatch) {
      if (!data.is<JsonObjectConst>()) return false;
      for (JsonPairConst kv : data.as<JsonObjectConst>()) {
        if (kv.value().isNull()) fbCommand.remove(kv.key().c_str());
        else fbCommand[kv.key().c_str()] = kv.value();
      }
    } else {
      if (data.isNull()) { fbCommand.clear(); Serial.println("Command node is empty."); return true; }
      fbCommand.clear();
      fbCommand.set(data);
    }
  } else {
    if (!path.startsWith("/")) path = "/" + path;
    String key = path.substring(1);
    if (key.indexOf('/') >= 0) { Serial.printf("Nested path ignored: %s\n", path.c_str()); return false; }
    if (data.isNull()) fbCommand.remove(key); else fbCommand[key] = data;
  }
  String out; serializeJson(fbCommand, out);
  fbPost(FB_CMD, &out);
  return true;
}

void processSSEEvent() {
  if (eventType == "put" || eventType == "patch") {
    if (eventData.length()) applyEnvelope(eventType == "patch", eventData);
  } else if (eventType == "cancel" || eventType == "auth_revoked") {
    Serial.printf("Firebase stream event: %s — check database rules.\n", eventType.c_str());
    streamReady = false; streamClient.stop();
    fbPost(FB_LINK_LOST, nullptr);
  }
  eventType = ""; eventData = "";
}

void processLine(String line) {
  line.trim();
  if (line.length() == 0) { processSSEEvent(); return; }
  if (line.startsWith("event:")) { eventType = line.substring(6); eventType.trim(); }
  else if (line.startsWith("data:")) {
    String chunk = line.substring(5); chunk.trim();
    if (eventData.length()) eventData += "\n";
    eventData += chunk;
  }
}

bool openStream() {
  if (WiFi.status() != WL_CONNECTED) return false;
  streamClient.stop();
  streamClient.setInsecure();
  streamClient.setTimeout(1000);
  Serial.println("\nOpening Firebase realtime stream...");
  if (!streamClient.connect(FIREBASE_HOST, 443)) {
    Serial.printf("TLS connection failed (RAM free %u, largest block %u).\n", ESP.getFreeHeap(), ESP.getMaxAllocHeap());
    streamClient.stop(); return false;
  }
  streamClient.printf("GET %s HTTP/1.1\r\nHost: %s\r\nAccept: text/event-stream\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\n\r\n",
                      COMMAND_PATH, FIREBASE_HOST);
  unsigned long started = millis();
  String statusLine;
  while (millis() - started < 7000) {
    if (streamClient.available()) { statusLine = streamClient.readStringUntil('\n'); statusLine.trim(); break; }
    if (!streamClient.connected()) break;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  if (!statusLine.startsWith("HTTP/1.1 200") && !statusLine.startsWith("HTTP/1.0 200")) {
    Serial.printf("Unexpected HTTP response: %s\n", statusLine.length() ? statusLine.c_str() : "(no response)");
    streamClient.stop(); return false;
  }
  bool headersEnded = false;
  while (millis() - started < 9000 && streamClient.connected()) {
    if (streamClient.available()) {
      String header = streamClient.readStringUntil('\n');
      if (header == "\r" || header.length() <= 1) { headersEnded = true; break; }
    } else vTaskDelay(pdMS_TO_TICKS(2));
  }
  if (!headersEnded) { Serial.println("Timed out reading HTTP headers."); streamClient.stop(); return false; }
  eventType = ""; eventData = "";
  lastActivity = millis();
  streamReady = true;
  streamConnects++;
  fbCommand.clear();
  fbPost(FB_CONNECTED, nullptr);
  Serial.printf("Firebase realtime stream CONNECTED (connect #%lu).\n", (unsigned long)streamConnects);
  return true;
}

void handleStream() {
  if (!streamReady) return;
  while (streamClient.available()) {
    String line = streamClient.readStringUntil('\n');
    lastActivity = millis();
    processLine(line);
    if (!streamReady) return;
  }
  if (!streamClient.connected()) {
    Serial.println("Stream disconnected; will reconnect.");
    streamReady = false;
    fbPost(FB_LINK_LOST, nullptr);
  } else if (millis() - lastActivity > 75000) {
    Serial.println("No stream activity for 75 s; reconnecting.");
    streamClient.stop(); streamReady = false;
    fbPost(FB_LINK_LOST, nullptr);
  }
}

const uint32_t CLOUD_REST_AFTER = 2;
const uint32_t CLOUD_MIN_HEAP = 60000;
volatile uint32_t cloudFails = 0, cloudAttempts = 0;
unsigned long cloudRetryMs() {
  static const unsigned long steps[] = {2000, 4000, 8000, 15000, 30000, 60000};
  return steps[cloudFails < 6 ? cloudFails : 5];
}
// Listens to Firebase for commands (cloud path)
void streamTask(void*) {
  unsigned long lastTry = 0;
  bool hadDirect = false;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      if (streamReady) { streamReady = false; streamClient.stop(); }
      vTaskDelay(pdMS_TO_TICKS(200)); continue;
    }
    bool direct = wsOpenCount() > 0;
    if (hadDirect && !direct && !streamReady) { lastTry = 0; if (cloudFails > 1) cloudFails = 1; }
    hadDirect = direct;
    bool rest = direct && cloudFails >= CLOUD_REST_AFTER;
    if (rest != cloudPaused) {
      cloudPaused = rest;
      Serial.printf(rest ? "[cloud] internet weak (%lu failed tries) — cloud resting, direct link carries everything\n"
                         : "[cloud] retrying the cloud link (%lu failed tries so far)\n", (unsigned long)cloudFails);
    }
    if (!streamReady && !rest && millis() - lastTry >= cloudRetryMs()) {
      lastTry = millis();
      if (ESP.getFreeHeap() < CLOUD_MIN_HEAP) {
        Serial.printf("[cloud] only %u bytes free — skipping this cloud try\n", ESP.getFreeHeap());
      } else {
        cloudAttempts++;
        if (openStream()) cloudFails = 0;
        else { cloudFails++; Serial.printf("[cloud] try %lu failed — next in %lu s\n", (unsigned long)cloudFails, cloudRetryMs() / 1000); }
      }
    }
    handleStream();
    vTaskDelay(pdMS_TO_TICKS(streamClient.available() ? 0 : (streamReady ? 3 : 50)));
  }
}

void drainFirebase() {
  FbItem it;
  while (xQueueReceive(fbQueue, &it, 0) == pdTRUE) {
    if (it.kind == FB_CONNECTED) {
      forceBaseline = true; storedSnapshot = true; reconnectPending = streamConnects > 1;
    } else if (it.kind == FB_LINK_LOST) {
      if (!wsOpenCount() && !erActive && !(rtlOnLinkLoss && armed && tryEmergencyReturn("LINK LOST"))) tripStop(R_LINK_LOST);
    } else if (it.kind == FB_CMD && it.json) {
      currentCommand.clear();
      DeserializationError je = deserializeJson(currentCommand, it.json);
      if (!je && !currentCommand.overflowed()) { cmdVia = VIA_FIREBASE; handleCommand(); }
      else Serial.printf("[fb] command JSON %s — skipped\n", je ? je.c_str() : "overflow");
    }
    if (it.json) free(it.json);
  }
}

WiFiClientSecure statusClient;

const uint32_t STREAM_FIRST_HEAP = 80000;
uint32_t statusYields = 0;
bool statusMustYield() { return wsOpenCount() > 0 || !streamReady || (!statusClient.connected() && ESP.getFreeHeap() < STREAM_FIRST_HEAP); }
void statusYieldCheck() {
  if (statusMustYield() && statusClient.connected()) {
    statusClient.stop(); statusYields++;
    Serial.printf("[status] cloud status link closed to save RAM (%u free) — direct link or stream reconnect has priority\n", ESP.getFreeHeap());
  }
}

bool putStatus(const char* path, const String& body) {
  if (statusMustYield()) { statusYieldCheck(); return false; }
  if (!statusClient.connected()) {
    statusClient.stop();
    statusClient.setInsecure();
    statusClient.setTimeout(3000);
    if (!statusClient.connect(FIREBASE_HOST, 443)) return false;
  }
  statusClient.printf("PUT %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\nContent-Length: %u\r\nConnection: keep-alive\r\n\r\n",
                      path, FIREBASE_HOST, (unsigned)body.length());
  statusClient.print(body);
  unsigned long t0 = millis();
  String statusLine;
  while (millis() - t0 < 4000) {
    if (statusClient.available()) { statusLine = statusClient.readStringUntil('\n'); break; }
    if (!statusClient.connected()) break;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  int contentLength = 0;
  while (statusClient.connected() && millis() - t0 < 5000) {
    if (!statusClient.available()) { vTaskDelay(pdMS_TO_TICKS(2)); continue; }
    String h = statusClient.readStringUntil('\n');
    if (h.startsWith("Content-Length:") || h.startsWith("content-length:")) contentLength = h.substring(15).toInt();
    if (h == "\r" || h.length() <= 1) break;
  }
  while (contentLength-- > 0 && statusClient.connected() && millis() - t0 < 6000) {
    if (statusClient.available()) statusClient.read(); else vTaskDelay(pdMS_TO_TICKS(2));
  }
  bool ok = statusLine.startsWith("HTTP/1.1 2");
  if (!ok) {
    static unsigned long lastWarn = 0;
    if (millis() - lastWarn > 15000) {
      lastWarn = millis();
      Serial.printf("[status] write to %s failed: %s  (check the Firebase rules)\n", path,
                    statusLine.length() ? statusLine.c_str() : "no response");
    }
    statusClient.stop();
  }
  return ok;
}

void statusTask(void*) {
  unsigned long lastSent = 0, lastTelem = 0;
  uint32_t statusSeq = 0;
  for (;;) {
    statusYieldCheck();
    unsigned long now = millis();
    unsigned long gap = wsOpenCount() ? 1000UL : STATUS_MIN_GAP_MS;
    bool due = (statusDirty && now - lastSent >= gap) || now - lastSent >= STATUS_HEARTBEAT_MS;
    if (statusMustYield()) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
    if (WiFi.status() == WL_CONNECTED && due) {
      StatusSnapshot s;
      statusDirty = false;
      if (xSemaphoreTake(statusMutex, pdMS_TO_TICKS(20)) == pdTRUE) { s = statusShared; xSemaphoreGive(statusMutex); }
      else { statusDirty = true; vTaskDelay(pdMS_TO_TICKS(20)); continue; }
      JsonDocument d;
      d["fw"] = FW_VERSION;
      d["statusSeq"] = ++statusSeq;
      d["uptimeMs"] = now;
      d["rssi"] = WiFi.RSSI();
      d["armed"] = s.armed;
      d["estop"] = s.estop;
      d["reason"] = s.reason;
      d["mode"] = s.mode;
      d["appliedLeft"] = s.l;
      d["appliedRight"] = s.r;
      d["owner"] = s.owner;
      d["estopBy"] = s.estopBy;
      JsonObject dist = d["dist"].to<JsonObject>();
      const char* names[3] = {"front", "left", "right"};
      for (int i = 0; i < 3; i++) dist[names[i]] = s.dist[i] > 0 ? roundf(s.dist[i] * 10) / 10 : s.dist[i];
      JsonObject qq = d["distQ"].to<JsonObject>();
      for (int i = 0; i < 3; i++) qq[names[i]] = s.quality[i];
      d["holding"] = s.holding; d["guard"] = s.guard;
      { JsonObject er = d["er"].to<JsonObject>(); er["active"] = erActive; er["why"] = (const char*)erWhy;
        er["sinceS"] = erActive ? (millis() - erSince) / 1000 : 0; er["rtl"] = rtlOnLinkLoss; er["lowRet"] = returnOnLowBatt; }
      d["ip"] = WiFi.localIP().toString(); d["ssid"] = arrownet::ssid(); d["wsPort"] = WS_PORT; d["ws"] = wsOpenCount();
      d["lights"] = lightOutPct < 0 ? 0 : lightOutPct;
      d["ack"] = s.ownerSeq;
      JsonObject rx = d["rx"].to<JsonObject>(); rx["ws"] = rxWs; rx["fb"] = rxFb; rx["dup"] = rxDup; rx["holds"] = holdEvents; rx["xtalk"] = crossTalkRejects;
      d["boot"] = resetReasonText; d["boots"] = bootsTotal; d["brownouts"] = brownoutsTotal; if (crashInfo[0]) d["crash"] = (const char*)crashInfo;
      d["obstacle"] = s.obstacle;
      d["obstacleBlocks"] = s.obstacleBlocks;
      d["driverOn"] = s.driverOn;
      d["dutyLeft"] = s.dutyL;
      d["dutyRight"] = s.dutyR;
      d["ownerSeq"] = s.ownerSeq;
      d["rejectNotOwner"] = s.rejectNotOwner;
      d["rejectInvalid"] = s.rejectInvalid;
      JsonObject au = d["auto"].to<JsonObject>();
      au["state"] = s.autoR.state; au["note"] = s.autoR.note; au["homeSet"] = s.autoR.homeSet;
      if (s.autoR.homeSet && isfinite(s.autoR.homeLat) && isfinite(s.autoR.homeLon)) { au["homeLat"] = serialized(String(s.autoR.homeLat, 6)); au["homeLon"] = serialized(String(s.autoR.homeLon, 6)); }
      if (!isnan(s.autoR.distHomeM)) { au["distHomeM"] = roundf(s.autoR.distHomeM * 10) / 10; au["bearingHome"] = roundf(s.autoR.bearingHome); }
      if (!isnan(s.autoR.heading)) au["heading"] = roundf(s.autoR.heading);
      au["crumbs"] = s.autoR.crumbs; au["avoids"] = s.autoR.avoids;
      String body; serializeJson(d, body);
      putStatus(STATUS_PATH, body);
      lastSent = millis();
    }
    if (WiFi.status() == WL_CONNECTED && millis() - lastTelem >= (driverEnabled ? TELEMETRY_EVERY_MS : TELEMETRY_IDLE_MS)) {
      lastTelem = millis();
      Telemetry t = telemetrySnapshot();
      JsonDocument d;
      d["fw"] = FW_VERSION;
      d["uptimeMs"] = lastTelem;
      JsonObject g = d["gps"].to<JsonObject>();
      g["present"] = t.gpsSeen; g["fix"] = t.gpsFix; g["baud"] = t.gpsBaud; g["swapped"] = t.gpsSwapped; g["sats"] = t.sats; g["hdop"] = roundf(t.hdop * 10) / 10;
      if (t.gpsFix) {
        if (isfinite(t.lat) && isfinite(t.lon)) { g["lat"] = serialized(String(t.lat, 6)); g["lon"] = serialized(String(t.lon, 6)); }
        g["speedKmh"] = roundf(t.speedKmh * 10) / 10; g["courseDeg"] = roundf(t.courseDeg); g["altM"] = roundf(t.altM);
      }
      if (t.utc[0]) g["utc"] = t.utc;
      { JsonObject li = d["light"].to<JsonObject>(); li["mv"] = roundf(t.ldrMv); li["present"] = t.ldrPresent; }
      JsonObject q = d["gas"].to<JsonObject>();
      q["present"] = t.mqPresent; q["warm"] = t.mqWarm; q["warmLeftS"] = (int)(t.mqWarmLeftMs / 1000);
      q["aoMv"] = roundf(t.mqAoMv); q["baselineMv"] = roundf(t.mqBaseMv); q["ratio"] = roundf(t.mqRatio * 100) / 100; q["alert"] = t.mqAlert;
      JsonObject b = d["battery"].to<JsonObject>();
      b["present"] = t.inaPresent;
      if (t.inaPresent) {
        b["volts"] = roundf(t.battV * 100) / 100; b["currentMa"] = roundf(t.currentMa); b["watts"] = roundf(t.powerW * 100) / 100;
        b["percent"] = t.battPct; b["low"] = t.battLow; b["critical"] = t.battCrit; b["source"] = t.onBattery ? "battery" : "usb";
        b["restV"] = roundf(t.battRestV * 100) / 100; b["limit"] = battLimit;
      }
      String body; serializeJson(d, body);
      putStatus(TELEMETRY_PATH, body);
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void printSummary() {
  Serial.println("\n---------- v8 SUMMARY ----------");
  Serial.printf("State          : %s, %s, reason=%s, out L=%d R=%d, mode=%s\n",
                armed ? "ARMED" : "DISARMED", estopLatched ? "E-STOP LATCHED" : "no e-stop",
                REASON_NAMES[stopReason], appliedL, appliedR, activeMode);
  Serial.printf("Owner          : %s (seq %lu, %lums ago)\n", owner[0] ? owner : "(none)",
                (unsigned long)ownerSeq, owner[0] ? millis() - ownerLastMs : 0);
  Serial.printf("Events         : %lu  [", (unsigned long)eventsTotal);
  for (int i = 0; i < SEQ_CLASS_COUNT; i++) Serial.printf("%s=%lu ", SEQ_NAMES[i], (unsigned long)classCount[i]);
  Serial.printf("] skipped=%lu\n", (unsigned long)skippedTotal);
  Serial.print("Trips          : ");
  for (int i = 1; i < R_COUNT; i++) Serial.printf("%s=%lu ", REASON_NAMES[i], (unsigned long)tripCount[i]);
  Serial.printf("\nRejected       : not-owner=%lu invalid=%lu\n", (unsigned long)rejectNotOwner, (unsigned long)rejectInvalid);
  Serial.printf("Distances (cm) : FRONT %.1f  LEFT %.1f  RIGHT %.1f   (-1 unknown, -2 far)\n",
                distanceNow(0), distanceNow(1), distanceNow(2));
  Serial.printf("Obstacle       : %s, blocked forward %lu times\n", obstacleBlock ? "BLOCKING" : "clear", (unsigned long)obstacleBlocks);
  { AutoReport a; autoReport(a);
    Serial.printf("Autonomy       : %s — %s · home %s", a.state, a.note, a.homeSet ? "SET" : "not set");
    if (a.homeSet && !isnan(a.distHomeM)) Serial.printf(" (%.1f m, bearing %.0f°)", a.distHomeM, a.bearingHome);
    Serial.printf(" · %d breadcrumbs · %lu avoids\n", a.crumbs, (unsigned long)a.avoids); }
  Serial.printf("Motor driver   : STBY %s, duty L %.0f%% R %.0f%% (cap %d%%)\n", driverEnabled ? "ON" : "OFF", outDutyL, outDutyR, MAX_DUTY_PCT);
  Serial.printf("Cloud          : %s · %lu connects · %lu tries, %lu failed in a row (next try in %lu s)\n",
                streamReady ? "UP" : cloudPaused ? "RESTING (direct link only)" : "DOWN", (unsigned long)streamConnects,
                (unsigned long)cloudAttempts, (unsigned long)cloudFails, cloudRetryMs() / 1000);
  Serial.printf("RAM            : free %u (lowest %u, largest block %u) · status pauses %lu\n",
                ESP.getFreeHeap(), ESP.getMinFreeHeap(), ESP.getMaxAllocHeap(), (unsigned long)statusYields);
  Serial.printf("Direct link    : %d client(s) on ws://%s:%u/ · rx ws=%lu fb=%lu dup=%lu · holds=%lu · guard %s\n", wsOpenCount(),
                WiFi.localIP().toString().c_str(), WS_PORT, (unsigned long)rxWs, (unsigned long)rxFb, (unsigned long)rxDup, (unsigned long)holdEvents, guardOn ? "ON" : "OFF");
  Serial.printf("Link health    : %lu connects, %lu drops (last: %s), %lu status frames skipped (busy air)\n",
                (unsigned long)wsAccepted, (unsigned long)wsDropped, wsLastDropWhy[0] ? wsLastDropWhy : "none", (unsigned long)wsSkippedFrames);
  Serial.printf("Wi-Fi          : RSSI %d dBm, channel %d, %lu disconnects (last reason %d)\n", WiFi.RSSI(), WiFi.channel(),
                (unsigned long)wifiDrops, wifiLastReason);
  Serial.printf("Sonar quality  : FRONT %d%%  LEFT %d%%  RIGHT %d%%   Last reset: %s\n", sonarQuality[0], sonarQuality[1], sonarQuality[2], resetReasonText);
  Serial.printf("Boot history   : %lu boots, %lu brownouts since the last clear (key C clears)\n", (unsigned long)bootsTotal, (unsigned long)brownoutsTotal);
  Serial.println("--------------------------------");
}

void resetCounters() {
  for (int i = 0; i < SEQ_CLASS_COUNT; i++) classCount[i] = 0;
  for (int i = 0; i < R_COUNT; i++) tripCount[i] = 0;
  eventsTotal = skippedTotal = rejectNotOwner = rejectInvalid = 0;
  forceBaseline = true;
  Serial.println("\n[v8] Counters reset.");
  publishState();
}

void handleSerialCommands() {
  while (Serial.available()) {
    char ch = (char)Serial.read();
    if (ch == 's' || ch == 'S') printSummary();
    else if (ch == 'r' || ch == 'R') resetCounters();
    else if (ch == 'v' || ch == 'V') { verbose = !verbose; Serial.printf("\n[v8] Verbose %s.\n", verbose ? "ON" : "OFF"); }
    else if (ch == 'g' || ch == 'G') printTelemetry();
    else if (ch == 'n' || ch == 'N') { Serial.printf("\n[gps raw, %lu baud, %s] ", (unsigned long)telem.gpsBaud, telem.gpsSwapped ? "TX on 17" : "TX on 16"); gpsDumpUntil = millis() + 3000; }
    else if (ch >= '0' && ch <= '9') { gpsDumpSetting = ch - '0'; Serial.printf("\n[gps] setting %c: %lu baud, %s\n", ch, (unsigned long)GPS_BAUDS[(ch - '0') / 2], (ch - '0') % 2 ? "TX on 17" : "TX on 16"); }
    else if (ch == 't' || ch == 'T') {
      if (armed && !estopLatched) Serial.println("\n[t] spin test refused: rover is ARMED (stop driving first)");
      else {
        Serial.printf("\n[t] SPIN TEST: 2 s right at %d%% — wheels on the floor, mark the start direction…\n", AUTO_TURN);
        delay(1500);
        digitalWrite(PIN_STBY, HIGH);
        float duty = commandToDuty(AUTO_TURN);
        writeChannel(PIN_PWMA, PIN_AIN1, PIN_AIN2, duty, LEFT_INVERT); writeChannel(PIN_PWMB, PIN_BIN1, PIN_BIN2, -duty, RIGHT_INVERT);
        delay(2000);
        writeChannel(PIN_PWMA, PIN_AIN1, PIN_AIN2, 0, LEFT_INVERT); writeChannel(PIN_PWMB, PIN_BIN1, PIN_BIN2, 0, RIGHT_INVERT);
        digitalWrite(PIN_STBY, LOW);
        Serial.println("[t] done. Degrees turned ÷ 2 = TURN_DEG_PER_S (set it in arrow_autonomy.h).");
      }
    }
    else if (ch == 'p' || ch == 'P') runPlannerDemo();
    else if (ch == 'l' || ch == 'L') { lightPct = lightPct ? 0 : 100; Serial.printf("\n[v12.13] Lights %d%% (test; the dashboard sets it again on its next command)\n", lightPct); }
    else if (ch == 'u' || ch == 'U') { printRaw = !printRaw; Serial.printf("\n[v12.1] Raw ping printing %s.\n", printRaw ? "ON" : "OFF"); }
    else if (ch == 'C') { Preferences ph; ph.begin("arrowboot", false); ph.clear(); ph.end(); bootsTotal = brownoutsTotal = 0; Serial.println("\n[v12.8] Boot history cleared."); }
    else if (ch == 'x') { Serial.println(); readCrashRecord(true); }
    else if (ch == 'W') { applyMotors(0, 0); Serial.println("\n[v12.14] Opening the Wi-Fi setup (ARROW-Rover-Setup)…"); arrownet::openSetupAndRestart(); }
    else if (ch == 'X') {
#if defined(CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH) && CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
      esp_core_dump_image_erase(); crashInfo[0] = 0; Serial.println("\n[v12.9] Crash record erased.");
#endif
    }
    else if (ch == 'd' || ch == 'D') { printDistances = !printDistances; Serial.printf("\n[v8] Distance printing %s.\n", printDistances ? "ON" : "OFF"); }
  }
}

void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    wifiDrops++; wifiLastReason = info.wifi_sta_disconnected.reason;
    if (wifiWasUp) Serial.printf("Wi-Fi dropped (reason %d: %s)\n", wifiLastReason,
        wifiLastReason == 200 ? "beacon timeout — weak signal / router busy" : wifiLastReason == 201 ? "router not found" :
        wifiLastReason == 202 ? "auth failed" : wifiLastReason == 8 ? "left on purpose" : wifiLastReason == 2 || wifiLastReason == 4 ? "router timed us out" : "see ESP-IDF reason codes");
  }
}

void connectWiFi() {
  unsigned long started = millis();
  arrownet::setBuiltin(WIFI_SSID, WIFI_PASSWORD);
  arrownet::begin("ARROW rover", "ARROW-Rover-Setup", "arrow-rover");
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.onEvent(onWiFiEvent);
  esp_wifi_set_inactive_time(WIFI_IF_STA, 12);
  WiFi.setTxPower(WIFI_POWER_17dBm);
  Serial.printf("Wi-Fi connected to \"%s\" in %lu ms. IP %s  RSSI %d dBm  channel %d\n", arrownet::ssid().c_str(),
                millis() - started, WiFi.localIP().toString().c_str(), WiFi.RSSI(), WiFi.channel());
  if (MDNS.begin("arrow-rover")) MDNS.addService("http", "tcp", WS_PORT);
}

void readCrashRecord(bool print) {
#if defined(CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH) && CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && defined(CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF)
  if (esp_core_dump_image_check() != ESP_OK) { if (print) Serial.println("Crash record  : none"); return; }
  esp_core_dump_summary_t* sm = (esp_core_dump_summary_t*)malloc(sizeof(esp_core_dump_summary_t));
  if (!sm) return;
  if (esp_core_dump_get_summary(sm) == ESP_OK) {
    int n = snprintf(crashInfo, sizeof(crashInfo), "%s pc=0x%08lx cause=%lu bt:", sm->exc_task, (unsigned long)sm->exc_pc, (unsigned long)sm->ex_info.exc_cause);
    for (uint32_t i = 0; i < sm->exc_bt_info.depth && n < (int)sizeof(crashInfo) - 12; i++)
      n += snprintf(crashInfo + n, sizeof(crashInfo) - n, " %08lx", (unsigned long)sm->exc_bt_info.bt[i]);
    if (print) Serial.printf("Crash record  : %s%s\n", crashInfo, sm->exc_bt_info.corrupted ? " (backtrace corrupted)" : "");
  }
  free(sm);
#else
  if (print) Serial.println("Crash record  : core dump not enabled in this ESP32 core");
#endif
}

// ---------- setup ----------
void setup() {
  Serial.begin(115200);
  setCpuFrequencyMhz(160);
  delay(800);
  statusMutex = xSemaphoreCreateMutex();
  Serial.println("\n========================================");
  Serial.printf(" ARROW LITE — ROVER FIRMWARE %s (smooth drive + direct link + clean sonar)\n", FW_VERSION);
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: resetReasonText = "POWER_ON"; break;
    case ESP_RST_BROWNOUT: resetReasonText = "BROWNOUT"; break;
    case ESP_RST_SW: resetReasonText = "SOFTWARE"; break;
    case ESP_RST_PANIC: resetReasonText = "CRASH"; break;
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: resetReasonText = "WATCHDOG"; break;
    case ESP_RST_EXT: resetReasonText = "RESET_PIN"; break;
    case ESP_RST_DEEPSLEEP: resetReasonText = "DEEP_SLEEP"; break;
    default: resetReasonText = "OTHER"; break;
  }
  {
    Preferences ph; ph.begin("arrowboot", false);
    bootsTotal = ph.getUInt("boots", 0) + 1; brownoutsTotal = ph.getUInt("bo", 0) + (esp_reset_reason() == ESP_RST_BROWNOUT);
    ph.putUInt("boots", bootsTotal); ph.putUInt("bo", brownoutsTotal); ph.end();
    Serial.printf("Boot history  : %lu boots, %lu brownouts since the last clear (serial key C clears)\n", (unsigned long)bootsTotal, (unsigned long)brownoutsTotal);
  }
  readCrashRecord(true);
  Serial.printf("Last reset    : %s%s\n", resetReasonText, strcmp(resetReasonText, "BROWNOUT") == 0 ? "  <-- supply voltage dipped (battery low? loose 5 V wire?)" : "");
  Serial.printf("Motors        : TB6612 2WD, cap %d%%, start %d%%, ramp %.0f%%/s — WHEELS OFF THE GROUND\n",
                MAX_DUTY_PCT, MIN_START_PCT, RAMP_PCT_PER_S);
  Serial.println("========================================");
  Serial.printf("Command hold  : %lu ms (stays armed)   Link dead: %lu ms   Owner lock: %lu ms\n", CMD_HOLD_MS, LINK_DEAD_MS, OWNER_TIMEOUT_MS);
  Serial.println("Boot state    : outputs 0, DISARMED (needs neutral command)");
  Serial.println("Sensors       : FRONT 26/34  LEFT 27/35  RIGHT 14/4; interrupt timing, median of 3; stop < 20 cm, clear > 25 cm");
  Serial.printf("Direct link   : WebSocket on port %u (dashboard connects to ws://<this IP>:%u/)\n", WS_PORT, WS_PORT);
  Serial.println("Telemetry     : GPS RX2=16/TX2=17 · MQ-6 GPIO 36 · INA219 SDA 5/SCL 15 → /rover/telemetry");
  Serial.println("Serial keys   : s=summary  r=reset  v=verbose  d=distances  u=raw pings  g=telemetry  t=spin test  p=planner demo  l=lights test  W=Wi-Fi setup");
  Serial.println("Wi-Fi setup   : no known Wi-Fi → setup Wi-Fi \"ARROW-Rover-Setup\" (pw arrow1234) → http://192.168.4.1 · reset twice in 4 s to change");
  Serial.println("Lights        : 4 V LED strip on G2 (S8050 + 1N4007), 0-100 % from the dashboard");
  Serial.println("Modes         : MANUAL · AUTONOMOUS (explore + avoid) · RETURN (GPS breadcrumbs → home)");
  Serial.println("========================================");
  lightSetup();
  motorPinsSetup();
  applyMotors(0, 0);
  publishState();
  connectWiFi();
  if (WiFi.status() == WL_CONNECTED) configTime(0, 0, "pool.ntp.org", "time.google.com");
  telemetryBegin();
  xTaskCreatePinnedToCore(telemetryTask, "telemetry", 8192, nullptr, 1, &telemTaskHandle, 0);
  xTaskCreatePinnedToCore(statusTask, "status", 12288, nullptr, 1, nullptr, 0);
  for (int i = 0; i < 3; i++) {
    pinMode(SONAR[i].trig, OUTPUT); digitalWrite(SONAR[i].trig, LOW);
    pinMode(SONAR[i].echo, INPUT);
  }
  xTaskCreatePinnedToCore(sonarTask, "sonar", 4096, nullptr, 2, nullptr, 1);
  fbQueue = xQueueCreate(16, sizeof(FbItem));
  xTaskCreatePinnedToCore(streamTask, "fbstream", 10240, nullptr, 1, nullptr, 0);
  wsOnText = onWsText;
  wsBegin();
  if (WiFi.status() == WL_CONNECTED) Serial.printf("Direct link   : ws://%s:%u/\n", WiFi.localIP().toString().c_str(), WS_PORT);
}

// ---------- main loop: link, commands, safety, motors ----------
void loop() {
  arrownet::tick();
  handleSerialCommands();
  checkCommandTimeout();
  driveUpdate();
  if (appliedL || appliedR) lastMotionMs = millis();
  static unsigned long lastNav = 0;
  if (millis() - lastNav >= 500) { lastNav = millis(); navBookkeeping(); emergencyCheck(); }
  if (planDemoRequest) { planDemoRequest = false; runPlannerDemo(); }
  if (demoValid && millis() - demoAt >= 60000) { demoValid = false; mapVer++; }
  motorDriverUpdate();
  lightUpdate();
  static unsigned long lastRawPrint = 0;
  if (printRaw && millis() - lastRawPrint > 250) {
    lastRawPrint = millis();
    Serial.printf("[raw] F %6.1f  L %6.1f  R %6.1f | filtered F %6.1f L %6.1f R %6.1f | cross-talk rejects %lu\n",
                  sonarRawDbg[0], sonarRawDbg[1], sonarRawDbg[2], distanceNow(0), distanceNow(1), distanceNow(2), (unsigned long)crossTalkRejects);
  }
  static unsigned long lastDistPrint = 0;
  if (printDistances && millis() - lastDistPrint > 500) {
    lastDistPrint = millis();
    Serial.printf("[dist] FRONT %6.1f  LEFT %6.1f  RIGHT %6.1f%s\n", distanceNow(0), distanceNow(1), distanceNow(2),
                  obstacleBlock ? "   << FORWARD BLOCKED" : "");
  }

  if (WiFi.status() != WL_CONNECTED) {
    if (wifiWasUp) { Serial.println("Wi-Fi lost."); wifiWasUp = false; }
    bool returning = erActive || (rtlOnLinkLoss && armed && tryEmergencyReturn("WI-FI LOST"));
    if (!returning && (appliedL || appliedR || armed)) tripStop(R_LINK_LOST);
    motorDriverUpdate();
    for (int i = 0; i < WS_MAX; i++) if (wsc[i].used) wsClose(i, "Wi-Fi lost");
    drainFirebase();
    if (!wifiDownSince) wifiDownSince = millis();
    if (millis() - wifiDownSince > 12000 && millis() - lastReconnect >= 15000) {
      lastReconnect = millis();
      Serial.printf("Wi-Fi: still down after %lu s — restarting the connection (full scan)\n", (millis() - wifiDownSince) / 1000);
      if (returning) { WiFi.disconnect(); WiFi.begin(arrownet::ssid().c_str(), arrownet::pass().c_str()); }
      else arrownet::rejoin();
    }
    delay(5);
    return;
  }
  if (wifiDownSince) { Serial.printf("Wi-Fi back after %lu s (RSSI %d dBm)\n", (millis() - wifiDownSince) / 1000, WiFi.RSSI()); wifiDownSince = 0; }
  wifiWasUp = true;
  wsService();
  drainFirebase();
  delay(1);
}
