// Wi-Fi: remembers up to 6 networks; opens a setup hotspot (192.168.4.1) when none is in range
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include "esp_system.h"

#ifndef SETUP_AP_PASSWORD
#define SETUP_AP_PASSWORD "arrow1234"
#endif

namespace arrownet {

const int    MAX_NETS      = 6;
static const char* NVS_NS  = "arrownet";
const uint32_t DR_WINDOW_MS = 4000;

struct Net { String ssid, pass; };

static Net    nets[MAX_NETS + 1];
static int    netCount = 0;
static String curSsid, curPass;
static const char* devName = "ARROW";
static const char* apName  = "ARROW-Setup";
static bool   drArmed = false;
static void (*portalBlink)(bool) = nullptr;
static String builtinSsid, builtinPass;

static void setBuiltin(const char* s, const char* p) { builtinSsid = s ? s : ""; builtinPass = p ? p : ""; builtinSsid.trim(); }

static void loadNets() {
  Preferences p; p.begin(NVS_NS, true);
  netCount = constrain((int)p.getUChar("n", 0), 0, MAX_NETS);
  for (int i = 0; i < netCount; i++) {
    char k[4]; snprintf(k, sizeof(k), "s%d", i); nets[i].ssid = p.getString(k, "");
    snprintf(k, sizeof(k), "p%d", i);             nets[i].pass = p.getString(k, "");
  }
  p.end();
  int w = 0;
  for (int i = 0; i < netCount; i++) if (nets[i].ssid.length()) nets[w++] = nets[i];
  netCount = w;
}

static void saveNets() {
  Preferences p; p.begin(NVS_NS, false);
  p.putUChar("n", (uint8_t)netCount);
  for (int i = 0; i < MAX_NETS; i++) {
    char ks[4], kp[4]; snprintf(ks, sizeof(ks), "s%d", i); snprintf(kp, sizeof(kp), "p%d", i);
    if (i < netCount) { p.putString(ks, nets[i].ssid); p.putString(kp, nets[i].pass); }
    else { p.remove(ks); p.remove(kp); }
  }
  p.end();
}

static void rememberNet(const String& ssid, const String& pass) {
  if (!ssid.length()) return;
  int at = -1;
  for (int i = 0; i < netCount; i++) if (nets[i].ssid == ssid) { at = i; break; }
  if (at == 0 && nets[0].pass == pass) return;
  if (at < 0) { at = min(netCount, MAX_NETS - 1); if (netCount < MAX_NETS) netCount++; }
  for (int i = at; i > 0; i--) nets[i] = nets[i - 1];
  nets[0].ssid = ssid; nets[0].pass = pass;
  saveNets();
}

static void forgetNet(int idx) {
  if (idx < 0 || idx >= netCount) return;
  for (int i = idx; i < netCount - 1; i++) nets[i] = nets[i + 1];
  netCount--; saveNets();
}

static int knownNets(Net* out) {
  int n = 0;
  for (int i = 0; i < netCount; i++) out[n++] = nets[i];
  const String& s = builtinSsid;
  if (s.length() && s != "your-wifi-name") {
    bool dup = false; for (int i = 0; i < n; i++) if (out[i].ssid == s) dup = true;
    if (!dup) { out[n].ssid = s; out[n].pass = builtinPass; n++; }
  }
  return n;
}

static bool takeOpenRequest() {
  Preferences p; p.begin(NVS_NS, false);
  bool want = p.getBool("open", false);
  if (want) p.putBool("open", false);
  esp_reset_reason_t r = esp_reset_reason();
  bool userReset = (r == ESP_RST_EXT || r == ESP_RST_POWERON);
  bool dr = userReset && p.getBool("dr", false);
  if (dr) { p.putBool("dr", false); want = true; Serial.println("[wifi] double reset → opening the setup Wi-Fi"); }
  else if (userReset) { p.putBool("dr", true); drArmed = true; }
  else if (p.getBool("dr", false)) p.putBool("dr", false);
  p.end();
  return want;
}

static void tick() {
  if (drArmed && millis() > DR_WINDOW_MS) {
    drArmed = false;
    Preferences p; p.begin(NVS_NS, false); p.putBool("dr", false); p.end();
  }
}

static void openSetupAndRestart() {
  Preferences p; p.begin(NVS_NS, false); p.putBool("open", true); p.end();
  Serial.println("[wifi] restarting into Wi-Fi setup…");
  delay(300); ESP.restart();
}

static bool waitJoin(uint32_t ms) {
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < ms) { delay(100); tick(); }
  return WiFi.status() == WL_CONNECTED;
}

