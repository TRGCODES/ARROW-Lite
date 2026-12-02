#pragma once
#include <math.h>
#include "arrow_planner.h"

// Autonomous and Return mode tuning (speeds in %, distances in cm)
const int   AUTO_CRUISE   = 70;
const int   AUTO_SLOW     = 40;
const int   AUTO_TURN     = 70;
const int   NAV_CRUISE    = 100;
const float AV_STOP_CM    = 30;
const float AV_BACKUP_CM  = 15;
const float AV_SLOW_CM    = 60;
const float AV_SIDE_CM    = 40;
const float AV_SIDE_HARD_CM = 28;
const float AV_SIDE_STOP_CM = 18;
const float SIDE_TURN_DEG   = 45;
const float AV_CLEAR_CM   = 55;
const unsigned long BACKUP_MS = 500, TURN_MIN_MS = 300, TURN_MAX_MS = 4500;
const unsigned long FRONT_BLIND_SLOW_MS = 300, FRONT_BLIND_STOP_MS = 1000;
const float TURN_DEG_PER_S = 120;
const float ARRIVE_M = 4.0;
const float CRUMB_M = 5.0;
const int   MAX_CRUMBS = 150;
const unsigned long LEG_MS = 10000;
const float LEG_MIN_M = 2.5;
const float HEADING_OK_DEG = 25;
const unsigned long LINK_TIMEOUT_AUTO_MS = 2500;
const int   DET_SPEED = 60;
const unsigned long DET_SIDE_MS = 1500;
const unsigned long DET_SIDE_MAX_MS = 7000;
const unsigned long DET_PASS_MS = 1500;
const unsigned long DET_PASS_MAX_MS = 9000;
const unsigned long DET_MARGIN_MS = 1500;
const unsigned long DET_SIDE_MARGIN_MS = 1200;
const float DET_SIDE_SEEN_CM = 70;
const float DET_MIN_DEG = 35, DET_MAX_DEG = 110;
const int   MAX_DETOURS_PER_WAYPOINT = 4;

enum AutoState { A_OFF, A_CRUISE, A_BACKUP, A_TURN, A_NAV_LEG, A_NAV_TURN, A_ARRIVED, A_NO_GPS, A_NO_HOME, A_DETOUR, A_SCAN, A_CHECK };
const char* AUTO_NAMES[] = { "OFF", "EXPLORING", "BACKING UP", "TURNING", "RETURN LEG", "AIMING HOME", "ARRIVED", "WAITING GPS", "NO HOME", "DETOUR", "LOOKING", "CHECKING" };
enum DetStep { D_BACKUP, D_TURN_OUT, D_SIDE, D_TURN_BACK, D_PASS, D_TURN_IN, D_SIDE_BACK, D_ALIGN };
const char* DET_NAMES[] = { "backing up", "turning out", "stepping aside", "turning parallel", "passing obstacle",
                            "turning back in", "returning to the line", "back on course" };

struct GeoPt { double lat, lon; };
struct AutoReport {
  char state[14]; char note[48];
  bool homeSet; double homeLat, homeLon; float distHomeM, bearingHome, heading; int crumbs; uint32_t avoids;
  const char* planner; bool planOk; int planWps; float planLenM; int planExpanded; uint32_t planUs, replans; int blocked;
};

AutoState autoState = A_OFF;
AutoState resumeState = A_CRUISE;
unsigned long autoStateAt = 0, turnForMs = 0;
int  turnDir = 1;
bool homeSet = false; GeoPt home{0, 0};
GeoPt crumbs[MAX_CRUMBS]; int crumbCount = 0;
GeoPt legStart{0, 0};
float lastHeading = NAN, lastBearing = NAN, lastDistHome = NAN;
int   stuckLegs = 0;
unsigned long avoidTimes[3] = {0, 0, 0}; uint32_t avoidCount = 0;
unsigned long lastMotionMs = 0;
char autoNote[48] = "";
DetStep detStep = D_TURN_OUT; unsigned long detStepAt = 0, detSideMs = 0;
float detAngle = 0; int detDir = 1, detPasses = 0, detoursThisWaypoint = 0; uint32_t detourCount = 0;
bool homeRequest = false;

