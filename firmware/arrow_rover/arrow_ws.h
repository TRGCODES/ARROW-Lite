#pragma once
#include <WiFi.h>
#include <lwip/sockets.h>
#include <errno.h>
#include "mbedtls/sha1.h"
#include "base64.h"

const uint16_t WS_PORT = 81;
const int      WS_MAX = 2;
const unsigned long WS_IDLE_DROP_MS = 7000;
const unsigned long WS_STALL_DROP_MS = 10000;
const size_t   WS_BUF = 1100;
const size_t   WS_TXQ = 3072;

struct WsConn {
  WiFiClient c;
  bool used = false, open = false;
  String req;
  uint8_t buf[WS_BUF + 1]; size_t len = 0;
  unsigned long since = 0, lastRx = 0, lastTxProgress = 0;
  uint32_t rxFrames = 0, skipped = 0;
  uint32_t plSent = 0; unsigned long plAt = 0;
  uint8_t tx[WS_TXQ]; size_t txLen = 0;
};
WiFiServer wsServer(WS_PORT);
WsConn wsc[WS_MAX];
typedef void (*WsTextHandler)(int idx, char* txt, size_t n);
WsTextHandler wsOnText = nullptr;
uint32_t wsAccepted = 0, wsDropped = 0, wsSkippedFrames = 0;
const char* wsLastDropWhy = "";

// Small WebSocket server on port 81 for the fast direct link
void wsBegin() { wsServer.begin(); wsServer.setNoDelay(true); }

int wsOpenCount() { int n = 0; for (int i = 0; i < WS_MAX; i++) if (wsc[i].open) n++; return n; }

static void wsClose(int i, const char* why) {
  if (!wsc[i].used) return;
  if (wsc[i].open) {
    uint8_t f[2] = {0x88, 0x00}; int fd = wsc[i].c.fd();
    if (fd >= 0) send(fd, f, 2, MSG_DONTWAIT);
  }
  wsc[i].c.stop();
  if (wsc[i].open) { wsDropped++; wsLastDropWhy = why; Serial.printf("[ws] client %d closed (%s)\n", i, why); }
  wsc[i].used = wsc[i].open = false; wsc[i].len = 0; wsc[i].req = ""; wsc[i].txLen = 0;
}

static bool wsFlush(int i) {
  WsConn& k = wsc[i];
  if (!k.txLen) { k.lastTxProgress = millis(); return true; }
  int fd = k.c.fd();
  if (fd < 0) { wsClose(i, "socket gone"); return false; }
  while (k.txLen) {
    int n = send(fd, k.tx, k.txLen, MSG_DONTWAIT);
    if (n > 0) {
      memmove(k.tx, k.tx + n, k.txLen - n); k.txLen -= n; k.lastTxProgress = millis();
    } else {
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOMEM)) break;
      wsClose(i, "send error"); return false;
    }
  }
  if (k.txLen && millis() - k.lastTxProgress > WS_STALL_DROP_MS) { wsClose(i, "send stalled"); return false; }
  return true;
}

bool wsSendFrame(int i, uint8_t opcode, const char* data, size_t n, bool essential = true) {
  WsConn& k = wsc[i];
  if (!k.open) return false;
  size_t h = n < 126 ? 2 : 4;
  if (n > 0xFFFF) return false;
  size_t room = WS_TXQ - k.txLen;
  if (h + n > room || (!essential && k.txLen > WS_TXQ / 2)) {
    k.skipped++; wsSkippedFrames++;
    if (essential) { wsClose(i, "send queue full"); }
    return false;
  }
  uint8_t* o = k.tx + k.txLen;
  o[0] = 0x80 | opcode;
  if (n < 126) o[1] = (uint8_t)n; else { o[1] = 126; o[2] = (n >> 8) & 0xFF; o[3] = n & 0xFF; }
  memcpy(o + h, data, n);
  if (!k.txLen) k.lastTxProgress = millis();
  k.txLen += h + n;
  return wsFlush(i);
}
bool wsSendText(int i, const String& s, bool essential = true) { return wsSendFrame(i, 0x1, s.c_str(), s.length(), essential); }
void wsBroadcast(const String& s) { for (int i = 0; i < WS_MAX; i++) if (wsc[i].open) wsSendText(i, s, false); }

static String wsAcceptKey(const String& key) {
  String s = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  uint8_t h[20];
  mbedtls_sha1((const unsigned char*)s.c_str(), s.length(), h);
  return base64::encode(h, 20);
}