static bool joinBestKnown(uint32_t perNetMs = 12000, bool verbose = true) {
  Net known[MAX_NETS + 1]; int nk = knownNets(known);
  if (!nk) { if (verbose) Serial.println("[wifi] no Wi-Fi saved yet"); return false; }
  int found = WiFi.scanNetworks(false, false);
  tick();
  int order[MAX_NETS + 1], rssi[MAX_NETS + 1], no = 0;
  for (int k = 0; k < nk; k++) {
    int best = -1000;
    for (int i = 0; i < found; i++) if (WiFi.SSID(i) == known[k].ssid && WiFi.RSSI(i) > best) best = WiFi.RSSI(i);
    if (best > -1000) { order[no] = k; rssi[no] = best; no++; }
  }
  WiFi.scanDelete();
  if (verbose) Serial.printf("[wifi] %d network(s) around, %d of them known\n", found < 0 ? 0 : found, no);
  for (int j = 0; j < no; j++) {
    const Net& n = known[order[j]];
    if (verbose) Serial.printf("[wifi] joining \"%s\" (%d dBm)…\n", n.ssid.c_str(), rssi[j]);
    WiFi.begin(n.ssid.c_str(), n.pass.c_str());
    if (waitJoin(perNetMs)) {
      curSsid = n.ssid; curPass = n.pass;
      rememberNet(n.ssid, n.pass);
      return true;
    }
    if (verbose) Serial.printf("[wifi] \"%s\" did not accept (wrong password?)\n", n.ssid.c_str());
    WiFi.disconnect(); delay(100);
  }
  return false;
}

static WebServer* web = nullptr;
static DNSServer* dns = nullptr;
static String scanHtml;
static String msg;
static bool   restartSoon = false; static uint32_t restartAt = 0;

static String htmlEsc(const String& s) {
  String o; o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;";
    else if (c == '"') o += "&quot;"; else if (c == '\'') o += "&#39;"; else o += c;
  }
  return o;
}

static void doScan() {
  int n = WiFi.scanNetworks(false, false);
  scanHtml = "";
  String seen = "\n";
  for (int i = 0; i < n; i++) {
    int best = -1;
    for (int j = 0; j < n; j++) {
      if (!WiFi.SSID(j).length() || seen.indexOf("\n" + WiFi.SSID(j) + "\n") >= 0) continue;
      if (best < 0 || WiFi.RSSI(j) > WiFi.RSSI(best)) best = j;
    }
    if (best < 0) break;
    String s = WiFi.SSID(best); seen += s + "\n";
    int r = WiFi.RSSI(best);
    const char* bars = r > -55 ? "▂▄▆█" : r > -67 ? "▂▄▆" : r > -78 ? "▂▄" : "▂";
    scanHtml += "<option value=\"" + htmlEsc(s) + "\">" + htmlEsc(s) + "  " + bars +
                (WiFi.encryptionType(best) == WIFI_AUTH_OPEN ? "  (open)" : "") + "</option>";
  }
  WiFi.scanDelete();
}

