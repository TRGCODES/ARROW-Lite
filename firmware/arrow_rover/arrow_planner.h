#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#if defined(ESP_PLATFORM)
#include "esp_heap_caps.h"
static inline uint32_t* palloc32(size_t words) {
  uint32_t* p = (uint32_t*)heap_caps_malloc(words * 4, MALLOC_CAP_32BIT);
  if (!p) p = (uint32_t*)heap_caps_malloc(words * 4, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  return p;
}
static inline void pfree32(uint32_t* p) { heap_caps_free(p); }
#else
static inline uint32_t* palloc32(size_t words) { return (uint32_t*)malloc(words * 4); }
static inline void pfree32(uint32_t* p) { free(p); }
#endif

// A* / Greedy route planner on a 41 x 41 grid the rover builds while driving
namespace planner {

const int   N = 41;
const int   C0 = N / 2;
const float CELL_M = 3.0f;
const int   MAX_PATH = 200;
enum Cell : uint8_t { UNKNOWN = 0, FREE = 1, BLOCKED = 2 };
enum Algo : uint8_t { ASTAR = 0, GREEDY = 1 };
const uint16_t C_FREE = 5, C_FREE_D = 7, C_UNK = 15, C_UNK_D = 21;
typedef uint8_t Grid[N][N];

Grid grid;

struct Result {
  bool ok = false;
  Algo algo = ASTAR;
  int pathLen = 0;
  int8_t px[MAX_PATH], py[MAX_PATH];
  int expanded = 0;
  float lengthM = 0;
  int unknownCells = 0;
};

inline bool inside(int x, int y) { return x >= 0 && y >= 0 && x < N && y < N; }
inline void clear(Grid g = grid) { memset(g, 0, sizeof(Grid)); }
inline void mark(int x, int y, Cell c, Grid g = grid) {
  if (!inside(x, y)) return;
  if (c == FREE) g[y][x] = FREE;
  else if (c == BLOCKED && g[y][x] != FREE) g[y][x] = BLOCKED;
}
inline void forceBlock(int x, int y, Grid g = grid) { if (inside(x, y)) g[y][x] = BLOCKED; }
inline int countBlocked(const Grid g = grid) { int n = 0; for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) n += g[y][x] == BLOCKED; return n; }
inline uint16_t octile5(int ax, int ay, int bx, int by) {
  int dx = ax > bx ? ax - bx : bx - ax, dy = ay > by ? ay - by : by - ay;
  int mn = dx < dy ? dx : dy, mx = dx < dy ? dy : dx;
  return (uint16_t)(5 * (mx - mn) + 7 * mn);
}

static volatile uint32_t* CW = nullptr;
static volatile uint32_t* HP = nullptr;
static int heapN = 0;
static uint8_t curAlgo = ASTAR; static int goalX = 0, goalY = 0;
int lastErr = 0;
const unsigned WORK_BYTES = N * N * 8;
static const int DX[8] = { 1, -1, 0, 0, 1, 1, -1, -1 }, DY[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
static inline uint32_t gOf(int i) { return CW[i] & 0xFFFF; }
static inline int stOf(int i) { return (CW[i] >> 19) & 3; }
static inline int dirOf(int i) { return (CW[i] >> 16) & 7; }
static inline int posOf(int i) { return CW[i] >> 21; }
static inline void setG(int i, uint32_t g) { CW[i] = (CW[i] & ~0xFFFFu) | (g & 0xFFFF); }
static inline void setSt(int i, int st) { CW[i] = (CW[i] & ~(3u << 19)) | ((uint32_t)st << 19); }
static inline void setDir(int i, int d) { CW[i] = (CW[i] & ~(7u << 16)) | ((uint32_t)d << 16); }
static inline void setPos(int i, int p) { CW[i] = (CW[i] & 0x1FFFFFu) | ((uint32_t)p << 21); }
static inline uint32_t fOf(int i) {
  uint32_t h = octile5(i % N, i / N, goalX, goalY);
  return curAlgo == ASTAR ? gOf(i) + h : h;
}
static inline void hSet(int slot, int idx) { HP[slot] = idx; setPos(idx, slot); }
static void hUp(int i) {
  int idx = HP[i]; uint32_t f = fOf(idx);
  while (i > 0) { int p = (i - 1) / 2; if (fOf(HP[p]) <= f) break; hSet(i, HP[p]); i = p; }
  hSet(i, idx);
}
static void hDown(int i) {
  int idx = HP[i]; uint32_t f = fOf(idx);
  for (;;) {
    int l = 2 * i + 1, r = l + 1, m = -1; uint32_t fm = f;
    if (l < heapN) { uint32_t fl = fOf(HP[l]); if (fl < fm) { m = l; fm = fl; } }
    if (r < heapN) { uint32_t fr = fOf(HP[r]); if (fr < fm) { m = r; fm = fr; } }
    if (m < 0) break;
    hSet(i, HP[m]); i = m;
  }
  hSet(i, idx);
}
static void hPush(int idx) { hSet(heapN, idx); hUp(heapN++); }
static int  hPop() { int top = HP[0]; heapN--; if (heapN) { hSet(0, HP[heapN]); hDown(0); } return top; }

inline bool plan(Algo algo, int sx, int sy, int gx, int gy, Result& r, const Grid g = grid) {
  r = Result(); r.algo = algo; lastErr = 0;
  if (!inside(sx, sy) || !inside(gx, gy)) { lastErr = 1; return false; }
  CW = palloc32(N * N); HP = palloc32(N * N);
  if (!CW || !HP) { if (CW) pfree32((uint32_t*)CW); if (HP) pfree32((uint32_t*)HP); CW = HP = nullptr; lastErr = 2; return false; }
  curAlgo = algo; goalX = gx; goalY = gy; heapN = 0;
  for (int i = 0; i < N * N; i++) CW[i] = 0xFFFF;
  int s = sy * N + sx, goal = gy * N + gx;
  setG(s, 0); setSt(s, 1); hPush(s);
  while (heapN) {
    int cur = hPop(); setSt(cur, 2); r.expanded++;
    if (cur == goal) break;
    int cx = cur % N, cy = cur / N;
    for (int k = 0; k < 8; k++) {
      int nx = cx + DX[k], ny = cy + DY[k];
      if (!inside(nx, ny) || g[ny][nx] == BLOCKED) continue;
      if (k >= 4 && (g[cy][nx] == BLOCKED || g[ny][cx] == BLOCKED)) continue;
      int ni = ny * N + nx;
      int st = stOf(ni);
      if (st == 2) continue;
      bool fr = g[ny][nx] == FREE;
      uint32_t ng = gOf(cur) + (k >= 4 ? (fr ? C_FREE_D : C_UNK_D) : (fr ? C_FREE : C_UNK));
      if (ng < gOf(ni) && ng < 0xFFFF) {
        setG(ni, ng); setDir(ni, k);
        if (st == 1) hUp(posOf(ni)); else { setSt(ni, 1); hPush(ni); }
      }
    }
  }
  bool found = stOf(goal) == 2;
  if (found) {
    int16_t tmp[MAX_PATH]; int n = 0;
    for (int c = goal; n < MAX_PATH; ) {
      tmp[n++] = c; if (c == s) break;
      int d = dirOf(c); c = c - DX[d] - DY[d] * N;
    }
    r.pathLen = n;
    for (int i = 0; i < n; i++) {
      int c = tmp[n - 1 - i]; r.px[i] = c % N; r.py[i] = c / N;
      if (i) r.lengthM += octile5(r.px[i - 1], r.py[i - 1], r.px[i], r.py[i]) / 5.0f * CELL_M;
      if (g[r.py[i]][r.px[i]] == UNKNOWN) r.unknownCells++;
    }
    r.ok = true;
  }
  pfree32((uint32_t*)CW); pfree32((uint32_t*)HP); CW = HP = nullptr;
  if (!found) lastErr = 3;
  return found;
}

inline int waypoints(const Result& r, int16_t* wx, int16_t* wy, int maxW) {
  int n = 0;
  for (int i = 1; i < r.pathLen && n < maxW; i++) {
    bool last = i == r.pathLen - 1;
    if (!last) {
      int d1x = r.px[i] - r.px[i - 1], d1y = r.py[i] - r.py[i - 1], d2x = r.px[i + 1] - r.px[i], d2y = r.py[i + 1] - r.py[i];
      if (d1x == d2x && d1y == d2y) continue;
    }
    wx[n] = r.px[i]; wy[n] = r.py[i]; n++;
  }
  return n;
}

}