enum PlannerMode : uint8_t { P_ASTAR = 0, P_GREEDY = 1, P_TRAIL = 2 };
const char* PLANNER_NAMES[] = { "A*", "Greedy", "Trail" };
uint8_t plannerMode = P_ASTAR;
planner::Result curPlan;
int16_t wpX[40], wpY[40]; int wpN = 0, wpI = 0;
bool planOk = false, replanNeeded = true; unsigned long lastPlanMs = 0; uint32_t planUs = 0, replans = 0;
volatile uint32_t mapVer = 1;
int roverCx = planner::C0, roverCy = planner::C0;
GeoPt headAnchor{NAN, NAN}; float motionHeading = NAN;
bool planDemoRequest = false;
planner::Result demoA, demoG; uint32_t demoUsA = 0, demoUsG = 0; planner::Grid demoGrid;
int demoSx = 0, demoSy = 0; bool demoValid = false; unsigned long demoAt = 0;

float geoDistM(GeoPt a, GeoPt b) {
  double la1 = radians(a.lat), la2 = radians(b.lat), dla = la2 - la1, dlo = radians(b.lon - a.lon);
  double h = sin(dla / 2) * sin(dla / 2) + cos(la1) * cos(la2) * sin(dlo / 2) * sin(dlo / 2);
  return 6371000.0 * 2 * atan2(sqrt(h), sqrt(1 - h));
}
float geoBearing(GeoPt a, GeoPt b) {
  double la1 = radians(a.lat), la2 = radians(b.lat), dlo = radians(b.lon - a.lon);
  double y = sin(dlo) * cos(la2), x = cos(la1) * sin(la2) - sin(la1) * cos(la2) * cos(dlo);
  float d = degrees(atan2(y, x)); return d < 0 ? d + 360 : d;
}
float angleDiff(float target, float current) { float d = fmodf(target - current + 540.0f, 360.0f) - 180.0f; return d; }

bool toCell(GeoPt p, int& cx, int& cy) {
  double dy = (p.lat - home.lat) * 110540.0, dx = (p.lon - home.lon) * 111320.0 * cos(radians(home.lat));
  cx = planner::C0 + (int)lround(dx / planner::CELL_M); cy = planner::C0 + (int)lround(dy / planner::CELL_M);
  return planner::inside(cx, cy);
}
GeoPt cellToGeo(int cx, int cy) {
  double dx = (cx - planner::C0) * planner::CELL_M, dy = (cy - planner::C0) * planner::CELL_M;
  return GeoPt{ home.lat + dy / 110540.0, home.lon + dx / (111320.0 * cos(radians(home.lat))) };
}

bool goodFix(const Telemetry& t) { return t.gpsFix && t.gpsFixAgeMs < 3000 && t.sats >= 5 && t.hdop > 0 && t.hdop < 4.0; }

float roomCm(int i) { float d = distanceNow(i); if (d == DIST_FAR) return 400; if (d <= 0) return 80; return d; }

void autoSet(AutoState s, const char* note) {
  if (s != autoState || strcmp(note, autoNote)) {
    autoState = s; autoStateAt = millis(); strlcpy(autoNote, note, sizeof(autoNote));
    Serial.printf("  AUTO %s — %s\n", AUTO_NAMES[s], note);
    publishState();
  }
}

void navBookkeeping() {
  Telemetry t = telemetrySnapshot();
  if (!goodFix(t)) return;
  GeoPt here{t.lat, t.lon};
  if (!isfinite(here.lat) || !isfinite(here.lon) || (fabs(here.lat) < 0.01 && fabs(here.lon) < 0.01)) return;
  if (homeSet && (!isfinite(home.lat) || !isfinite(home.lon))) { homeSet = false; Serial.println("  HOME was invalid -> cleared"); }
  static bool restoreTried = false;
  if (!homeSet && !homeRequest && !restoreTried) {
    restoreTried = true;
    Preferences ph; ph.begin("arrowhome", true);
    double hl = ph.getDouble("lat", NAN), hn = ph.getDouble("lon", NAN); ph.end();
    if (isfinite(hl) && isfinite(hn) && fabs(hl) <= 90 && fabs(hn) <= 180 && geoDistM(here, GeoPt{hl, hn}) < 300.0f) {
      home = GeoPt{hl, hn}; homeSet = true; crumbCount = 0;
      planner::clear(); planOk = false; replanNeeded = true; mapVer++;
      Serial.printf("  HOME restored at %.6f, %.6f (%.0f m away)\n", hl, hn, geoDistM(here, home));
      publishState();
    }
  }
  if (homeRequest || (!homeSet && t.sats >= 6 && t.hdop < 2.5)) {
    home = here; homeSet = true; crumbCount = 0; homeRequest = false;
    planner::clear(); planOk = false; replanNeeded = true; mapVer++;
    Serial.printf("  HOME set at %.6f, %.6f (%d sats, HDOP %.1f)\n", here.lat, here.lon, t.sats, t.hdop);
    { Preferences ph; ph.begin("arrowhome", false); ph.putDouble("lat", home.lat); ph.putDouble("lon", home.lon); ph.end(); }
    publishState();
  }
  if (!homeSet) return;
  lastDistHome = geoDistM(here, home);
  lastBearing = geoBearing(here, home);
  { int cx, cy;
    if (toCell(here, cx, cy)) {
      if (planner::grid[cy][cx] != planner::FREE) { planner::mark(cx, cy, planner::FREE); mapVer++; }
      if (cx != roverCx || cy != roverCy) { roverCx = cx; roverCy = cy; mapVer++; }
    }
    if (isnan(headAnchor.lat)) headAnchor = here;
    else if (geoDistM(headAnchor, here) >= 3.0f) { motionHeading = geoBearing(headAnchor, here); headAnchor = here; } }
  bool moving = millis() - lastMotionMs < 3000;
  if (moving && autoState != A_NAV_LEG && autoState != A_NAV_TURN) {
    GeoPt last = crumbCount ? crumbs[crumbCount - 1] : home;
    if (geoDistM(last, here) >= CRUMB_M) {
      if (crumbCount == MAX_CRUMBS) { memmove(crumbs, crumbs + 1, sizeof(GeoPt) * (MAX_CRUMBS - 1)); crumbCount--; }
      crumbs[crumbCount++] = here;
    }
  }
}