static void wsHandshake(int i) {
  WsConn& k = wsc[i];
  while (k.c.available() && k.req.length() < 2048) k.req += (char)k.c.read();
  int end = k.req.indexOf("\r\n\r\n");
  if (end < 0) {
    if (millis() - k.since > 3000 || k.req.length() >= 2048) { k.c.stop(); k.used = false; k.req = ""; }
    return;
  }
  String lower = k.req; lower.toLowerCase();
  int p = lower.indexOf("sec-websocket-key:");
  if (p < 0) {
    k.c.print("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n");
    k.c.print("{\"arrow\":\"rover\",\"ws\":\"connect with a WebSocket to this address\"}");
    k.c.stop(); k.used = false; k.req = ""; return;
  }
  int e = k.req.indexOf("\r\n", p);
  String key = k.req.substring(p + 18, e); key.trim();
  String resp = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ";
  resp += wsAcceptKey(key); resp += "\r\n\r\n";
  memcpy(k.tx, resp.c_str(), resp.length()); k.txLen = resp.length();
  k.open = true; k.req = ""; k.len = 0; k.lastRx = millis(); k.rxFrames = 0; k.skipped = 0; k.lastTxProgress = millis();
  k.plSent = 0;
  wsAccepted++;
  Serial.printf("[ws] client %d connected from %s\n", i, k.c.remoteIP().toString().c_str());
  wsFlush(i);
}

static void wsParse(int i) {
  WsConn& k = wsc[i];
  for (;;) {
    if (k.len < 2) return;
    uint8_t b0 = k.buf[0], b1 = k.buf[1];
    bool fin = b0 & 0x80; uint8_t op = b0 & 0x0F; bool masked = b1 & 0x80;
    size_t plen = b1 & 0x7F, h = 2;
    if (plen == 126) { if (k.len < 4) return; plen = ((size_t)k.buf[2] << 8) | k.buf[3]; h = 4; }
    else if (plen == 127) { wsClose(i, "frame too big"); return; }
    if (masked) h += 4;
    if (h + plen > WS_BUF) { wsClose(i, "frame too big"); return; }
    if (k.len < h + plen) return;
    uint8_t* pay = k.buf + h;
    if (masked) { const uint8_t* m = k.buf + h - 4; for (size_t j = 0; j < plen; j++) pay[j] ^= m[j & 3]; }
    k.lastRx = millis(); k.rxFrames++;
    if (op == 0x8) { wsClose(i, "closed by dashboard"); return; }
    else if (op == 0x9) { wsSendFrame(i, 0xA, (const char*)pay, plen); }
    else if (op == 0x1 && fin && wsOnText) {
      char saved = pay[plen]; pay[plen] = 0;
      wsOnText(i, (char*)pay, plen);
      if (!wsc[i].open) return;
      pay[plen] = saved;
    } else if (op != 0xA && !(op == 0x1 && fin)) { wsClose(i, "fragmented / binary frame"); return; }
    size_t used = h + plen;
    memmove(k.buf, k.buf + used, k.len - used);
    k.len -= used;
  }
}

void wsLoop() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  WiFiClient nc = wsServer.accept();
#else
  WiFiClient nc = wsServer.available();
#endif
  if (nc) {
    int slot = -1;
    for (int i = 0; i < WS_MAX; i++) if (!wsc[i].used) { slot = i; break; }
    if (slot < 0) {
      unsigned long oldest = ULONG_MAX;
      for (int i = 0; i < WS_MAX; i++) if (wsc[i].lastRx < oldest) { oldest = wsc[i].lastRx; slot = i; }
      wsClose(slot, "replaced by a new dashboard");
    }
    wsc[slot].c = nc; wsc[slot].c.setNoDelay(true);
    wsc[slot].used = true; wsc[slot].open = false; wsc[slot].req = ""; wsc[slot].len = 0; wsc[slot].txLen = 0;
    wsc[slot].since = millis(); wsc[slot].lastRx = millis();
  }
  for (int i = 0; i < WS_MAX; i++) {
    WsConn& k = wsc[i];
    if (!k.used) continue;
    if (!k.c.connected() && !k.c.available()) {
      if (k.open) wsClose(i, "dashboard went away"); else { k.c.stop(); k.used = false; }
      continue;
    }
    if (!k.open) { wsHandshake(i); continue; }
    if (!wsFlush(i)) continue;
    while (k.c.available() && k.len < WS_BUF) {
      int n = k.c.read(k.buf + k.len, WS_BUF - k.len);
      if (n <= 0) break;
      k.len += n;
      wsParse(i);
      if (!k.open) break;
    }
    if (k.open && millis() - k.lastRx > WS_IDLE_DROP_MS) wsClose(i, "silent");
  }
}