static void sendPage() {
  String h;
  h.reserve(5000);
  h += F("<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
         "<title>ARROW Wi-Fi setup</title><style>"
         "body{font-family:system-ui,sans-serif;background:#0f1419;color:#e6e9ee;margin:0;padding:18px;max-width:520px}"
         "h1{font-size:20px;margin:0 0 4px}small,.m{color:#9aa4b2}.c{background:#1a2129;border-radius:10px;padding:14px;margin:12px 0}"
         "label{display:block;margin:10px 0 4px;font-size:14px}select,input{width:100%;box-sizing:border-box;padding:11px;font-size:16px;"
         "border-radius:8px;border:1px solid #39424e;background:#0f1419;color:#e6e9ee}"
         "button,.b{display:inline-block;margin-top:12px;padding:11px 16px;font-size:16px;border:0;border-radius:8px;background:#f28c28;color:#111;"
         "text-decoration:none;font-weight:600}.g{background:#39424e;color:#e6e9ee}.r{color:#ff8b8b}.ok{color:#7ee08a}"
         "li{margin:6px 0}a.x{color:#ff8b8b;margin-left:8px}</style></head><body>");
  h += "<h1>" + String(devName) + " &mdash; Wi-Fi setup</h1><small>Setup Wi-Fi: " + String(apName) + " &middot; 192.168.4.1</small>";
  if (msg.length()) h += "<div class=c>" + msg + "</div>";
  h += F("<div class=c><form method=post action=/save>"
         "<label>Wi-Fi network</label><select name=pick onchange=\"document.getElementById('s').value=this.value\">"
         "<option value=''>&mdash; pick from the list &mdash;</option>");
  h += scanHtml;
  h += F("</select><label>&hellip;or type the name</label><input id=s name=ssid autocomplete=off autocapitalize=off>"
         "<label>Password</label><input name=pass type=password autocomplete=off>"
         "<label><input type=checkbox style='width:auto' onclick=\"var p=document.getElementsByName('pass')[0];p.type=this.checked?'text':'password'\"> show password</label>"
         "<button>Save &amp; connect</button> <a class='b g' href=/rescan>Scan again</a></form></div>");
  h += "<div class=c><b>Saved networks</b> <small>(newest first, max " + String(MAX_NETS) + ")</small><ul>";
  if (!netCount) h += "<li class=m>none yet</li>";
  for (int i = 0; i < netCount; i++)
    h += "<li>" + htmlEsc(nets[i].ssid) + "<a class=x href='/forget?i=" + String(i) + "'>forget</a></li>";
  if (builtinSsid.length() && builtinSsid != "your-wifi-name") h += "<li class=m>" + htmlEsc(builtinSsid) + " (built in, from secrets.h)</li>";
  h += F("</ul></div><div class=c><small><b>College Wi-Fi with a Sophos login will not work</b> (the board cannot log in to a web page). "
         "Turn on your laptop's <b>Mobile hotspot</b> (it shares the college Wi-Fi after you log in on the laptop) "
         "or your phone's hotspot, and save that hotspot here.<br><br>Change Wi-Fi later: press the reset button twice within 4 s.</small></div>"
         "<a class='b g' href=/exit>Close setup &amp; restart</a></body></html>");
  web->sendHeader("Cache-Control", "no-store");
  web->send(200, "text/html", h);
}

static void redirectHome() { web->sendHeader("Location", "http://192.168.4.1/", true); web->send(302, "text/plain", ""); }

static void handleSave() {
  String ssid = web->arg("ssid"); ssid.trim();
  if (!ssid.length()) ssid = web->arg("pick");
  String pass = web->arg("pass");
  if (!ssid.length()) { msg = "<span class=r>Pick or type a Wi-Fi name.</span>"; redirectHome(); return; }
  if (pass.length() && pass.length() < 8) { msg = "<span class=r>A Wi-Fi password has at least 8 characters.</span>"; redirectHome(); return; }
  Serial.printf("[wifi] trying \"%s\" from the setup page…\n", ssid.c_str());
  WiFi.begin(ssid.c_str(), pass.c_str());
  if (waitJoin(15000)) {
    curSsid = ssid; curPass = pass; rememberNet(ssid, pass);
    String ip = WiFi.localIP().toString();
    Serial.printf("[wifi] joined \"%s\", IP %s — saved, restarting\n", ssid.c_str(), ip.c_str());
    msg = "<span class=ok>Connected to <b>" + htmlEsc(ssid) + "</b> (IP " + ip + ") and saved.</span><br>"
          "The " + String(devName) + " restarts now and joins it by itself. You can leave this setup Wi-Fi.";
    restartSoon = true; restartAt = millis() + 4000;
  } else {
    WiFi.disconnect();
    msg = "<span class=r>Could not join <b>" + htmlEsc(ssid) + "</b>. Check the password, and that the network is 2.4 GHz "
          "(ESP32 cannot see 5 GHz Wi-Fi). On a laptop/phone hotspot pick the 2.4 GHz band.</span>";
  }
  sendPage();
}