void markBlockedAhead() {
  Telemetry t = telemetrySnapshot();
  float hd = !isnan(motionHeading) ? motionHeading : lastHeading;
  if (!homeSet || !goodFix(t) || isnan(hd)) return;
  GeoPt here{t.lat, t.lon};
  int cx, cy, hx, hy; if (!toCell(here, hx, hy)) return;
  for (float d = planner::CELL_M; d <= planner::CELL_M * 1.6f; d += planner::CELL_M * 0.5f) {
    double dn = d * cos(radians(hd)), de = d * sin(radians(hd));
    GeoPt a{ here.lat + dn / 110540.0, here.lon + de / (111320.0 * cos(radians(here.lat))) };
    if (toCell(a, cx, cy) && (cx != hx || cy != hy)) {
      planner::forceBlock(cx, cy); replanNeeded = true; mapVer++;
      Serial.printf("  MAP: obstacle -> cell (%d,%d) blocked, re-planning\n", cx - planner::C0, cy - planner::C0);
      return;
    }
  }
}
void doPlan(GeoPt here) {
  int sx, sy; if (!toCell(here, sx, sy)) { planOk = false; return; }
  unsigned long t0 = micros();
  planOk = planner::plan(plannerMode == P_GREEDY ? planner::GREEDY : planner::ASTAR, sx, sy, planner::C0, planner::C0, curPlan);
  planUs = micros() - t0;
  wpN = planOk ? planner::waypoints(curPlan, wpX, wpY, 40) : 0; wpI = 0;
  if (planOk && wpN == 0) { wpX[0] = planner::C0; wpY[0] = planner::C0; wpN = 1; }
  lastPlanMs = millis(); replanNeeded = false; replans++; mapVer++;
  Serial.printf("  PLAN %s: %s, %d cells, %.0f m, %d searched, %lu us, %d unknown cells\n", PLANNER_NAMES[plannerMode],
                planOk ? "route found" : "NO ROUTE (heading straight home)", curPlan.pathLen, curPlan.lengthM, curPlan.expanded,
                (unsigned long)planUs, curPlan.unknownCells);
}
void runPlannerDemo() {
  using namespace planner;
  clear(demoGrid);
  for (int i = 0; i <= 10; i++) mark(C0, C0 + i, FREE, demoGrid);
  for (int i = 0; i <= 10; i++) mark(C0 + i, C0 + 10, FREE, demoGrid);
  for (int i = -2; i <= 7; i++) forceBlock(C0 + 5, C0 + i, demoGrid);
  for (int i = 2; i <= 8; i++) forceBlock(C0 + i, C0 + 4, demoGrid);
  for (int i = 6; i <= 9; i++) forceBlock(C0 + i, C0 - 2, demoGrid);
  demoSx = C0 + 10; demoSy = C0 + 2; mark(demoSx, demoSy, FREE, demoGrid);
  Serial.printf("\n[planner demo] RAM free %u, largest block %u, search needs %u bytes\n", ESP.getFreeHeap(), ESP.getMaxAllocHeap(), WORK_BYTES);
  unsigned long t0 = micros(); plan(ASTAR, demoSx, demoSy, C0, C0, demoA, demoGrid); demoUsA = micros() - t0;
  if (!demoA.ok) Serial.printf("[planner demo] A* failed: %s\n", lastErr == 1 ? "start outside map" : lastErr == 2 ? "no memory" : "no route");
  if (!demoA.ok && lastErr == 2) Serial.printf("[planner demo] 32-bit RAM free %u (largest %u), byte RAM free %u (largest %u)\n",
      heap_caps_get_free_size(MALLOC_CAP_32BIT), heap_caps_get_largest_free_block(MALLOC_CAP_32BIT),
      heap_caps_get_free_size(MALLOC_CAP_8BIT), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  t0 = micros(); plan(GREEDY, demoSx, demoSy, C0, C0, demoG, demoGrid); demoUsG = micros() - t0;
  demoValid = true; demoAt = millis(); mapVer++;
  Serial.printf("\n[planner demo] A*: %d cells, %.0f m, searched %d cells, %lu us | Greedy: %d cells, %.0f m, searched %d cells, %lu us\n",
                demoA.pathLen, demoA.lengthM, demoA.expanded, (unsigned long)demoUsA, demoG.pathLen, demoG.lengthM, demoG.expanded, (unsigned long)demoUsG);
  for (int y = C0 + 12; y >= C0 - 5; y--) {
    Serial.print("   ");
    for (int x = C0 - 3; x <= C0 + 13; x++) {
      char ch = demoGrid[y][x] == BLOCKED ? '#' : demoGrid[y][x] == FREE ? '.' : ' ';
      for (int i = 0; i < demoG.pathLen; i++) if (demoG.px[i] == x && demoG.py[i] == y) ch = 'o';
      for (int i = 0; i < demoA.pathLen; i++) if (demoA.px[i] == x && demoA.py[i] == y) ch = (ch == 'o') ? '@' : '*';
      if (x == C0 && y == C0) ch = 'H'; if (x == demoSx && y == demoSy) ch = 'R';
      Serial.print(ch);
    }
    Serial.println();
  }
  Serial.println("   H home  R rover  # blocked  . driven  * A*  o Greedy  @ both");
}

bool recentlyBoxedIn() {
  unsigned long now = millis();
  return avoidTimes[0] && now - avoidTimes[0] < 8000;
}
const int   AV_REV_SPEED   = 60;
const int   AV_SPIN        = 100;
const float AV_SPIN_DEG_PER_S = 140;
const unsigned long AV_REV_MS = 350;
const unsigned long AV_SCAN_MS = 250;
const unsigned long AV_CHECK_MS = 200;
const unsigned long AV_NOMOVE_MS = 1500;
const float AV_FRONT_TURN_DEG = 70, AV_MORE_DEG = 45;
const float AV_BOTH_TIGHT_CM = 25;
const int   AV_MAX_CHECKS = 3;
unsigned long moveStartAt = 0;
float avoidDeg = 0;
int   avChecks = 0, avRounds = 0;
bool wheelsMoving() { return fabsf(outDutyL) >= MIN_START_PCT - 0.5f && fabsf(outDutyR) >= MIN_START_PCT - 0.5f; }
unsigned long movedMs(unsigned long now) {
  if (!moveStartAt && (wheelsMoving() || now - autoStateAt >= AV_NOMOVE_MS)) moveStartAt = now;
  return moveStartAt ? now - moveStartAt : 0;
}
void avSet(AutoState s, const char* note) {
  autoSet(s, note);
  autoStateAt = millis(); moveStartAt = 0;
}
unsigned long spinMsFor(float deg) { return (unsigned long)(deg / AV_SPIN_DEG_PER_S * 1000); }
void avTurn(int dir, float deg, const char* why) {
  turnDir = dir; turnForMs = spinMsFor(deg);
  char n[48]; snprintf(n, sizeof(n), "%s — turning %s %.0f°", why, dir > 0 ? "right" : "left", deg);
  avSet(A_TURN, n);
}
void noteAvoid() {
  avoidCount++;
  avoidTimes[0] = avoidTimes[1]; avoidTimes[1] = avoidTimes[2]; avoidTimes[2] = millis();
}
// Obstacle ahead: stop, back up, look both ways, turn to the open side, check, go
void startAvoid(AutoState resumeTo) {
  resumeState = resumeTo; noteAvoid();
  bool boxed = recentlyBoxedIn();
  if (boxed) avoidTimes[0] = avoidTimes[1] = avoidTimes[2] = 0;
  avoidDeg = boxed ? 180 : 0; avChecks = 0; avRounds = 0;
  applyMotors(0, 0);
  avSet(A_BACKUP, boxed ? "boxed in — backing up for a U-turn" : "obstacle ahead — backing up");
}
void startSideAvoid(int side, AutoState resumeTo) {
  resumeState = resumeTo; noteAvoid(); avChecks = 0; avRounds = 0;
  applyMotors(0, 0);
  if (recentlyBoxedIn()) { avoidTimes[0] = avoidTimes[1] = avoidTimes[2] = 0; avoidDeg = 180; avSet(A_BACKUP, "boxed in — backing up for a U-turn"); return; }
  avTurn(side == 1 ? 1 : -1, SIDE_TURN_DEG, side == 1 ? "obstacle on the LEFT" : "obstacle on the RIGHT");
}
void avResume() {
  avChecks = 0; avRounds = 0; avoidDeg = 0;
  if (resumeState == A_NAV_LEG) { stuckLegs = 0; legStart = GeoPt{NAN, NAN}; avSet(A_NAV_LEG, "path clear — new leg"); }
  else avSet(A_CRUISE, "path clear");
}
bool runAvoid(unsigned long now) {
  if (autoState == A_BACKUP) {
    applyMotors(-AV_REV_SPEED, -AV_REV_SPEED);
    if (movedMs(now) >= AV_REV_MS || now - autoStateAt >= AV_REV_MS + 2500) { applyMotors(0, 0); avSet(A_SCAN, "looking left and right"); }
    return true;
  }
  if (autoState == A_SCAN) {
    applyMotors(0, 0);
    unsigned long dt = now - autoStateAt;
    bool fresh = sonarRawAt[1] > autoStateAt + 60 && sonarRawAt[2] > autoStateAt + 60;
    if (dt < AV_SCAN_MS || (!fresh && dt < AV_SCAN_MS + 600)) return true;
    float l = roomCm(1), r = roomCm(2);
    int dir = (r >= l) ? 1 : -1;
    char why[32];
    if (avoidDeg > 0) { snprintf(why, sizeof(why), "L %.0f / R %.0f cm", l, r); avTurn(dir, avoidDeg, why); }
    else if (l < AV_BOTH_TIGHT_CM && r < AV_BOTH_TIGHT_CM) avTurn(dir, 180, "both sides tight");
    else { snprintf(why, sizeof(why), "L %.0f / R %.0f cm", l, r); avTurn(dir, AV_FRONT_TURN_DEG, why); }
    avoidDeg = 0;
    return true;
  }
  if (autoState == A_TURN) {
    applyMotors(turnDir * AV_SPIN, -turnDir * AV_SPIN);
    if (movedMs(now) >= turnForMs || now - autoStateAt >= TURN_MAX_MS) { applyMotors(0, 0); avSet(A_CHECK, "checking the way ahead"); }
    return true;
  }
  if (autoState == A_CHECK) {
    applyMotors(0, 0);
    unsigned long dt = now - autoStateAt;
    if (dt < AV_CHECK_MS) return true;
    float r = sonarRawDbg[0], f = distanceNow(0);
    bool fresh = sonarRawAt[0] > autoStateAt + 60;
    if (!fresh && dt < AV_CHECK_MS + 1000) return true;
    bool clear = fresh && (r == DIST_FAR || r > AV_CLEAR_CM) && (f == DIST_FAR || f > AV_STOP_CM);
    if (clear || (!fresh && f == DIST_UNKNOWN)) { avResume(); return true; }
    if (++avChecks < AV_MAX_CHECKS) { avTurn(turnDir, AV_MORE_DEG, "still blocked"); return true; }
    avChecks = 0; avRounds++;
    avoidDeg = (avRounds >= 2) ? 180 : 0;
    avSet(A_BACKUP, "still blocked — backing up to look again");
    return true;
  }
  return false;
}
void startDetour();
unsigned long frontBlindSince = 0;
// Drive forward and steer away from walls using the side sensors
bool cruiseStep(int speed, AutoState self) {
  float f = roomCm(0);
  float raw = distanceNow(0);
  if (raw == DIST_UNKNOWN) {
    if (!frontBlindSince) frontBlindSince = millis();
    unsigned long blind = millis() - frontBlindSince;
    if (blind >= FRONT_BLIND_STOP_MS) { applyMotors(0, 0); snprintf(autoNote, sizeof(autoNote), "front sonar not answering — waiting"); return true; }
    if (blind >= FRONT_BLIND_SLOW_MS) speed = min(speed, AUTO_SLOW);
  } else frontBlindSince = 0;
  if (raw > 0 && raw < AV_STOP_CM) {
    applyMotors(0, 0);
    if (self == A_NAV_LEG && plannerMode == P_TRAIL) startDetour();
    else { if (self == A_NAV_LEG) markBlockedAhead(); startAvoid(self); }
    return false;
  }
  float dl = distanceNow(1), dr = distanceNow(2);
  bool lNear = dl > 0 && dl < AV_SIDE_CM, rNear = dr > 0 && dr < AV_SIDE_CM;
  bool lStop = dl > 0 && dl < AV_SIDE_STOP_CM, rStop = dr > 0 && dr < AV_SIDE_STOP_CM;
  if (lStop && rStop) {
    applyMotors(0, 0); resumeState = self; noteAvoid(); avChecks = 0; avRounds = 0; avoidDeg = 180;
    avSet(A_BACKUP, "tight on both sides — backing out"); return false;
  }
  float roomL = roomCm(1), roomR = roomCm(2);
  if (lStop && roomR > AV_SIDE_CM) { applyMotors(0, 0); startSideAvoid(1, self); return false; }
  if (rStop && roomL > AV_SIDE_CM) { applyMotors(0, 0); startSideAvoid(2, self); return false; }
  int sp = ((raw > 0 && f < AV_SLOW_CM) || lNear || rNear) ? AUTO_SLOW : speed;
  int l = sp, r = sp;
  if (lStop || rStop) {
    if (lStop && (!rStop || dl <= dr)) { l = AUTO_SLOW; r = 0; snprintf(autoNote, sizeof(autoNote), "tight gap — easing right"); }
    else { l = 0; r = AUTO_SLOW; snprintf(autoNote, sizeof(autoNote), "tight gap — easing left"); }
  } else if (lNear && !rNear) {
    r = (dl < AV_SIDE_HARD_CM) ? 0 : sp / 3;
    snprintf(autoNote, sizeof(autoNote), "left %.0f cm — veering right", dl);
  } else if (rNear && !lNear) {
    l = (dr < AV_SIDE_HARD_CM) ? 0 : sp / 3;
    snprintf(autoNote, sizeof(autoNote), "right %.0f cm — veering left", dr);
  } else if (lNear && rNear) {
    if (dl < dr - 5) r = sp / 2; else if (dr < dl - 5) l = sp / 2;
    snprintf(autoNote, sizeof(autoNote), "narrow gap — centring");
  } else if (self == A_CRUISE && autoState == A_CRUISE && strcmp(autoNote, "exploring") != 0 && strcmp(autoNote, "path clear") != 0) {
    strlcpy(autoNote, "exploring", sizeof(autoNote));
  }
  applyMotors(l, r);
  return true;
}

unsigned long turnMsFor(float deg) { return (unsigned long)(deg / TURN_DEG_PER_S * 1000); }
void detSet(DetStep st) {
  detStep = st; detStepAt = millis();
  char n[48]; snprintf(n, sizeof(n), "detour: %s", DET_NAMES[st]);
  autoSet(A_DETOUR, n);
}
void startDetour() {
  detourCount++; detoursThisWaypoint++;
  avoidCount++;
  float l = roomCm(1), r = roomCm(2);
  detDir = (r >= l) ? 1 : -1;
  detAngle = 0; detPasses = 0; detSideMs = DET_SIDE_MS;
  applyMotors(0, 0);
  detSet(roomCm(0) < AV_BACKUP_CM ? D_BACKUP : D_TURN_OUT);
  detPasses = 0;
}
float obstacleSideCm() { return distanceNow(detDir > 0 ? 1 : 2); }
void forwardGuarded(int sp) {
  float d = obstacleSideCm();
  int l = sp, r = sp;
  if (d > 0 && d < 15) { if (detDir > 0) r = sp / 2; else l = sp / 2; }
  applyMotors(l, r);
}
bool frontBlocked() { float f = distanceNow(0); return f > 0 && f < AV_STOP_CM; }
void runDetour(unsigned long now) {
  unsigned long dt = now - detStepAt;
  switch (detStep) {
    case D_BACKUP:
      applyMotors(-AUTO_SLOW, -AUTO_SLOW);
      if (dt >= BACKUP_MS) detSet(D_TURN_OUT);
      break;
    case D_TURN_OUT: {
      applyMotors(detDir * AUTO_TURN, -detDir * AUTO_TURN);
      bool clear = dt >= turnMsFor(DET_MIN_DEG) && roomCm(0) > AV_CLEAR_CM;
      if (clear || dt >= turnMsFor(DET_MAX_DEG)) {
        detAngle += dt / 1000.0f * TURN_DEG_PER_S;
        if (detAngle > 170) {
          applyMotors(0, 0); legStart = GeoPt{NAN, NAN}; autoSet(A_NAV_LEG, "boxed in — new leg"); break;
        }
        detSet(D_SIDE);
      }
      break;
    }
    case D_SIDE: {
      if (frontBlocked()) { applyMotors(0, 0); detSet(D_TURN_OUT); break; }
      forwardGuarded(DET_SPEED);
      float side = obstacleSideCm();
      if (side > 0 && side < DET_SIDE_SEEN_CM) detPasses = (int)dt;
      bool clearLongEnough = dt - (unsigned long)detPasses >= DET_SIDE_MARGIN_MS;
      if ((dt >= DET_SIDE_MS && clearLongEnough) || dt >= DET_SIDE_MAX_MS) { detSideMs = dt; detPasses = 0; detSet(D_TURN_BACK); }
      break;
    }
    case D_TURN_BACK:
      applyMotors(-detDir * AUTO_TURN, detDir * AUTO_TURN);
      if (dt >= turnMsFor(detAngle)) { detPasses = 0; detSet(D_PASS); }
      break;
    case D_PASS: {
      if (frontBlocked()) {
        if (detoursThisWaypoint >= MAX_DETOURS_PER_WAYPOINT) { applyMotors(0, 0); legStart = GeoPt{NAN, NAN}; autoSet(A_NAV_LEG, "blocked — new leg"); break; }
        startDetour(); break;
      }
      forwardGuarded(DET_SPEED);
      {
        float side = obstacleSideCm();
        if (side > 0 && side < DET_SIDE_SEEN_CM) detPasses = (int)dt;
        bool goneLongEnough = dt - (unsigned long)detPasses >= DET_MARGIN_MS;
        if ((dt >= DET_PASS_MS && goneLongEnough) || dt >= DET_PASS_MAX_MS) detSet(D_TURN_IN);
      }
      break;
    }
    case D_TURN_IN:
      applyMotors(-detDir * AUTO_TURN, detDir * AUTO_TURN);
      if (dt >= turnMsFor(detAngle)) detSet(D_SIDE_BACK);
      break;
    case D_SIDE_BACK:
      if (frontBlocked()) { applyMotors(0, 0); legStart = GeoPt{NAN, NAN}; autoSet(A_NAV_LEG, "detour done (cut short) — GPS takes over"); break; }
      applyMotors(DET_SPEED, DET_SPEED);
      if (dt >= detSideMs) detSet(D_ALIGN);
      break;
    case D_ALIGN:
      applyMotors(detDir * AUTO_TURN, -detDir * AUTO_TURN);
      if (dt >= turnMsFor(detAngle)) {
        applyMotors(0, 0); legStart = GeoPt{NAN, NAN};
        autoSet(A_NAV_LEG, "detour done — back on the path");
      }
      break;
  }
}

void navStep(unsigned long now) {
  if (autoState == A_DETOUR) { runDetour(now); return; }
  Telemetry t = telemetrySnapshot();
  if (!homeSet) { applyMotors(0, 0); autoSet(A_NO_HOME, "no home yet — needs a GPS fix or SET HOME"); return; }
  if (!goodFix(t)) { applyMotors(0, 0); autoSet(A_NO_GPS, "waiting for a good GPS fix"); return; }
  GeoPt here{t.lat, t.lon};
  GeoPt target = home;
  if (plannerMode != P_TRAIL) {
    int cx, cy; bool inGrid = toCell(here, cx, cy);
    if (inGrid && (!planOk || replanNeeded || now - lastPlanMs > 30000)) doPlan(here);
    if (inGrid && planOk && wpN) {
      while (wpI < wpN - 1 && geoDistM(here, cellToGeo(wpX[wpI], wpY[wpI])) < ARRIVE_M) wpI++;
      target = cellToGeo(wpX[wpI], wpY[wpI]);
    }
  } else {
  if (crumbCount) {
    int nearest = crumbCount - 1; float best = 1e9;
    for (int i = 0; i < crumbCount; i++) { float d = geoDistM(here, crumbs[i]); if (d < best) { best = d; nearest = i; } }
    if (nearest + 1 < crumbCount) { crumbCount = nearest + 1; detoursThisWaypoint = 0; }
  }
  while (crumbCount && geoDistM(here, crumbs[crumbCount - 1]) < ARRIVE_M) { crumbCount--; detoursThisWaypoint = 0; }
  if (crumbCount && detoursThisWaypoint >= MAX_DETOURS_PER_WAYPOINT) {
    crumbCount--; detoursThisWaypoint = 0; snprintf(autoNote, sizeof(autoNote), "waypoint blocked — skipped");
  }
  target = crumbCount ? crumbs[crumbCount - 1] : home;
  }
  float dHome = geoDistM(here, home);
  if (dHome < ARRIVE_M || (autoState == A_ARRIVED && dHome < ARRIVE_M * 2)) {
    applyMotors(0, 0); crumbCount = 0; autoSet(A_ARRIVED, "home reached"); return;
  }
  if (autoState == A_ARRIVED || autoState == A_NO_GPS || autoState == A_NO_HOME || autoState == A_OFF || autoState == A_CRUISE) {
    legStart = GeoPt{NAN, NAN}; replanNeeded = true; autoSet(A_NAV_LEG, "starting first leg");
  }
  if (autoState == A_NAV_TURN) {
    applyMotors(turnDir * AUTO_TURN, -turnDir * AUTO_TURN);
    if (movedMs(now) >= turnForMs || now - autoStateAt >= TURN_MAX_MS) { legStart = GeoPt{NAN, NAN}; avSet(A_NAV_LEG, "aimed — driving leg"); }
    return;
  }
  if (isnan(legStart.lat)) { legStart = here; autoStateAt = now; }
  if (!cruiseStep(NAV_CRUISE, A_NAV_LEG)) return;
  if (now - autoStateAt < LEG_MS) return;
  float moved = geoDistM(legStart, here);
  float tb = geoBearing(here, target);
  if (moved < LEG_MIN_M) {
    if (++stuckLegs >= 2) {
      stuckLegs = 0; turnDir = (roomCm(2) >= roomCm(1)) ? 1 : -1;
      avoidDeg = 90; avChecks = 0; avRounds = 0;
      resumeState = A_NAV_LEG; avSet(A_BACKUP, "not moving — reversing and turning");
    } else { legStart = here; autoStateAt = now; snprintf(autoNote, sizeof(autoNote), "short leg (%.1f m) — again", moved); }
    return;
  }
  stuckLegs = 0;
  lastHeading = geoBearing(legStart, here);
  float err = angleDiff(tb, lastHeading);
  if (fabsf(err) <= HEADING_OK_DEG) { legStart = here; autoStateAt = now; snprintf(autoNote, sizeof(autoNote), "on course (%.0f° off) — %.0f m to go", err, geoDistM(here, home)); publishState(); return; }
  turnDir = err > 0 ? 1 : -1;
  turnForMs = (unsigned long)(fabsf(err) / TURN_DEG_PER_S * 1000);
  char n[48]; snprintf(n, sizeof(n), "turning %s %.0f°", err > 0 ? "right" : "left", fabsf(err));
  applyMotors(0, 0); avSet(A_NAV_TURN, n);
}

void autonomyStop() { motorKick = false; if (autoState != A_OFF) { autoSet(A_OFF, "manual control"); } }

// Called 25 times a second in AUTONOMOUS or RETURN mode
void autonomyUpdate(const char* mode, bool allowed) {
  unsigned long now = millis();
  static unsigned long lastTick = 0;
  if (now - lastTick < 40) return;
  lastTick = now;
  if (!allowed) { motorKick = false; applyMotors(0, 0); return; }
  bool ret = strcmp(mode, "RETURN") == 0;
  if (autoState == A_OFF) autoSet(ret ? A_NAV_LEG : A_CRUISE, ret ? "returning home" : "exploring");
  if (!ret && (autoState == A_NAV_LEG || autoState == A_NAV_TURN || autoState == A_ARRIVED || autoState == A_NO_GPS || autoState == A_NO_HOME || autoState == A_DETOUR))
    autoSet(A_CRUISE, "exploring");
  motorKick = autoState == A_BACKUP || autoState == A_TURN || autoState == A_NAV_TURN;
  if (runAvoid(now)) { motorKick = autoState == A_BACKUP || autoState == A_TURN; return; }
  if (ret) navStep(now);
  else cruiseStep(AUTO_CRUISE, A_CRUISE);
}

void autoReport(AutoReport& r) {
  strlcpy(r.state, AUTO_NAMES[autoState], sizeof(r.state)); strlcpy(r.note, autoNote, sizeof(r.note));
  r.homeSet = homeSet; r.homeLat = home.lat; r.homeLon = home.lon;
  r.distHomeM = lastDistHome; r.bearingHome = lastBearing; r.heading = lastHeading; r.crumbs = crumbCount; r.avoids = avoidCount;
  r.planner = PLANNER_NAMES[plannerMode]; r.planOk = planOk; r.planWps = wpN - wpI; r.planLenM = curPlan.lengthM;
  r.planExpanded = curPlan.expanded; r.planUs = planUs; r.replans = replans; r.blocked = planner::countBlocked();
}