static void portal() {
  Serial.printf("\n[wifi] SETUP Wi-Fi OPEN: join \"%s\" (password %s) → page opens, or go to http://192.168.4.1\n",
                apName, SETUP_AP_PASSWORD);
  WiFi.disconnect(true); delay(200);
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apName, SETUP_AP_PASSWORD);
  WiFi.setTxPower(WIFI_POWER_15dBm);
  delay(300);
  doScan();
  dns = new DNSServer(); dns->setErrorReplyCode(DNSReplyCode::NoError); dns->start(53, "*", WiFi.softAPIP());
  web = new WebServer(80);
  web->on("/", HTTP_GET, sendPage);
  web->on("/save", HTTP_POST, handleSave);
  web->on("/rescan", HTTP_GET, []() { doScan(); msg = ""; redirectHome(); });
  web->on("/forget", HTTP_GET, []() { forgetNet(web->arg("i").toInt()); msg = "Forgotten."; redirectHome(); });
  web->on("/exit", HTTP_GET, []() { web->send(200, "text/html", "<meta name=viewport content='width=device-width'>Restarting…"); restartSoon = true; restartAt = millis() + 1000; });
  web->onNotFound(redirectHome);
  web->begin();

  uint32_t lastTry = millis(), lastBlink = 0; bool led = false;
  while (true) {
    dns->processNextRequest();
    web->handleClient();
    tick();
    if (portalBlink && millis() - lastBlink > 250) { lastBlink = millis(); led = !led; portalBlink(led); }
    if (restartSoon && millis() > restartAt) { delay(200); ESP.restart(); }
    if (!restartSoon && WiFi.softAPgetStationNum() == 0 && millis() - lastTry > 30000) {
      lastTry = millis();
      if (joinBestKnown(10000, false)) {
        Serial.printf("[wifi] found known Wi-Fi \"%s\" — leaving setup, restarting\n", curSsid.c_str());
        delay(300); ESP.restart();
      }
      doScan();
    }
    if (Serial.available()) { int c = Serial.read(); if (c == 'X' || c == 'x') { Serial.println("[wifi] setup closed from serial"); delay(100); ESP.restart(); } }
    delay(2);
  }
}

static void begin(const char* device, const char* setupApName, const char* hostname, void (*blink)(bool) = nullptr) {
  devName = device; apName = setupApName; portalBlink = blink;
  loadNets();
  bool forceSetup = takeOpenRequest();
  WiFi.persistent(false);
  if (hostname) WiFi.setHostname(hostname);
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_15dBm);
  if (!forceSetup) {
    Serial.print("[wifi] known networks:");
    Net k[MAX_NETS + 1]; int nk = knownNets(k);
    for (int i = 0; i < nk; i++) Serial.printf(" \"%s\"", k[i].ssid.c_str());
    Serial.println(nk ? "" : " none");
    if (joinBestKnown()) {
      Serial.printf("[wifi] connected to \"%s\"  IP %s  RSSI %d dBm  (double reset = change Wi-Fi)\n",
                    curSsid.c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
      return;
    }
    Serial.println("[wifi] no known Wi-Fi in range");
  }
  portal();
}

static bool rejoin() {
  WiFi.disconnect(); delay(100);
  bool ok = joinBestKnown(10000, true);
  if (!ok && curSsid.length()) WiFi.begin(curSsid.c_str(), curPass.c_str());
  return ok;
}

static const String& ssid() { return curSsid; }
static const String& pass() { return curPass; }

}
