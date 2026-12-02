const FB_APP_URL = "https://www.gstatic.com/firebasejs/12.19.0/firebase-app.js";
const FB_DB_URL = "https://www.gstatic.com/firebasejs/12.19.0/firebase-database.js";

const firebaseConfig = window.ARROW_FIREBASE || null;

const $ = id => document.getElementById(id);
const cloud = { ready: false, loading: false, db: null, api: null, listeners: [], tries: 0, lastErr: "" };
function fbAttach(l) {
  const { ref, onValue, query, limitToLast } = cloud.api;
  let r = ref(cloud.db, l.path); if (l.last) r = query(r, limitToLast(l.last));
  onValue(r, l.cb, l.onErr || (e => console.warn("Firebase listener", l.path, e)));
}
function fbListen(path, cb, onErr, last) { const l = { path, cb, onErr, last }; cloud.listeners.push(l); if (cloud.ready) fbAttach(l); }
function fbSet(path, val) {
  if (!cloud.ready) return Promise.reject(new Error("cloud not loaded (weak or no internet)"));
  return cloud.api.set(cloud.api.ref(cloud.db, path), val);
}
// Connect to Firebase using web/firebase-config.js
async function loadCloud() {
  if (cloud.ready || cloud.loading) return;
  if (!firebaseConfig) {
    setConnection("error", "CLOUD OFF"); $("connectionPill").classList.add("cloud-off");
    $("networkStatus").textContent = "CLOUD OFF"; $("networkStatusText").textContent = "No firebase-config.js — the direct link carries everything";
    return;
  }
  cloud.loading = true; cloud.tries++;
  try {
    const ctrl = new AbortController(); const t = setTimeout(() => ctrl.abort(), 6000);
    await fetch(FB_APP_URL, { mode: "no-cors", cache: "no-store", signal: ctrl.signal }); clearTimeout(t);
    const race = (p, ms) => Promise.race([p, new Promise((_, rej) => setTimeout(() => rej(new Error("timeout")), ms))]);
    const [appM, dbM] = await race(Promise.all([import(FB_APP_URL), import(FB_DB_URL)]), 20000);
    const app = appM.initializeApp(firebaseConfig);
    cloud.db = dbM.getDatabase(app); cloud.api = dbM; cloud.ready = true;
    for (const l of cloud.listeners) fbAttach(l);
    setConnection("online", "LIVE"); $("networkStatus").textContent = "REALTIME CONNECTED";
    logEvent(cloud.tries > 1 ? "Internet is back — cloud link loaded" : "Cloud link loaded", "ok");
  } catch (e) {
    cloud.lastErr = e?.message || String(e);
    setConnection("error", "NO INTERNET"); $("connectionPill").classList.add("cloud-off");
    $("networkStatus").textContent = "CLOUD OFF"; $("networkStatusText").textContent = "No internet — the direct link carries everything";
    if (cloud.tries === 1) logEvent("No internet: cloud off — the direct link carries everything (checking again every 20 s)", "warn");
    setTimeout(loadCloud, 20000);
  } finally { cloud.loading = false; }
}
const now = () => performance.now();

function makeSessionId() {
  const r = crypto.getRandomValues(new Uint32Array(1))[0].toString(36);
  return `${Date.now().toString(36)}-${r}`;
}
const SESSION_ID = makeSessionId();
let seq = 0;
const txLog = []; const TX_LOG_LIMIT = 2000;
const PAGE_T0 = Date.now();

const base = $("joystickBase"), stick = $("joystickStick"), wrap = $("joystickWrap");
const keysPad = $("keyboardPad"), phoneBtn = $("phoneModeBtn"), laptopBtn = $("laptopModeBtn");
const speed = $("speedSlider");
let source = "PHONE", mode = "MANUAL", emergency = false;
let x = 0, y = 0, pointerDown = false, keys = new Set(), boost = false;
let padX = 0, padY = 0, padActive = false;
let toastTimer = null, frozen = false;
let standby = false, tabChannel = null;
function claimControl() {
  standby = false;
  try { tabChannel?.postMessage({ t: "claim", id: SESSION_ID }); } catch (e) {}
  const b = document.getElementById("tabBanner"); if (b) b.hidden = true;
  if (typeof link !== "undefined" && !link.ws) link.wsRetryAt = 0;
}
let guard = true;
let headMode = (() => { try { return localStorage.getItem("arrowHeadMode") || "auto"; } catch (e) { return "auto"; } })();
let headPct = (() => { try { return Number(localStorage.getItem("arrowHeadPct")) || 70; } catch (e) { return 70; } })();
const headAuto = { on: false, want: false, since: 0 };
function headOut() { return headMode === "on" ? headPct : headMode === "auto" && headAuto.on ? headPct : 0; }
const lsGet = (k, d) => { try { const v = localStorage.getItem(k); return v === null ? d : v === "1"; } catch (e) { return d; } };
const lsSet = (k, v) => { try { localStorage.setItem(k, v ? "1" : "0"); } catch (e) {} };
let rtl = lsGet("arrowRtl", false), lowRet = lsGet("arrowLowRet", true);
let pendingCancel = false, pendingCancelAt = 0, prevEr = false;
let plannerSel = (() => { try { return localStorage.getItem("arrowPlanner") || "astar"; } catch (e) { return "astar"; } })();
let pendingPlanDemo = false, pendingPlanDemoAt = 0, planMsg = null;
let testDrive = null;
let roverStatus = null, lastStatusAt = 0, statusVia = "", lastWsStatusAt = 0;
let pendingReset = false, pendingResetAt = 0, prevRoverEstop = false, prevReason = "";
let pendingSetHome = false, pendingSetHomeAt = 0;

function toast(message) {
  const el = $("toast"); el.textContent = message; el.classList.add("show");
  clearTimeout(toastTimer); toastTimer = setTimeout(() => el.classList.remove("show"), 2400);
}

const LOG_MAX = 120;
const eventHist = [];
function logEvent(text, level = "info") {
  const li = document.createElement("li"); li.className = level;
  const t = document.createElement("time"); t.textContent = new Date().toTimeString().slice(0, 8);
  const s = document.createElement("span"); s.textContent = text;
  li.append(t, s); $("eventLog").prepend(li);
  eventHist.push([new Date().toISOString(), level, text]); if (eventHist.length > 5000) eventHist.shift();
  while ($("eventLog").children.length > LOG_MAX) $("eventLog").lastChild.remove();
}
$("logClear").addEventListener("click", () => $("eventLog").replaceChildren());

function setConnection(state, message) {
  document.body.classList.toggle("online", state === "online");
  document.body.classList.toggle("error", state === "error");
  $("connectionText").textContent = message;
}
function direction(a, b) {
  if (Math.max(Math.abs(a), Math.abs(b)) < .07) return "STOP";
  if (Math.abs(b) >= Math.abs(a)) return b > 0 ? "FORWARD" : "REVERSE";
  return a > 0 ? "RIGHT" : "LEFT";
}
function vector() {
  if (testDrive) return { a: 0, b: 1 };
  if (padActive) return { a: padX, b: padY };
  if (source === "PHONE") return { a: x, b: y };
  let a = 0, b = 0;
  if (keys.has("w")) b++; if (keys.has("s")) b--; if (keys.has("a")) a--; if (keys.has("d")) a++;
  return { a, b };
}
// Build the drive command from joystick, keys or gamepad
function makeCommand() {
  let { a, b } = vector();
  if (Math.abs(a) < .07) a = 0;
  if (Math.abs(b) < .07) b = 0;
  let left = b + a, right = b - a;
  const peak = Math.max(1, Math.abs(left), Math.abs(right));
  const limit = testDrive ? testDrive.speed : boost ? 100 : Number(speed.value);
  return {
    mode, input: testDrive ? "TEST" : padActive ? "PAD" : source,
    leftMotor: emergency ? 0 : Math.round(left / peak * limit),
    rightMotor: emergency ? 0 : Math.round(right / peak * limit),
    emergencyStop: emergency, resetEstop: pendingReset, setHome: pendingSetHome, guard, rtl, lowRet, lights: headOut(),
    cancelReturn: pendingCancel, planner: plannerSel, planDemo: pendingPlanDemo,
    timestamp: Date.now()
  };
}
function render(c) {
  const left = Number(c.leftMotor || 0), right = Number(c.rightMotor || 0);
  const a = (left - right) / 200, b = (left + right) / 200;
  $("xValue").textContent = (source === "PHONE" && !padActive ? x : a).toFixed(2);
  $("yValue").textContent = (source === "PHONE" && !padActive ? y : b).toFixed(2);
  $("leftMotor").textContent = `${left}%`; $("rightMotor").textContent = `${right}%`;
  $("directionText").textContent = c.emergencyStop ? "E-STOP" : direction(a, b);
  $("modeValue").textContent = c.mode === "AUTONOMOUS" ? "AUTO" : (c.mode || mode);
  updateModeButtons();
  $("dataMode").textContent = c.mode || "—"; $("dataInput").textContent = c.input || "—";
  $("dataEmergency").textContent = c.emergencyStop ? "YES" : "NO";
  $("dataTimestamp").textContent = c.timestamp ? new Date(Number(c.timestamp)).toLocaleTimeString() : "—";
  $("controlStatus").textContent = c.emergencyStop ? "STOP LATCHED" : (c.mode || mode);
}

const LOSS_MS = 2000;
const link = {
  ws: null, wsState: "off", wsUrl: "", wsSince: 0, wsRetryAt: 0, wsFails: 0, lastWsMsg: 0,
  pending: new Map(), sent: 0, acked: 0, lost: 0, rtt: [], rttLast: null, ackSeq: 0,
  fbInFlight: 0, lastFbWrite: 0, fbLatency: null, sentTimes: []
};
const rttHist = [];
let wsOverride = "";
try { wsOverride = localStorage.getItem("arrowRoverIp") || ""; } catch (e) {}
$("wsIpInput").value = wsOverride;
const wsOpen = () => link.ws && link.ws.readyState === 1;
let lastGoodIp = "";
try { lastGoodIp = localStorage.getItem("arrowLastRoverIp") || ""; } catch (e) {}
function wsTarget() {
  let ip = (wsOverride || roverStatus?.ip || lastGoodIp || "").trim();
  if (!ip || ip === "0.0.0.0") ip = "arrow-rover.local";
  else if (!wsOverride && link.wsFails >= 4 && link.wsFails % 2 === 0) ip = "arrow-rover.local";
  return `ws://${ip}:${Number(roverStatus?.wsPort) || 81}/`;
}
function wsConnect() {
  const url = wsTarget();
  if (!url || link.ws || standby) return;
  link.wsUrl = url; link.wsState = "connecting";
  let ws;
  try { ws = new WebSocket(url); } catch (e) { link.wsState = "off"; return; }
  link.ws = ws;
  const timeout = setTimeout(() => { if (ws.readyState !== 1) ws.close(); }, 4000);
  ws.onopen = () => {
    clearTimeout(timeout); link.wsState = "open"; link.wsSince = now(); link.wsFails = 0; link.lastWsMsg = now();
    const ip = url.replace(/^ws:\/\//, "").replace(/[:/].*$/, "");
    if (ip && ip !== lastGoodIp && ip !== "arrow-rover.local") { lastGoodIp = ip; try { localStorage.setItem("arrowLastRoverIp", ip); } catch (e) {} }
    logEvent(`Direct link up · ${url}`, "ok"); toast("Direct link to the rover connected");
    queueWrite(true);
  };
  ws.onmessage = ev => {
    link.lastWsMsg = now();
    let m; try { m = JSON.parse(ev.data); } catch (e) {
      try { m = JSON.parse(String(ev.data).replace(/:-?(nan|inf)\b/gi, ":null")); } catch (e2) { return; }
    }
    if (m.t === "ack") onAck(Number(m.seq), "ws");
    else if (m.t === "pong") { const t = pingSent.get(m.id); if (t) { pingSent.delete(m.id); pushRtt(now() - t, false); } }
    else if (m.t === "st") applyStatus(m, "ws");
    else if (m.t === "pl") { planMsg = m; if (pendingPlanDemo && m.demo) pendingPlanDemo = false; renderPlanStats(); mapRoute(); }
    else if (m.t === "tm") { telem = m; telemAt = now(); telemVia = "ws"; recordTelemetry(m); renderTelemetry(); }
  };
  ws.onclose = () => {
    clearTimeout(timeout);
    const wasOpen = link.wsState === "open";
    link.ws = null; link.wsState = "off"; link.wsFails++;
    link.wsRetryAt = now() + [200, 400, 800, 1200, 1600][Math.min(4, link.wsFails - 1)];
    if (wasOpen) link.drops = (link.drops || 0) + 1;
    if (wasOpen) { const c = cloud.ready ? "commands continue over the cloud link" : "no cloud (no internet) — reconnecting"; logEvent(`Direct link lost — ${c}`, "warn"); toast(`Direct link lost — ${cloud.ready ? "using the cloud link" : "reconnecting"}`); }
  };
  ws.onerror = () => {};
}
setInterval(() => {
  if (!link.ws && now() >= link.wsRetryAt) wsConnect();
  if (wsOpen() && now() - link.lastWsMsg > 6000) { logEvent("Direct link silent for 6 s — reconnecting", "warn"); link.ws.close(); }
}, 200);
try {
  tabChannel = new BroadcastChannel("arrow-dashboard");
  tabChannel.onmessage = ev => {
    if (ev.data?.t !== "claim" || ev.data.id === SESSION_ID || standby) return;
    standby = true; keys.clear(); x = 0; y = 0;
    if (link.ws) link.ws.close();
    $("tabBanner").hidden = false;
    logEvent("Another ARROW tab took control — this tab is on standby", "warn");
  };
  $("takeControlBtn").addEventListener("click", () => { claimControl(); logEvent("This tab is driving again", "ok"); queueWrite(true); });
  claimControl();
} catch (e) {}
document.addEventListener("visibilitychange", () => { if (!document.hidden && !link.ws) link.wsRetryAt = 0; });
const pingSent = new Map(); let pingId = 0;
setInterval(() => {
  if (!wsOpen()) return;
  const id = ++pingId; pingSent.set(id, now());
  try { link.ws.send(JSON.stringify({ t: "ping", id })); } catch (e) {}
  for (const [k, t] of pingSent) if (now() - t > 5000) pingSent.delete(k);
}, 1000);

function pushRtt(ms, fromCmd) {
  link.rttLast = ms; link.rtt.push(ms); if (link.rtt.length > 50) link.rtt.shift();
  rttHist.push({ t: now(), ms, cmd: fromCmd });
}
function onAck(n, via) {
  if (!Number.isFinite(n) || n <= 0) return;
  if (n > link.ackSeq) link.ackSeq = n;
  const t = link.pending.get(n);
  if (t !== undefined && via === "ws") pushRtt(now() - t, true);
  for (const [s] of link.pending) { if (s <= n) { link.pending.delete(s); link.acked++; } }
}
setInterval(() => {
  const canConfirm = wsOpen() || (lastStatusAt && now() - lastStatusAt < 3000 && roverStatus?.owner === SESSION_ID);
  for (const [s, t] of link.pending) if (now() - t > LOSS_MS) {
    link.pending.delete(s);
    if (canConfirm) { link.lost++; rttHist.push({ t: now(), ms: null, lost: true }); }
  }
}, 250);

function logTx(command, status, writeMs = null) {
  const entry = { ...command, status, writeMs };
  const i = txLog.findIndex(e => e.seq === command.seq);
  if (i >= 0) txLog[i] = { ...txLog[i], ...entry }; else txLog.push(entry);
  if (txLog.length > TX_LOG_LIMIT) txLog.shift();
  $("txSeq").textContent = command.seq;
}
function downloadTxLog() {
  const cols = ["seq", "status", "writeMs", "sessionId", "mode", "input", "leftMotor", "rightMotor", "emergencyStop", "guard", "timestamp"];
  const rows = [cols.join(",")].concat(txLog.map(e => cols.map(c => e[c] ?? "").join(",")));
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([rows.join("\n")], { type: "text/csv" }));
  a.download = `arrow_tx_${SESSION_ID}.csv`; a.click(); URL.revokeObjectURL(a.href);
}
window.arrowTxLog = txLog; window.downloadTxLog = downloadTxLog;

// Send over WebSocket first, Firebase as backup
function sendCommand(important) {
  if (frozen || (standby && !emergency)) return;
  const c = { ...makeCommand(), sessionId: SESSION_ID, seq: ++seq };
  render(c);
  lastSendStart = now(); link.sent++; link.pending.set(c.seq, now());
  link.sentTimes.push(now()); while (link.sentTimes.length && now() - link.sentTimes[0] > 1000) link.sentTimes.shift();
  let viaWs = false;
  if (wsOpen()) { try { link.ws.send(JSON.stringify({ t: "cmd", ...c })); viaWs = true; } catch (e) {} }
  const fbDue = cloud.ready && (!viaWs || c.emergencyStop || now() - link.lastFbWrite >= 2000);
  if (fbDue) firebaseWrite(c);
  logTx(c, viaWs ? (fbDue ? "WS+CLOUD" : "WS") : fbDue ? "CLOUD" : "NOT SENT");
  $("controlStatusText").textContent = viaWs ? "Sent over the direct link" : fbDue ? "Sent to the cloud link" : "No link to the rover yet";
}
function firebaseWrite(c) {
  if (link.fbInFlight >= 3) return;
  link.fbInFlight++; link.lastFbWrite = now();
  const t0 = now();
  fbSet("rover/command", c).then(() => {
    link.fbLatency = Math.round(now() - t0);
    logTx(c, "CLOUD-OK", link.fbLatency);
    $("networkStatus").textContent = "REALTIME CONNECTED";
    $("networkStatusText").textContent = `cloud write ${link.fbLatency} ms`;
  }).catch(error => {
    logTx(c, "CLOUD-FAIL");
    console.error("Firebase write failed:", error);
    setConnection("error", "WRITE ERROR");
    $("networkStatus").textContent = "WRITE FAILED";
    $("networkStatusText").textContent = error?.message || "Check Firebase rules / network";
    if (!wsOpen()) toast("Command could not reach the rover (cloud write failed)");
  }).finally(() => { link.fbInFlight--; });
}

const MIN_GAP_MS = 40;
let lastSendStart = 0, sendTimer = null;
function queueWrite(immediate = false) {
  if (immediate) { clearTimeout(sendTimer); sendTimer = null; sendCommand(true); return; }
  render(makeCommand());
  if (sendTimer) return;
  const wait = Math.max(0, MIN_GAP_MS - (now() - lastSendStart));
  sendTimer = setTimeout(() => { sendTimer = null; sendCommand(true); }, wait);
}
function heartbeatTick() {
  if (frozen || standby || sendTimer) return;
  const c = makeCommand();
  const moving = c.leftMotor !== 0 || c.rightMotor !== 0 || (mode !== "MANUAL" && !emergency);
  const every = wsOpen() ? (moving ? 150 : 500) : (moving ? 150 : 1000);
  if (now() - lastSendStart >= every) sendCommand(false);
}
let tickWorker = null;
try {
  tickWorker = new Worker(URL.createObjectURL(new Blob(["setInterval(() => postMessage(0), 25);"], { type: "text/javascript" })));
  tickWorker.onmessage = () => { heartbeatTick(); if (typeof driveTestTick === "function") driveTestTick(); };
} catch (e) { setInterval(heartbeatTick, 25); }

function setSource(next, quiet = false) {
  source = next; mode = "MANUAL"; emergency = false; keys.clear(); x = 0; y = 0;
  phoneBtn.classList.toggle("active", next === "PHONE");
  laptopBtn.classList.toggle("active", next === "LAPTOP");
  wrap.style.display = next === "PHONE" ? "grid" : "none";
  keysPad.style.display = next === "LAPTOP" ? "block" : "none";
  $("controlSourceLabel").textContent = next === "PHONE" ? "JOYSTICK" : "KEYBOARD";
  $("inputHint").textContent = next === "PHONE" ? "Drag the joystick. Release to stop. Keys also work." : "Hold W A S D or the arrow keys. Release to stop.";
  resetStick(); updateKeyVisuals(); if (!quiet) queueWrite(true);
}
function resetStick() { stick.classList.add("spring"); stick.style.transform = "translate(-50%,-50%)"; setTimeout(() => stick.classList.remove("spring"), 260); }
function updateKeyVisuals() { document.querySelectorAll(".key").forEach(b => b.classList.toggle("active", keys.has(b.dataset.key))); }
function moveJoystick(cx0, cy0) {
  const r = base.getBoundingClientRect(), cx = r.left + r.width / 2, cy = r.top + r.height / 2, max = r.width * .34;
  let dx = cx0 - cx, dy = cy0 - cy; const d = Math.hypot(dx, dy);
  if (d > max) { dx = dx / d * max; dy = dy / d * max; }
  x = dx / max; y = -dy / max;
  stick.style.transform = `translate(calc(-50% + ${dx}px),calc(-50% + ${dy}px))`;
  queueWrite();
}
function releaseJoystick() { if (!pointerDown) return; pointerDown = false; x = 0; y = 0; resetStick(); queueWrite(true); }
phoneBtn.addEventListener("click", () => setSource("PHONE"));
laptopBtn.addEventListener("click", () => setSource("LAPTOP"));
speed.addEventListener("input", () => { $("speedValue").textContent = `${speed.value}%`; if (mode === "MANUAL" && !emergency) queueWrite(); });
function showHead() {
  for (const [id, m] of [["headOff", "off"], ["headOn", "on"], ["headAuto", "auto"]]) $(id).classList.toggle("active", headMode === m);
  $("headSlider").value = headPct; $("headValue").textContent = `${headPct}%`;
  let rs = null; try { rs = roverStatus; } catch (e) {}
  const rep = Number(rs?.lights);
  $("headState").textContent = headOut() ? `ON ${headOut()}%` : "OFF";
  let ldrOk = false; try { ldrOk = !!telem?.light?.present; } catch (e) {}
  $("headNote").textContent = (headMode === "auto" ? (ldrOk ? `Auto: on when the light sensor reads dark${headAuto.on ? " (dark now)" : ""}.` : "Auto needs the light sensor (G39). Use On meanwhile.")
    : headMode === "on" ? "Always on." : "Off.") + (Number.isFinite(rep) && rs?.fw ? ` Rover reports ${rep}%.` : "");
}
function setHead(m) {
  headMode = m; try { localStorage.setItem("arrowHeadMode", m); } catch (e) {}
  showHead(); queueWrite(true); logEvent(`Headlights ${m.toUpperCase()}`, "info");
}
$("headOff").addEventListener("click", () => setHead("off"));
$("headOn").addEventListener("click", () => setHead("on"));
$("headAuto").addEventListener("click", () => setHead("auto"));
showHead();
$("headSlider").addEventListener("input", e => { headPct = Number(e.target.value); try { localStorage.setItem("arrowHeadPct", String(headPct)); } catch (e2) {} showHead(); queueWrite(); });
$("guardToggle").addEventListener("change", e => {
  guard = e.target.checked; queueWrite(true);
  logEvent(guard ? "Obstacle guard ON" : "Obstacle guard OFF — forward motion is no longer blocked near objects", guard ? "ok" : "warn");
});
base.addEventListener("pointerdown", e => {
  if (source !== "PHONE" || mode !== "MANUAL" || emergency) return;
  pointerDown = true; base.setPointerCapture(e.pointerId); moveJoystick(e.clientX, e.clientY); e.preventDefault();
});
base.addEventListener("pointermove", e => { if (pointerDown) moveJoystick(e.clientX, e.clientY); });
["pointerup", "pointercancel", "lostpointercapture"].forEach(n => base.addEventListener(n, releaseJoystick));

const KEYMAP = { w: "w", a: "a", s: "s", d: "d", arrowup: "w", arrowleft: "a", arrowdown: "s", arrowright: "d" };
const typing = () => /INPUT|SELECT|TEXTAREA/.test(document.activeElement?.tagName || "") && document.activeElement.type !== "range" && document.activeElement.type !== "checkbox";
window.addEventListener("keydown", e => {
  if (typing()) return;
  if (e.code === "Space") { e.preventDefault(); emergencyStop(); return; }
  if (e.key === "Shift") { if (!boost) { boost = true; if (keys.size) queueWrite(); } return; }
  const k = KEYMAP[e.key.toLowerCase()]; if (!k) return;
  e.preventDefault();
  if (mode !== "MANUAL" || emergency) return;
  if (testDrive) finishDriveTest("stopped by a key press");
  if (source !== "LAPTOP") setSource("LAPTOP", true);
  if (!keys.has(k)) { keys.add(k); updateKeyVisuals(); queueWrite(); }
});
window.addEventListener("keyup", e => {
  if (e.key === "Shift") { boost = false; if (keys.size) queueWrite(); return; }
  const k = KEYMAP[e.key.toLowerCase()]; if (!k) return;
  if (keys.delete(k)) { e.preventDefault(); updateKeyVisuals(); queueWrite(true); }
});
window.addEventListener("blur", () => { boost = false; if (keys.size) { keys.clear(); updateKeyVisuals(); queueWrite(true); } });
document.addEventListener("visibilitychange", () => { if (document.hidden && keys.size) { keys.clear(); updateKeyVisuals(); queueWrite(true); } });
document.querySelectorAll(".key").forEach(button => {
  const key = button.dataset.key;
  button.addEventListener("pointerdown", e => {
    if (source !== "LAPTOP" || mode !== "MANUAL" || emergency) return;
    e.preventDefault(); button.setPointerCapture(e.pointerId); keys.add(key); updateKeyVisuals(); queueWrite();
  });
  const release = () => { if (keys.delete(key)) { updateKeyVisuals(); queueWrite(true); } };
  ["pointerup", "pointercancel", "lostpointercapture"].forEach(n => button.addEventListener(n, release));
});

let padIndex = null, padButtons = [];
window.addEventListener("gamepadconnected", e => { padIndex = e.gamepad.index; logEvent(`Controller connected: ${e.gamepad.id.slice(0, 40)}`, "ok"); });
window.addEventListener("gamepaddisconnected", () => { padIndex = null; if (padActive) { padActive = false; padX = padY = 0; queueWrite(true); } logEvent("Controller disconnected", "warn"); });
function pollPad() {
  const pads = navigator.getGamepads ? navigator.getGamepads() : [];
  const p = padIndex !== null ? pads[padIndex] : null;
  if (p) {
    const ax = p.axes[0] || 0, ay = -(p.axes[1] || 0);
    const dz = v => Math.abs(v) < .12 ? 0 : (v - Math.sign(v) * .12) / .88;
    const nx = dz(ax), ny = dz(ay), active = nx !== 0 || ny !== 0;
    const pressed = p.buttons.map(b => b.pressed);
    if (pressed[1] && !padButtons[1]) emergencyStop("E-STOP from controller");
    if (pressed[0] && !padButtons[0]) specialMode("MANUAL");
    padButtons = pressed;
    if (mode === "MANUAL" && !emergency) {
      if (active || padActive) {
        const changed = Math.abs(nx - padX) > .02 || Math.abs(ny - padY) > .02 || active !== padActive;
        padX = nx; padY = ny; padActive = active;
        if (changed) active ? queueWrite() : queueWrite(true);
      }
    } else if (padActive) { padActive = false; padX = padY = 0; }
  }
  requestAnimationFrame(pollPad);
}
requestAnimationFrame(pollPad);

function updateModeButtons() {
  const m = emergency ? "" : mode;
  $("manualButton").classList.toggle("active", m === "MANUAL");
  $("autoButton").classList.toggle("active", m === "AUTONOMOUS");
  $("returnButton").classList.toggle("active", m === "RETURN");
  document.querySelector(".drive").classList.toggle("locked", mode !== "MANUAL");
}
function specialMode(nextMode) {
  pointerDown = false;
  if (emergency || roverStatus?.estop) { pendingReset = true; pendingResetAt = now(); }
  const changed = nextMode !== mode || emergency;
  mode = nextMode; emergency = false; keys.clear(); x = 0; y = 0; padActive = false; padX = padY = 0; resetStick(); updateKeyVisuals();
  queueWrite(true); updateModeButtons();
  if (changed) logEvent(`Mode → ${nextMode === "AUTONOMOUS" ? "AUTO" : nextMode}`, "info");
  if (nextMode !== "MANUAL") {
    aiKeepalive();
    const a = roverStatus?.auto, g = telem?.gps;
    if (nextMode === "RETURN" && a && !a.homeSet) toast("RETURN needs HOME: it waits for a good GPS fix outdoors (or press SET HOME)");
    else if (nextMode === "RETURN" && !(g && g.fix)) toast("RETURN is waiting for a GPS fix: it starts driving once the fix is good");
    else toast(nextMode === "RETURN" ? `RETURN: driving back to home${a && Number.isFinite(Number(a.distHomeM)) ? ` (${Number(a.distHomeM).toFixed(0)} m)` : ""}` : "AUTO: exploring — E-STOP or MANUAL stops it");
  }
}
function emergencyStop(msg = "Emergency stop sent") {
  if (standby) claimControl();
  if (testDrive) finishDriveTest("aborted by E-STOP");
  pointerDown = false;
  mode = "MANUAL"; emergency = true; keys.clear(); x = 0; y = 0; padActive = false; padX = padY = 0; resetStick(); updateKeyVisuals();
  queueWrite(true); updateModeButtons(); toast(msg); logEvent("E-STOP pressed", "bad");
}
$("rtlToggle").checked = rtl; $("lowRetToggle").checked = lowRet;
$("rtlToggle").addEventListener("change", e => {
  rtl = e.target.checked; lsSet("arrowRtl", rtl); queueWrite(true);
  logEvent(rtl ? "Return home if the link is lost: ON" : "Return home if the link is lost: OFF (rover stops)", rtl ? "warn" : "info");
});
$("lowRetToggle").addEventListener("change", e => {
  lowRet = e.target.checked; lsSet("arrowLowRet", lowRet); queueWrite(true);
  logEvent(lowRet ? "Return home on low battery: ON" : "Return home on low battery: OFF", "info");
});
$("erTakeBtn").addEventListener("click", () => {
  pendingCancel = true; pendingCancelAt = now();
  mode = "MANUAL"; emergency = false; keys.clear(); x = 0; y = 0; updateModeButtons(); queueWrite(true);
  logEvent("TAKE CONTROL — emergency return cancelled by the operator", "warn");
});
$("setHomeBtn").addEventListener("click", () => {
  pendingSetHome = true; pendingSetHomeAt = now(); queueWrite(true);
  toast("Home will be set at the rover's next good GPS fix"); logEvent("SET HOME requested", "info");
});
$("manualButton").addEventListener("click", () => specialMode("MANUAL"));
$("autoButton").addEventListener("click", () => specialMode("AUTONOMOUS"));
$("returnButton").addEventListener("click", () => specialMode("RETURN"));
$("emergencyButton").addEventListener("click", () => emergencyStop());
$("downloadLogBtn").addEventListener("click", downloadTxLog);
$("wsIpSave").addEventListener("click", () => {
  wsOverride = $("wsIpInput").value.trim().replace(/^wss?:\/\//, "").replace(/[:/].*$/, "");
  try { wsOverride ? localStorage.setItem("arrowRoverIp", wsOverride) : localStorage.removeItem("arrowRoverIp"); } catch (e) {}
  if (link.ws) link.ws.close(); link.wsRetryAt = 0;
  toast(wsOverride ? `Rover address set to ${wsOverride}` : "Rover address: automatic");
});

fbListen("rover/command", snapshot => {
  const c = snapshot.val();
  setConnection("online", "LIVE");
  if (!c || typeof c !== "object") return;
  $("echoSeq").textContent = c.seq ?? "—";
  if (c.sessionId === SESSION_ID) { $("echoStatus").textContent = c.seq === seq ? "in sync" : `behind by ${seq - c.seq}`; }
  else $("echoStatus").textContent = c.sessionId ? "other session wrote last" : "no session";
}, error => {
  console.error("Firebase listener failed:", error);
  setConnection("error", "ERROR");
  $("networkStatus").textContent = "LISTENER FAILED";
  $("networkStatusText").textContent = error?.message || "Could not listen to database";
});
let cloudUp = null;
fbListen(".info/connected", snap => {
  const up = snap.val() === true;
  $("connectionPill").classList.toggle("cloud-off", !up);
  if (up) { setConnection("online", "LIVE"); $("networkStatus").textContent = "REALTIME CONNECTED"; }
  else if (cloudUp !== null) { setConnection("error", "NO INTERNET"); $("networkStatus").textContent = "CLOUD LOST — direct link only"; }
  if (cloudUp !== null && up !== cloudUp) logEvent(up ? "Cloud link up" : "Cloud link lost", up ? "ok" : "warn");
  cloudUp = up;
});

const REASON_TEXT = {
  NONE: "Running normally", BOOT: "Just booted — send neutral to arm", INVALID: "Rejected an invalid command",
  ESTOP: "Emergency stop latched", TIMEOUT: "Dashboard was quiet for 3 s — disarmed; re-arms on the next neutral command",
  LINK_LOST: "Lost Wi-Fi / links — stopped", NEW_OWNER: "Controller changed — send neutral to arm"
};
let prevBrownouts = null, prevCrash = null;
let prevUptime = null, prevObstacle = false, prevHolding = false, prevBoot = null;
// Handle a status update from the rover
function applyStatus(v, via) {
  if (!v || typeof v !== "object") return;
  if (via === "fb") {
    if (now() - lastWsStatusAt < 1500) { if (Number.isFinite(Number(v.ack))) onAck(Number(v.ack), "fb"); return; }
    const changed = roverStatus && (v.statusSeq !== roverStatus.statusSeq || v.uptimeMs !== roverStatus.uptimeMs);
    roverStatus = v; if (changed) lastStatusAt = now();
  } else { roverStatus = v; lastStatusAt = now(); lastWsStatusAt = now(); }
  statusVia = via;
  if (testDrive) testDrive.samples.push({ t: now(), armed: !!v.armed, estop: !!v.estop, hold: !!v.holding, dl: Number(v.dutyLeft) || 0, dr: Number(v.dutyRight) || 0, holds: Number(v.rx?.holds) || 0, reason: v.reason });
  const ack = Number(v.ack ?? v.ownerSeq);
  if (Number.isFinite(ack) && (v.owner === SESSION_ID)) onAck(ack, via);
  if (prevUptime !== null && Number(v.uptimeMs) + 5000 < prevUptime) {
    logEvent(`Rover rebooted (${v.boot || "reason unknown"})`, v.boot === "BROWNOUT" ? "bad" : "warn");
    toast(v.boot === "BROWNOUT" ? "Rover restarted: battery voltage dipped. Let go of the keys, then drive again" : "Rover restarted. Let go of the keys, then drive again");
  }
  prevUptime = Number(v.uptimeMs);
  if (v.brownouts !== undefined) {
    const bo = Number(v.brownouts);
    if (prevBrownouts !== null && bo > prevBrownouts) logEvent(`Rover lost power and restarted (brownout #${bo}): the battery could not hold the voltage up`, "bad");
    prevBrownouts = bo;
  }
  if (v.crash && v.crash !== prevCrash) { if (prevCrash !== null) logEvent(`Rover firmware crash recorded: ${v.crash}`, "bad"); prevCrash = v.crash; }
  else if (prevCrash === null) prevCrash = v.crash || "";
  if (v.boot && v.boot !== prevBoot) { if (v.boot === "BROWNOUT") logEvent("Last rover reset was a BROWNOUT — supply voltage dipped", "bad"); prevBoot = v.boot; }
  $("bootAlert").hidden = v.boot !== "BROWNOUT" || Number(v.uptimeMs) > 600000;
  if (!!v.obstacle !== prevObstacle) { prevObstacle = !!v.obstacle; if (v.obstacle) logEvent(`Forward blocked — obstacle ${fmtCm(v.dist?.front)}`, "warn"); }
  if (!!v.holding !== prevHolding) { prevHolding = !!v.holding; if (v.holding) logEvent("Rover paused: commands arrived late (still armed)", "warn"); }
  if (v.estop && !prevRoverEstop && !emergency) {
    emergency = true; mode = "MANUAL"; pointerDown = false; keys.clear(); x = 0; y = 0; resetStick(); updateKeyVisuals(); queueWrite(true);
    toast(v.estopBy === SESSION_ID ? "Emergency stop latched" : "E-STOP pressed on another dashboard — press MANUAL to reset");
    logEvent("Rover reports E-STOP latched", "bad");
  }
  prevRoverEstop = !!v.estop;
  if (pendingReset && (!v.estop || now() - pendingResetAt > 3000)) pendingReset = false;
  if (pendingSetHome && now() - pendingSetHomeAt > 2500) pendingSetHome = false;
  { const er = v.er || {};
    if (pendingCancel && (!er.active || now() - pendingCancelAt > 3000)) pendingCancel = false;
    if (!!er.active !== prevEr) {
      prevEr = !!er.active;
      if (er.active) { logEvent(`EMERGENCY RETURN — ${er.why || "?"}: rover is driving home on its own`, "bad"); toast(`Emergency return: ${er.why}`); }
      else logEvent(v.reason === "HOME" ? "Emergency return finished — rover is home" : "Emergency return ended", v.reason === "HOME" ? "ok" : "warn");
    }
    $("erBanner").hidden = !er.active;
    if (er.active) {
      $("erTitle").textContent = `EMERGENCY RETURN · ${er.why || ""}`;
      const d = v.auto?.distHomeM;
      $("erText").textContent = `Driving home on its own${Number.isFinite(Number(d)) ? ` — ${Math.round(d)} m to go` : ""} · ${er.sinceS || 0} s. Obstacle avoidance stays on.`;
    }
    if (v.reason === "LOW_BATT" && prevReason !== "LOW_BATT") logEvent("Rover stopped: battery too low — charge it", "bad");
    prevReason = v.reason; }
  renderStatus();
}
fbListen("rover/status", snap => applyStatus(snap.val(), "fb"));
const fmtCm = v => { const n = Number(v); return n > 0 ? `${n.toFixed(0)} cm` : n === -2 ? "> 3 m" : "?"; };

function chip(id, cls, text) {
  const el = $(id); el.classList.remove("ok", "warn", "bad"); if (cls) el.classList.add(cls);
  el.querySelector("b").textContent = text;
}
function renderStatus() {
  const online = lastStatusAt && now() - lastStatusAt < 5000;
  const s = roverStatus;
  $("roverLink").textContent = online ? (statusVia === "ws" ? "LIVE · DIRECT" : "LIVE · CLOUD") : (lastStatusAt ? "OFFLINE" : "NO STATUS");
  $("roverLink").className = `tag ${online ? "live" : "warn"}`;
  chip("chipRover", !online ? "bad" : (s?.estop ? "bad" : s?.holding ? "warn" : s?.armed ? "ok" : "warn"),
       !online ? (lastStatusAt ? "OFFLINE" : "—") : s.estop ? "E-STOP" : s.holding ? "HOLD" : `${s.armed ? "ARMED" : "SAFE"} · ${s.mode === "AUTONOMOUS" ? "AUTO" : s.mode}`);
  $("roverLinkText").textContent = online ? `fw ${s.fw} · RSSI ${s.rssi} dBm · up ${fmtUp(s.uptimeMs)}` : "No ESP32 status for 5 s (power / Wi-Fi?)";
  $("hudMode").textContent = online ? `${s.mode === "AUTONOMOUS" ? "AUTO" : s.mode} · ${s.estop ? "E-STOP" : s.armed ? "ARMED" : "SAFE"}` : "ROVER OFFLINE";
  if (!s) return;
  const armed = s.armed && !s.estop;
  $("roverState").textContent = s.estop ? "E-STOP LATCHED" : s.holding ? "ARMED · HOLDING" : (s.armed ? "ARMED" : "DISARMED");
  $("roverState").className = s.estop ? "bad" : !armed || s.holding ? "warn" : "ok";
  $("roverReason").textContent = s.holding ? "Commands paused > 0.6 s — wheels stopped, will resume" : (REASON_TEXT[s.reason] || s.reason);
  $("roverOutput").textContent = `L ${s.appliedLeft}% · R ${s.appliedRight}%`;
  const mine = s.owner === SESSION_ID;
  $("roverOwner").textContent = !s.owner ? "NONE" : (mine ? "THIS DASHBOARD" : "OTHER DASHBOARD");
  $("roverOwner").className = s.owner && !mine ? "warn" : "";
  $("roverRejects").textContent = `rejected: not-owner ${s.rejectNotOwner ?? 0} · invalid ${s.rejectInvalid ?? 0}`;
  $("lockBanner").hidden = !(online && s.owner && !mine);
  $("holdBanner").hidden = !(online && s.holding);
  const dl = Number(s.dutyLeft) || 0, dr = Number(s.dutyRight) || 0;
  for (const [id, v] of [["dutyL", dl], ["dutyR", dr]]) {
    $(id).textContent = `${v}%`; const bar = $(id + "Bar");
    bar.style.width = `${Math.min(50, Math.abs(v) / 2)}%`; bar.style.left = v >= 0 ? "50%" : `${50 - Math.min(50, Math.abs(v) / 2)}%`; bar.classList.toggle("neg", v < 0);
  }
  $("hudDuty").textContent = `DUTY L ${dl} · R ${dr}`;
  $("hudFront").textContent = `FRONT ${online && s.dist ? fmtCm(s.dist.front) : "—"}`;
  showHead();
  if (s.guard === false && $("guardToggle").checked && guard) {   }
  const rx = s.rx || {};
  $("rxSplit").textContent = s.rx ? `${rx.ws ?? 0} · ${rx.fb ?? 0} · ${rx.dup ?? 0}` : "fw < v12";
  $("holdCount").textContent = s.rx ? String(rx.holds ?? 0) : "—";
  $("holdNote").textContent = s.rx && rx.xtalk !== undefined ? `late-command pauses · sonar cross-talk blocked ${rx.xtalk}` : "late-command pauses";
  $("roverIp").textContent = s.ip || "—"; $("roverWs").textContent = s.ip ? `ws port ${s.wsPort || 81} · ${s.ws ?? 0} client(s)${s.wsDrops !== undefined ? ` · drops ${s.wsDrops} · Wi-Fi drops ${s.wifiDrops}` : ""}` : "update rover fw to v12";
  if (s.ssid) {
    let ci = null; try { ci = camInfo; } catch (e) {}
    const camSsid = ci && ci.ssid ? ci.ssid : "";
    const split = camSsid && camSsid !== s.ssid;
    $("roverWs").textContent += ` · Wi-Fi "${s.ssid}"` + (split ? ` ⚠ camera is on "${camSsid}" — put both on the same Wi-Fi` : "");
    $("roverWs").style.color = split ? "#ff8b8b" : "";
  }
  $("bootReason").textContent = s.boot || "—"; $("bootReason").className = s.boot === "BROWNOUT" ? "bad" : "";
  $("uptime").textContent = `up ${fmtUp(s.uptimeMs)}`;
  renderDistances(s, online);
  renderAuto(s, online);
}
const fmtUp = ms => { const t = Math.floor(Number(ms || 0) / 1000), h = Math.floor(t / 3600), m = Math.floor(t / 60) % 60, sec = t % 60; return h ? `${h}h ${m}m` : `${m}m ${String(sec).padStart(2, "0")}s`; };
setInterval(renderStatus, 1000);

function renderAuto(s, online) {
  const a = online && s && s.auto ? s.auto : null;
  const card = $("autoCard");
  card.classList.toggle("on", !!a && s.mode === "AUTONOMOUS"); card.classList.toggle("ret", !!a && s.mode === "RETURN");
  $("autoState").textContent = a ? a.state : (online ? "fw < v11" : "—");
  if (a && s.mode !== "MANUAL") $("autoNote").textContent = a.note || "";
  else if (a) $("autoNote").textContent = "Manual control. AUTO explores and avoids obstacles; RETURN drives back to home along the GPS trail.";
  else $("autoNote").textContent = online ? "Rover firmware v11+ is needed for AUTO and RETURN." : "Rover offline.";
  if (a && a.homeSet) {
    const lat = Number(a.homeLat), lon = Number(a.homeLon);
    const h = $("homeInfo"); h.textContent = "";
    const l = document.createElement("a"); l.target = "_blank"; l.rel = "noopener";
    l.href = `https://www.google.com/maps?q=${lat.toFixed(6)},${lon.toFixed(6)}`; l.textContent = `${lat.toFixed(5)}, ${lon.toFixed(5)}`; h.append(l);
    if (!homePt || geoM(homePt, { lat, lon }) > 0.5) {
      if (homePt || renderAuto.homeSeen) { logEvent(`HOME set at ${lat.toFixed(6)}, ${lon.toFixed(6)}`, "ok"); toast("Home position set"); }
      else logEvent(`HOME is ${lat.toFixed(6)}, ${lon.toFixed(6)}`, "info");
      renderAuto.homeSeen = true;
    }
    homePt = { lat, lon }; mapHome();
    $("homeDist").textContent = Number.isFinite(Number(a.distHomeM)) ? `${Number(a.distHomeM).toFixed(0)} m${Number.isFinite(Number(a.bearingHome)) ? ` · ${Number(a.bearingHome).toFixed(0)}°` : ""}` : "—";
  } else { $("homeInfo").textContent = "not set"; $("homeDist").textContent = "—"; homePt = null; }
  $("homeCrumbs").textContent = a ? `${a.crumbs} pts` : "—";
  if (a && s.mode === "RETURN" && a.state === "ARRIVED" && !renderAuto.arrived) { toast("Rover is back home"); logEvent("RETURN: arrived home", "ok"); }
  renderAuto.arrived = !!(a && a.state === "ARRIVED");
}

const DIST_TILES = { front: "distFront", left: "distLeft", right: "distRight" };
function renderDistances(s, online) {
  const d = online && s && s.dist ? s.dist : null, q = s?.distQ || {};
  for (const [key, id] of Object.entries(DIST_TILES)) {
    const el = $(id), v = d ? Number(d[key]) : NaN;
    el.classList.remove("stop", "near", "unknown", "far");
    let value = "—", note = online ? "no data" : "rover offline", pct = 0;
    if (d && v > 0) {
      value = `${v.toFixed(1)} cm`; pct = Math.min(100, v / 2);
      if (v < 20) { el.classList.add("stop"); note = key === "front" ? "STOP zone (< 20 cm)" : "very close"; }
      else if (v < 50) { el.classList.add("near"); note = "near"; }
      else note = v > 150 ? "clear" : "ok";
    } else if (d && v === -2) { el.classList.add("far"); value = "> 3 m"; note = "nothing in range"; pct = 100; }
    else if (d) { el.classList.add("unknown"); value = "no echo"; note = "sensor not answering"; }
    if (d && q[key] !== undefined) note += ` · Q ${q[key]}%`;
    el.querySelector("b").textContent = value; el.querySelector("small").textContent = note;
    el.querySelector(".bar i").style.width = `${pct}%`;
  }
  $("distAge").textContent = online ? (statusVia === "ws" ? "LIVE · DIRECT" : "LIVE · CLOUD") : "OFFLINE";
  $("distAge").className = `tag ${online ? "live" : "warn"}`;
  const blocked = !!(online && s && s.obstacle);
  $("obstacleBanner").hidden = !blocked;
  if (blocked) $("obstacleText").textContent = `Obstacle ${fmtCm(d?.front)} ahead — forward refused. Reverse or turn away (or switch the guard off).`;
}

const CAM_STALE_MS = 45000;
const camImg = $("camImg"), camFrame = $("camFrame"), camToggle = $("camToggle");
const flashSlider = $("flashSlider"), camBright = $("camBright"), camRes = $("camRes");
let camInfo = null, camInfoAt = 0, camOn = false, camStatusTimer = null, camGotFrame = false;
let camOverride = "";
let powerSaver = false;
try { powerSaver = localStorage.getItem("arrowPowerSaver") === "1"; } catch (e) {}
let camError = null;
try { camOverride = localStorage.getItem("arrowCamIp") || ""; } catch (e) {}
$("camIpInput").value = camOverride;

let lastCamIp = ""; try { lastCamIp = localStorage.getItem("arrowLastCamIp") || ""; } catch (e) {}
function rememberCam(ip) { ip = String(ip || "").trim(); if (!ip || ip === lastCamIp || !/^[0-9a-z.\-]+$/i.test(ip)) return; lastCamIp = ip; try { localStorage.setItem("arrowLastCamIp", ip); } catch (e) {} }
const camHost = () => (camOverride || (camFresh() && camInfo?.ip) || server?.ai?.summary?.camera || camInfo?.ip || lastCamIp || "").trim();
const AI_STALE_MS = 6000;
let aiInfo = null, aiAt = 0;
const aiFresh = () => aiInfo?.online && aiAt && performance.now() - aiAt < AI_STALE_MS;
const aiHost = () => location.hostname || "localhost";
const aiPort = () => Number(server?.aiPort) || 8101;
const useAiView = () => $("camView").value === "ai";
let server = null, serverCheckedAt = 0, camWaitingAi = false, aiRetries = 0;
const sleep = ms => new Promise(res => setTimeout(res, ms));
async function serverStatus() {
  try {
    const ctrl = new AbortController(); const t = setTimeout(() => ctrl.abort(), 6000);
    const r = await fetch("/api/status", { cache: "no-store", signal: ctrl.signal }); clearTimeout(t);
    if (!r.ok) throw new Error(r.status);
    server = await r.json();
    const sm = server?.ai?.summary;
    if (sm && sm.online && !(aiInfo && aiAt && performance.now() - aiAt < 3000 && aiInfo.updatedAt > (sm.updatedAt || 0))) {
      aiInfo = sm; aiAt = performance.now();
      if (sm.camera) rememberCam(sm.camera);
      if (serverStatus.prevSightings !== undefined && Number(sm.sightings) > serverStatus.prevSightings && !cloud.ready) personFound({ fix: !!telem?.gps?.fix });
      serverStatus.prevSightings = Number(sm.sightings) || 0;
    }
  } catch (e) { server = null; }
  serverCheckedAt = performance.now();
  renderServer();
  if (server && !camHost()) findCameraOnWifi();
  return server;
}
function renderServer() {
  $("serverStatus").textContent = server ? (server.ai.running ? (server.ai.ready ? "AI RUNNING" : "AI STARTING") : "AI IDLE") : "NOT RUNNING";
  $("serverText").textContent = server ? `${server.server} · AI stops ${server.ai.running ? `in ${server.ai.idleStopInS}s if unwatched` : "when unwatched"}` : "start ARROW (desktop shortcut) for AI + Excel";
  $("excelBtn").classList.toggle("disabled", !server); $("galleryBtn").classList.toggle("disabled", !server);
}
function aiWanted() { return !powerSaver && ((camOn && useAiView()) || (mode !== "MANUAL" && !emergency)); }
function aiKeepalive() { if (server) fetch(`/api/ai/keepalive${camHost() ? `?cam=${encodeURIComponent(camHost())}` : ""}`, { method: "POST", cache: "no-store" }).catch(() => {}); }
let camSearchAt = 0;
async function findCameraOnWifi(force = false) {
  if (!server || (!force && performance.now() - camSearchAt < 30000)) return;
  camSearchAt = performance.now();
  try {
    const r = await fetch("/api/find-camera", { cache: "no-store" });
    const j = await r.json();
    if (j.ip) { rememberCam(j.ip); logEvent(`Camera found on the Wi-Fi at ${j.ip}`, "ok"); renderCamera(); maybeAutoStartCamera(); }
  } catch (e) {}
}
setInterval(() => { if (aiWanted()) aiKeepalive(); }, 10000);
setInterval(serverStatus, 4000);
async function waitForAi() {
  const t0 = performance.now();
  let misses = 0;
  while (camOn && camWaitingAi) {
    const st = await serverStatus();
    misses = st ? 0 : misses + 1;
    if (st?.ai?.ready) {
      camWaitingAi = false;
      camPlaceholder("Connecting to AI view…", "Opening the annotated stream.");
      camImg.src = `http://${aiHost()}:${aiPort()}/stream?t=${Date.now()}`;
      return;
    }
    const last = (st?.ai?.log || []).filter(Boolean).slice(-1)[0] || "";
    camPlaceholder("Starting AI…", last ? `AI: ${last.slice(0, 140)}` : "Loading the person detector and connecting to the camera (≈10–20 s the first time).");
    if (!st && misses < 6) { await sleep(1500); continue; }
    if (!st) { cameraStop({ badge: "NO SERVER", title: "ARROW server not running", text: "Open ARROW from the desktop shortcut (it starts the server + AI), or switch VIEW to Direct camera." }); return; }
    if (performance.now() - t0 > 150000) {
      cameraStop({ badge: "AI ERROR", title: "AI didn't start", text: st.ai.error || last || "See ai.log in the arrow_ai folder." }); return;
    }
    aiKeepalive();
    await sleep(1500);
  }
}
const camFresh = () => camInfoAt && performance.now() - camInfoAt < CAM_STALE_MS;

function camBadge(text, cls) {
  const b = $("camBadge"); b.textContent = text;
  b.classList.toggle("live", cls === "live"); b.classList.toggle("warn", cls === "warn");
}
function camPlaceholder(title, text) { $("camPhTitle").textContent = title; $("camPhText").textContent = text; }

function renderCamera() {
  const host = camHost();
  camToggle.disabled = !host;
  camToggle.textContent = camOn ? "CAMERA OFF" : "CAMERA ON";
  camToggle.classList.toggle("on", camOn);
  $("saverBtn").textContent = powerSaver ? "POWER SAVER ON" : "POWER SAVER";
  $("saverBtn").classList.toggle("saver-on", powerSaver);
  $("camAddr").textContent = host || "—";
  const ctlOn = camOn && camGotFrame;
  flashSlider.disabled = camBright.disabled = camRes.disabled = !ctlOn;
  $("camSensor").textContent = camInfo?.sensor || "—";
  $("camSeen").textContent = camInfoAt ? `${Math.round((performance.now() - camInfoAt) / 1000)} s ago` : "never";
  if (camOn) {
    camBadge(camGotFrame ? (useAiView() ? "AI LIVE" : "LIVE") : camWaitingAi ? "AI STARTING" : "CONNECTING", camGotFrame ? "live" : "");
  } else if (powerSaver) {
    camBadge("SLEEPING", "");
    camPlaceholder("Power saver on", "Camera, flash and AI are off to save battery. The camera's sensor sleeps and its Wi-Fi idles. Press CAMERA ON to turn the camera back on.");
  } else if (camError) {
    camBadge(camError.badge || "UNREACHABLE", "warn");
    camPlaceholder(camError.title, camError.text);
  } else if (!host) {
    camBadge("NOT FOUND", "warn");
    camPlaceholder("No camera found yet", "Power the ESP32-CAM and wait ~20 s. With internet it announces itself through Firebase; without, the ARROW server searches this Wi-Fi for it. You can also type its IP below.");
  } else if (!camOverride && !camFresh()) {
    camBadge("OFFLINE?", "warn");
    camPlaceholder("Camera hasn't reported recently", `Last address: ${host}. You can still try CAMERA ON.`);
  } else {
    camBadge("READY", "");
    camPlaceholder("Camera off", "Press CAMERA ON to start the live view. The sensor sleeps while it's off to stay cool.");
  }
}

async function pollCamStatus() {
  const host = camHost();
  if (!camOn || !host) return;
  try {
    const ctrl = new AbortController(); const t = setTimeout(() => ctrl.abort(), 2500);
    const j = await (await fetch(`http://${host}/status`, { signal: ctrl.signal, cache: "no-store" })).json();
    clearTimeout(t);
    $("camFps").textContent = useAiView() && aiFresh() ? `${Number(aiInfo.fps || 0).toFixed(1)} AI / ${Number(j.fps || 0).toFixed(0)} cam` : Number(j.fps || 0).toFixed(1);
    syncCamControls(j.settings);
    $("camSensor").textContent = j.sensor || "—";
  } catch (e) { $("camFps").textContent = "—"; }
}

function cameraStart() {
  const host = camHost(); if (!host) return;
  camOn = true; camGotFrame = false; camError = null;
  camFrame.classList.remove("streaming");
  if (useAiView() && server) {
    camWaitingAi = true; aiRetries = 0; aiKeepalive();
    camPlaceholder("Starting AI…", "Loading the person detector and connecting to the camera.");
    clearInterval(camStatusTimer); camStatusTimer = setInterval(pollCamStatus, 2000);
    renderCamera(); waitForAi(); return;
  }
  if (useAiView()) {
    if (!aiFresh()) {
      camOn = false;
      camError = { badge: "AI OFF", title: "AI script not running",
        text: "Start it on the laptop: python arrow_person_detect.py — or switch VIEW to Direct camera." };
      renderCamera(); return;
    }
    camPlaceholder("Connecting to AI…", "Opening the annotated stream from the laptop.");
    camImg.src = `http://${aiHost()}:${aiPort()}/stream?t=${Date.now()}`;
  } else {
    if (aiFresh()) toast("AI is already watching the camera — a second viewer halves the frame rate.");
    camPlaceholder("Connecting…", "Waking the sensor (≈0.5 s) and opening the stream.");
    camImg.src = `http://${host}:81/stream?t=${Date.now()}`;
  }
  clearInterval(camStatusTimer); camStatusTimer = setInterval(pollCamStatus, 2000);
  renderCamera();
}
function cameraStop(reason) {
  if (camOn && Number(flashSlider.value) > 0) camSend("flash", 0);
  flashSlider.value = 0; showFlash(0);
  camOn = false; camGotFrame = false; camWaitingAi = false;
  camImg.removeAttribute("src"); camImg.src = "";
  camFrame.classList.remove("streaming");
  clearInterval(camStatusTimer); camStatusTimer = null;
  $("camFps").textContent = "—";
  camError = reason || null;
  renderCamera();
}
camImg.addEventListener("load", () => {
  if (!camOn) return;
  if (!useAiView()) rememberCam(camHost());
  camGotFrame = true; camFrame.classList.add("streaming"); renderCamera();
});
camImg.addEventListener("error", () => {
  if (!camOn || camWaitingAi) return;
  if (useAiView() && server && aiRetries < 3) {
    aiRetries++; camGotFrame = false; camFrame.classList.remove("streaming"); camWaitingAi = true; waitForAi(); renderCamera(); return;
  }
  cameraStop({ badge: "UNREACHABLE", title: "Can't reach the camera",
    text: `No stream from ${camHost()}. This device must be on the same Wi-Fi/hotspot as the camera.` });
});
camToggle.addEventListener("click", () => {
  if (camOn) { cameraStop(); return; }
  if (powerSaver) setPowerSaver(false);
  cameraStart();
});
function setPowerSaver(on) {
  powerSaver = on;
  try { localStorage.setItem("arrowPowerSaver", on ? "1" : "0"); } catch (e) {}
  if (on) {
    if (camOn) cameraStop();
    else if (Number(flashSlider.value) > 0) { camSend("flash", 0); flashSlider.value = 0; showFlash(0); }
    if (server) fetch("/api/ai/stop", { method: "POST", cache: "no-store" }).catch(() => {});
    logEvent("Power saver ON: camera, flash and AI off", "ok");
    toast("Power saver on: camera and AI are off");
  } else {
    logEvent("Power saver OFF", "ok");
  }
  renderCamera();
}
$("saverBtn").addEventListener("click", () => setPowerSaver(!powerSaver));
$("camView").addEventListener("change", () => {
  try { localStorage.setItem("arrowCamView", $("camView").value); } catch (e) {}
  if (camOn) { cameraStop(); cameraStart(); }
});
try { const v = localStorage.getItem("arrowCamView"); if (v === "ai" || v === "direct") $("camView").value = v; } catch (e) {}

let camCtlBusyUntil = 0;
async function camSend(name, val) {
  const host = camHost(); if (!host) return false;
  camCtlBusyUntil = performance.now() + 3000;
  try {
    const ctrl = new AbortController(); const t = setTimeout(() => ctrl.abort(), 2500);
    const r = await fetch(`http://${host}/control?var=${name}&val=${val}`, { signal: ctrl.signal, cache: "no-store" });
    clearTimeout(t);
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    return true;
  } catch (e) { toast(`Camera setting failed (${name}).`); return false; }
}
function showFlash(v) { $("flashValue").textContent = Number(v) > 0 ? `${v}%` : "OFF"; }
let flashTimer = null;
flashSlider.addEventListener("input", () => {
  if ($("autoFlash").checked) { $("autoFlash").checked = false; lsSet("arrowAutoFlash", false); toast("Auto flash off: you set the flash by hand"); }
  showFlash(flashSlider.value);
  clearTimeout(flashTimer); flashTimer = setTimeout(() => camSend("flash", flashSlider.value), 120);
});
camBright.addEventListener("change", async () => {
  const v = Number(camBright.value);
  await camSend("ae_level", v); await camSend("brightness", Math.max(-2, Math.min(2, v)));
});
camRes.addEventListener("change", () => camSend("framesize", camRes.value));
function syncCamControls(st) {
  if (!st || performance.now() < camCtlBusyUntil) return;
  if (st.flash !== undefined) { flashSlider.max = st.flashMax || 60; flashSlider.value = st.flash; showFlash(st.flash); }
  if (st.ae_level !== undefined && [...camBright.options].some(o => o.value == st.ae_level)) camBright.value = st.ae_level;
  if (st.framesize !== undefined && [...camRes.options].some(o => o.value == st.framesize)) camRes.value = st.framesize;
}
$("camIpSave").addEventListener("click", () => {
  camOverride = $("camIpInput").value.trim().replace(/^https?:\/\//, "").replace(/\/.*$/, "");
  try { camOverride ? localStorage.setItem("arrowCamIp", camOverride) : localStorage.removeItem("arrowCamIp"); } catch (e) {}
  if (camOn) cameraStop();
  toast(camOverride ? `Camera address set to ${camOverride}` : "Camera address: automatic");
  renderCamera();
});
document.addEventListener("visibilitychange", () => {
  if (document.hidden && camOn) cameraStop({ badge: "PAUSED", title: "Camera paused", text: "Turned off while this tab was hidden, to save heat and battery. Press CAMERA ON to resume." });
});
fbListen("rover/camera", snap => {
  const v = snap.val();
  if (v && typeof v === "object" && v.ip) { camInfo = v; camInfoAt = performance.now(); rememberCam(v.ip); }
  renderCamera();
  maybeAutoStartCamera();
});
let autoStarted = false;
try { const v = localStorage.getItem("arrowAutoCam2"); if (v !== null) $("autoCam").checked = v === "1"; } catch (e) {}
$("autoCam").addEventListener("change", () => { try { localStorage.setItem("arrowAutoCam2", $("autoCam").checked ? "1" : "0"); } catch (e) {} });
async function maybeAutoStartCamera() {
  if (powerSaver || autoStarted || camOn || !$("autoCam").checked || document.hidden || !camHost()) return;
  autoStarted = true;
  if (!serverCheckedAt) await serverStatus();
  if (!camOn) cameraStart();
}
serverStatus().then(maybeAutoStartCamera);
setInterval(renderCamera, 1000);
renderCamera();

function renderAi() {
  const b = $("aiBadge"), on = aiFresh();
  b.textContent = on ? `AI · ${Number(aiInfo.count) || 0} PEOPLE` : "AI OFF";
  b.classList.toggle("live", on && !(aiInfo.count > 0)); b.classList.toggle("warn", on && aiInfo.count > 0);
  $("aiPeople").textContent = on ? `${Number(aiInfo.count) || 0} now · ${Number(aiInfo.sightings) || 0} saved` : "—";
  const sv = server?.ai;
  chip("chipAi", on ? (aiInfo.count > 0 ? "warn" : "ok") : (sv?.running ? "warn" : ""),
       on ? `${Number(aiInfo.count) || 0} PEOPLE` : sv?.running ? "STARTING" : server ? "IDLE" : "OFF");
}
fbListen("rover/ai", snap => { const v = snap.val(); if (v && typeof v === "object" && v.online) { aiInfo = v; aiAt = performance.now(); } renderAi(); });
setInterval(renderAi, 1000);

let seenDet = null, peopleRows = [], peopleScope = "today", lastFirebaseItems = [], newKeys = new Set();
const todayStr = () => { const d = new Date(); return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, "0")}-${String(d.getDate()).padStart(2, "0")}`; };
function td(text, cls) { const c = document.createElement("td"); if (cls) c.className = cls; if (text instanceof Node) c.append(text); else c.textContent = text; return c; }
function mapLink(lat, lon) {
  const a = document.createElement("a"); a.target = "_blank"; a.rel = "noopener";
  a.href = `https://www.google.com/maps?q=${lat.toFixed(6)},${lon.toFixed(6)}`; a.textContent = "open ↗"; return a;
}
function renderPeople() {
  const rows = peopleScope === "today" ? peopleRows.filter(r => String(r.time).startsWith(todayStr())) : peopleRows;
  const body = $("peopleBody"); body.replaceChildren();
  for (const r of rows) {
    const tr = document.createElement("tr"); if (r.isNew) tr.className = "new";
    const lat = Number(r.lat), lon = Number(r.lon), fix = r.fix && Number.isFinite(lat) && Number.isFinite(lon);
    let img = "";
    if (r.thumb) { img = document.createElement("img"); img.src = r.thumb; img.alt = "person"; img.loading = "lazy"; }
    if (r.photoUrl && img) { const a = document.createElement("a"); a.href = r.photoUrl; a.target = "_blank"; a.rel = "noopener"; a.append(img); img = a; }
    tr.append(td(String(r.n ?? "")), td(img), td(r.person ? `P${r.person}` : "—", "person"),
      td(String(r.time || "").replace("T", "  ")),
      td(fix ? lat.toFixed(6) : "no fix", fix ? "" : "nofix"), td(fix ? lon.toFixed(6) : "—", fix ? "" : "nofix"),
      td(fix ? mapLink(lat, lon) : "—", fix ? "" : "nofix"), td(`${Math.round((Number(r.confidence) || 0) * 100)}%`));
    body.append(tr);
  }
  $("peopleCount").textContent = String(rows.length);
  mapPeople();
  $("peopleNote").hidden = rows.length > 0;
  $("peopleNote").textContent = peopleRows.length && !rows.length ? "No one found today — press ALL for earlier finds."
    : "No one found yet. When the AI confirms a person, their photo, time and the rover's GPS position are listed here.";
}
async function loadPeople() {
  if (server) {
    try {
      const j = await (await fetch("/api/sightings", { cache: "no-store" })).json();
      peopleRows = (j.rows || []).map(r => {
        const key = `${r.time}|${r.person}`;
        return { ...r, thumb: r.cropUrl || r.photoUrl, isNew: newKeys.has(key) };
      });
      renderPeople(); return;
    } catch (e) {   }
  }
  peopleRows = lastFirebaseItems.map(([key, d], i) => {
    const thumb = /^data:image\/jpeg;base64,[A-Za-z0-9+\/=]+$/.test(String(d.thumb || "")) ? d.thumb : "";
    const t = new Date(Number(d.t) || 0);
    return { n: lastFirebaseItems.length - i, person: d.person || "", time: t.getTime() ? `${todayStr()}T${t.toTimeString().slice(0, 8)}` : "",
             fix: !!d.fix, lat: d.lat, lon: d.lon, confidence: d.conf, thumb, isNew: newKeys.has(key) };
  });
  renderPeople();
}
$("peopleToday").addEventListener("click", () => { peopleScope = "today"; $("peopleToday").classList.add("active"); $("peopleAll").classList.remove("active"); renderPeople(); });
$("peopleAll").addEventListener("click", () => { peopleScope = "all"; $("peopleAll").classList.add("active"); $("peopleToday").classList.remove("active"); renderPeople(); });
$("excelBtn").addEventListener("click", e => {
  if (server) return;
  e.preventDefault();
  const head = ["#", "Person", "Time", "Latitude", "Longitude", "GPS", "Confidence %", "Map"];
  const lines = [head.join(",")].concat(peopleRows.map(r => [r.n, r.person ? `P${r.person}` : "", r.time,
    r.fix ? Number(r.lat).toFixed(6) : "", r.fix ? Number(r.lon).toFixed(6) : "", r.fix ? "fix" : "no fix",
    Math.round((Number(r.confidence) || 0) * 100), r.fix ? `https://www.google.com/maps?q=${Number(r.lat).toFixed(6)},${Number(r.lon).toFixed(6)}` : ""].join(",")));
  const a = document.createElement("a"); a.href = URL.createObjectURL(new Blob([lines.join("\n")], { type: "text/csv" }));
  a.download = `ARROW_people_found_${todayStr()}.csv`; a.click(); URL.revokeObjectURL(a.href);
});
setInterval(loadPeople, 30000);

function personFound(d) {
  if ($("stopOnPerson").checked && mode === "AUTONOMOUS" && !emergency) {
    specialMode("MANUAL"); toast(`Person found — AUTO stopped${d.fix ? ", GPS position saved" : ""}`);
  } else toast(`Person found${d.fix ? " — GPS position saved" : " (no GPS fix)"}`);
  logEvent(`Person found${d.person ? ` (P${d.person})` : ""}${d.fix ? " — GPS position saved" : " — no GPS fix"}`, "warn");
  loadPeople();
}
fbListen("rover/detections", snap => {
  const items = [];
  snap.forEach(c => { items.push([c.key, c.val() || {}]); });
  items.reverse();
  lastFirebaseItems = items;
  const fresh = seenDet ? items.filter(([k]) => !seenDet.has(k)) : [];
  for (const [, d] of fresh) newKeys.add(`${d.time}|${d.person}`);
  seenDet = new Set(items.map(i => i[0]));
  if (fresh.length) personFound(fresh[0][1]);
  loadPeople();
}, undefined, 12);

const TELEM_STALE_MS = 5000;
let telem = null, telemAt = 0, telemVia = "";
const battHist = [], trail = []; let homePt = null, lastBattState = "";
const gasHist = [];
let hazard = null, hazardLevel = "", missionLog = [];
const MISSION_MAX = 4 * 3600;
function computeHazard(g) {
  if (!g?.present || !g.warm || !g.baselineMv) return null;
  const r = Number(g.ratio) || 1;
  gasHist.push({ t: now(), r }); while (gasHist.length && now() - gasHist[0].t > 90000) gasHist.shift();
  const old = gasHist.find(p => now() - p.t <= 60000) || gasHist[0];
  const perMin = old && now() - old.t > 10000 ? (r - old.r) / ((now() - old.t) / 60000) : 0;
  const level = Math.max(0, Math.min(100, (r - 1.15) / 0.85 * 100));
  const trend = r > 1.15 ? Math.max(0, Math.min(100, (perMin - 0.1) / 0.4 * 100)) : 0;
  return { score: Math.round(Math.min(100, 0.8 * level + 0.2 * trend + (g.alert ? 20 : 0))), perMin };
}
const hazName = s => s < 25 ? "LOW" : s < 50 ? "MODERATE" : s < 75 ? "HIGH" : "SEVERE";
function recordMission(t) {
  const s = roverStatus || {}, d = s.dist || {}, b = t.battery || {}, g = t.gas || {}, p = t.gps || {};
  missionLog.push({
    time: new Date().toISOString(), uptimeS: Math.round((Number(t.uptimeMs) || 0) / 1000), mode: s.mode || "", armed: s.armed ? 1 : 0,
    auto: s.auto?.state || "", emergencyReturn: s.er?.active ? (s.er.why || "yes") : "",
    frontCm: d.front ?? "", leftCm: d.left ?? "", rightCm: d.right ?? "",
    battV: b.present ? b.volts : "", battPct: b.present ? b.percent : "", currentMa: b.present ? b.currentMa : "", power: b.source || "",
    gasRatio: g.baselineMv ? g.ratio : "", hazard: hazard ? hazard.score : "",
    lat: p.fix ? p.lat : "", lon: p.fix ? p.lon : "", sats: p.sats ?? "", rssi: s.rssi ?? "",
    link: wsOpen() ? "direct" : "cloud", rttMs: link.rttLast !== null ? Math.round(link.rttLast) : ""
  });
  if (missionLog.length > MISSION_MAX) missionLog.shift();
}
function csvCell(v) { const s = String(v ?? ""); return /[",\n]/.test(s) ? `"${s.replace(/"/g, '""')}"` : s; }
function exportMission() {
  const lines = [`# ARROW Lite mission log · exported ${new Date().toLocaleString()} · dashboard v17.0 · rover ${roverStatus?.fw || "?"}`, ""];
  lines.push("# TELEMETRY (one row per second)");
  const cols = missionLog.length ? Object.keys(missionLog[0]) : ["time"];
  lines.push(cols.join(","), ...missionLog.map(r => cols.map(k => csvCell(r[k])).join(",")));
  lines.push("", "# EVENTS", "time,level,event");
  for (const e of eventHist) lines.push(e.map(csvCell).join(","));
  lines.push("", "# PEOPLE FOUND", "n,person,time,lat,lon,confidence,photo");
  for (const r of peopleRows) lines.push([r.n, r.person ? `P${r.person}` : "", r.time, r.lat, r.lon, r.confidence, r.photoUrl || ""].map(csvCell).join(","));
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([lines.join("\n")], { type: "text/csv" }));
  a.download = `arrow_mission_${new Date().toISOString().slice(0, 16).replace(/[:T]/g, "-")}.csv`; a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 2000);
  logEvent(`Mission log exported (${missionLog.length} telemetry rows)`, "ok");
}
$("missionExport").addEventListener("click", exportMission);

function recordTelemetry(t) {
  hazard = computeHazard(t?.gas);
  if (hazard) {
    const lv = hazName(hazard.score);
    if (lv !== hazardLevel) {
      if (hazardLevel) logEvent(`Hazard ${lv} (${hazard.score}/100)`, hazard.score >= 50 ? "bad" : hazard.score >= 25 ? "warn" : "ok");
      hazardLevel = lv;
    }
  }
  if (t) recordMission(t);
  const b = t?.battery;
  if (b?.present && Number(b.volts) > 0) {
    const last = battHist[battHist.length - 1];
    const onUsb = b.source === "usb" || (b.source === undefined && Number(b.volts) < 5.5);
    if (!onUsb && (!last || now() - last.t > 2000)) battHist.push({ t: now(), v: Number(b.volts) });
    while (battHist.length && now() - battHist[0].t > 600000) battHist.shift();
    const st = b.critical ? "critical" : b.low ? "low" : "ok";
    const usb = b.source === "usb" || (b.source === undefined && Number(b.volts) < 5.5);
    if (!usb && st !== lastBattState) { if (st !== "ok") logEvent(`Battery ${st.toUpperCase()}: ${Number(b.volts).toFixed(2)} V`, st === "critical" ? "bad" : "warn"); lastBattState = st; }
  }
  const p = t?.gps;
  if (p && server && now() - (recordTelemetry.gpsPostAt || 0) > 1800) {
    recordTelemetry.gpsPostAt = now();
    fetch("/api/gps", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(p), cache: "no-store" }).catch(() => {});
  }
  if (p?.fix) {
    const lat = Number(p.lat), lon = Number(p.lon);
    if (Number.isFinite(lat) && Number.isFinite(lon) && (Number(p.hdop) || 99) <= 3.5) {
      const last = trail[trail.length - 1];
      if (!last || geoM(last, { lat, lon }) >= 1.5) { trail.push({ lat, lon }); if (trail.length > 1500) trail.shift(); saveTrail(); }
    }
  }
}
let lastSagEvents = -1;
function tile(id, cls, value, note, pct) {
  const el = $(id); el.classList.remove("ok", "warn", "bad", "missing"); if (cls) el.classList.add(cls);
  el.querySelector("b").textContent = value; el.querySelector("small").textContent = note;
  el.querySelector(".bar i").style.width = `${Math.max(0, Math.min(100, pct || 0))}%`;
}
function renderTelemetry() {
  const fresh = telem && now() - telemAt < TELEM_STALE_MS;
  $("telemAge").textContent = !telem ? "NO DATA" : fresh ? (telemVia === "ws" ? "LIVE · DIRECT" : "LIVE · CLOUD") : "STALE";
  $("telemAge").className = `tag ${fresh ? "live" : "warn"}`;
  const alerts = [];
  const ring = $("battRing");
  if (!fresh) {
    for (const id of ["tHaz", "tGas", "tGps"]) tile(id, "missing", "—", telem ? "no recent report" : "waiting for the rover", 0);
    $("battPct").textContent = "—"; $("battVolts").textContent = "— V"; ring.style.strokeDashoffset = 314.16;
    chip("chipBatt", "", "—");
  } else {
    const b = telem.battery || {}, g = telem.gas || {}, p = telem.gps || {};
    const usbOnly = b.present && (b.source === "usb" || (b.source === undefined && Number(b.volts) < 5.5));
    $("usbAlert").hidden = !usbOnly;
    if (!b.present) {
      $("battPct").textContent = "N/A"; $("battVolts").textContent = "INA219 not found"; ring.style.strokeDashoffset = 314.16;
      $("battAmps").textContent = $("battWatts").textContent = $("battCell").textContent = "—"; chip("chipBatt", "", "NONE");
    } else if (usbOnly) {
      $("battPct").textContent = "OFF"; $("battVolts").textContent = "motor pack off"; ring.style.strokeDashoffset = 314.16;
      $("battAmps").textContent = $("battWatts").textContent = $("battCell").textContent = "—";
      chip("chipBatt", "warn", "MOTOR PACK OFF"); $("hudBatt").textContent = "MOTOR PACK OFF";
    } else {
      const pct = Number(b.percent) || 0, v = Number(b.volts), rv = Number(b.restV) || v;
      const col = b.critical ? "var(--bad)" : b.low ? "var(--warn)" : "var(--ok)";
      $("battPct").textContent = `${pct}%`; $("battVolts").textContent = `${v.toFixed(2)} V PACK`;
      ring.style.strokeDashoffset = 314.16 * (1 - Math.max(0, Math.min(100, pct)) / 100); ring.style.stroke = col; ring.style.color = col;
      $("battAmps").textContent = `${(Number(b.currentMa) / 1000).toFixed(2)} A`;
      $("battWatts").textContent = `${Number(b.watts).toFixed(1)} W`;
      $("battCell").textContent = `${(v / 2).toFixed(2)} V`;
      chip("chipBatt", b.critical ? "bad" : b.low ? "warn" : "ok", `${v.toFixed(2)} V`);
      $("hudBatt").textContent = `BATT ${v.toFixed(2)} V ${pct}%`;
      if (b.empty) alerts.push(["BATTERY EMPTY", `${rv.toFixed(2)} V resting: the rover stops after 30 s to protect the cells. Charge now.`]);
      else if (b.critical) alerts.push(["BATTERY CRITICAL", `${rv.toFixed(2)} V resting: motors limited to 45 %. Drive back and charge.`]);
      else if (b.low) alerts.push(["BATTERY LOW", `${rv.toFixed(2)} V resting: head back and charge soon.`]);
      if (Number(b.sagEvents) > lastSagEvents) { if (lastSagEvents >= 0) logEvent(`Battery dipped under load (${Number(b.minV || v).toFixed(2)} V): motors eased automatically to keep the rover powered`, "warn"); }
      if (b.sagEvents !== undefined) lastSagEvents = Number(b.sagEvents);
    }
    if (!g.present) tile("tGas", "missing", "not wired", "no signal on GPIO 36", 0);
    else if (!g.warm) tile("tGas", "warn", "warming", `heater warm-up · ${g.warmLeftS} s left`, 100 - g.warmLeftS / 60 * 100);
    else if (!g.baselineMv) tile("tGas", "warn", "learning", "measuring clean-air baseline…", 50);
    else {
      tile("tGas", g.alert ? "bad" : g.ratio >= 1.3 ? "warn" : "ok", `×${Number(g.ratio).toFixed(2)}`,
           `${g.aoMv} mV vs clean air ${g.baselineMv} mV${g.alert ? " · GAS DETECTED" : ""}`, (g.ratio - 1) / 0.6 * 100);
      if (g.alert) alerts.push(["GAS DETECTED", `MQ-6 reading is ${Number(g.ratio).toFixed(2)}× the clean-air level (LPG / propane / butane range).`]);
    }
    if (!hazard) tile("tHaz", g.present ? "warn" : "missing", "—", g.present ? "waits for the gas sensor to warm up" : "needs the MQ-6", 0);
    else {
      const sc = hazard.score, lv = hazName(sc);
      const onUsb = b.present && (b.source === "usb" || (b.source === undefined && Number(b.volts) < 5.5));
      tile("tHaz", onUsb ? "warn" : sc >= 50 ? "bad" : sc >= 25 ? "warn" : "ok", `${sc} · ${lv}`,
           `gas ×${Number(g.ratio).toFixed(2)} · ${hazard.perMin >= 0 ? "+" : ""}${hazard.perMin.toFixed(2)}/min${onUsb ? " · on USB power the gas sensor drifts — trust it on battery" : ""}`, sc);
      if (sc >= 50 && !onUsb) alerts.push([`HAZARD ${lv}`, `Hazard score ${sc}/100 — gas ${Number(g.ratio).toFixed(2)}× clean air and ${hazard.perMin > 0.05 ? "rising" : "steady"}. Keep people away.`]);
    }
    if (!p.present || !p.fix) { for (const id of ["gLat", "gLon", "gAcc", "gSpd", "gAlt"]) $(id).textContent = "—"; $("gSats").textContent = p.present ? `${p.sats || 0} in view` : "—"; }
    if (!p.present) { tile("tGps", "missing", "not wired", "no data on GPIO 16", 0); $("gpsLine").textContent = "GPS not connected."; $("hudGps").textContent = "GPS —"; }
    else if (!p.fix) { tile("tGps", "warn", "searching", `${p.sats || 0} satellites in view`, (p.sats || 0) / 8 * 100); $("gpsLine").textContent = "No fix yet: outdoors with open sky, 1–5 min after power-on."; $("hudGps").textContent = `GPS ${p.sats || 0} SAT · NO FIX`; }
    else {
      const acc = Math.max(2, Math.round((Number(p.hdop) || 1) * 4));
      tile("tGps", Number(p.hdop) > 3 ? "warn" : "ok", `${p.sats} sats`, `HDOP ${p.hdop} · about ±${acc} m${Number(p.hdop) > 3 ? " · weak, open sky helps" : ""}`, Math.min(100, p.sats / 10 * 100));
      const lat = Number(p.lat), lon = Number(p.lon);
      $("gLat").textContent = `${lat.toFixed(6)}°`; $("gLon").textContent = `${lon.toFixed(6)}°`;
      $("gSats").textContent = `${p.sats} · HDOP ${Number(p.hdop).toFixed(1)}`; $("gAcc").textContent = `±${acc} m`;
      const crs = roverHeading();
      $("gSpd").textContent = `${Number(p.speedKmh || 0).toFixed(1)} km/h${crs !== null ? ` · ${Math.round(crs)}° ${compass(crs)}` : ""}`;
      $("gAlt").textContent = `${Math.round(Number(p.altM) || 0)} m${p.utc ? ` · ${String(p.utc).slice(11, 19)} UTC` : ""}`;
      mapRover(lat, lon, acc, crs);
      const utc = String(p.utc || "").replace(/[^0-9TZ:\-]/g, "").replace("T", " ").replace("Z", " UTC");
      const line = $("gpsLine"); line.textContent = "Position ";
      const bEl = document.createElement("b"); bEl.textContent = `${lat.toFixed(6)}, ${lon.toFixed(6)}`; line.append(bEl, " · ");
      const a = document.createElement("a"); a.textContent = "open map"; a.target = "_blank"; a.rel = "noopener";
      a.href = `https://www.openstreetmap.org/?mlat=${lat.toFixed(6)}&mlon=${lon.toFixed(6)}#map=18/${lat.toFixed(6)}/${lon.toFixed(6)}`;
      line.append(a, " · ");
      const cp = document.createElement("a"); cp.href = "#"; cp.textContent = "copy coordinates";
      cp.addEventListener("click", ev => { ev.preventDefault(); navigator.clipboard?.writeText(`${lat.toFixed(6)}, ${lon.toFixed(6)}`).then(() => toast("Coordinates copied"), () => toast(`${lat.toFixed(6)}, ${lon.toFixed(6)}`)); });
      line.append(cp, utc ? ` · ${utc}` : "");
      $("hudGps").textContent = `${lat.toFixed(5)}, ${lon.toFixed(5)}`;
    }
  }
  { const p = fresh ? telem.gps || {} : null, g = fresh ? telem.gas || {} : null;
    chip("chipGps", !p || !p.present ? "" : p.fix ? "ok" : "warn", !p ? "—" : !p.present ? "NONE" : p.fix ? `${p.sats} SATS` : "SEARCHING");
    chip("chipGas", !g || !g.present ? "" : g.alert ? "bad" : !g.warm || !g.baselineMv ? "warn" : "ok",
         !g ? "—" : !g.present ? "NONE" : g.alert ? "ALERT" : !g.warm ? "WARMING" : !g.baselineMv ? "LEARNING" : `×${Number(g.ratio).toFixed(2)}`); }
  renderLight(fresh ? telem.light : null);
  $("telemAlert").hidden = !alerts.length;
  if (alerts.length) { $("telemAlertTitle").textContent = alerts[0][0]; $("telemAlertText").textContent = alerts.map(a => a[1]).join(" "); }
}
fbListen("rover/telemetry", snap => {
  const v = snap.val();
  if (v && typeof v === "object" && !(telemVia === "ws" && now() - telemAt < 3000)) { telem = v; telemAt = now(); telemVia = "fb"; recordTelemetry(v); }
  renderTelemetry();
});
setInterval(renderTelemetry, 1000);
renderTelemetry();

const CSS = n => getComputedStyle(document.documentElement).getPropertyValue(n).trim();
function fitCanvas(cv) {
  const dpr = window.devicePixelRatio || 1, w = cv.clientWidth, h = cv.height / (cv._dpr || 1);
  if (cv._w !== w || cv._dpr !== dpr) { cv._w = w; cv._h = h; cv._dpr = dpr; cv.width = Math.round(w * dpr); cv.height = Math.round(h * dpr); cv.style.height = `${h}px`; }
  const ctx = cv.getContext("2d"); ctx.setTransform(dpr, 0, 0, dpr, 0, 0); return [ctx, w, cv._h];
}
let sweep = 0, radarT = 0; const dispD = { left: null, front: null, right: null };
function drawRadar(ts) {
  const dt = Math.min(0.1, Math.max(0, ((ts || 0) - radarT) / 1000)); radarT = ts || 0;
  const cv = $("radar"); const [c, w, h] = fitCanvas(cv);
  c.clearRect(0, 0, w, h);
  const cx = w / 2, cy = h - 18, R = Math.min(w / 2 - 14, h - 34);
  const MAXCM = 300, rOf = cm => Math.sqrt(Math.min(cm, MAXCM) / MAXCM) * R;
  const cyan = CSS("--cyan"), dim = CSS("--faint"), bad = CSS("--bad"), warn = CSS("--warn");
  c.lineWidth = 1; c.font = "10px JetBrains Mono, monospace"; c.textAlign = "left";
  for (const cm of [20, 50, 100, 200, 300]) {
    c.beginPath(); c.arc(cx, cy, rOf(cm), Math.PI * 1.08, Math.PI * 1.92);
    c.strokeStyle = cm === 20 ? bad : "rgba(61,219,217,.18)"; c.setLineDash(cm === 20 ? [4, 4] : []); c.stroke(); c.setLineDash([]);
    c.fillStyle = cm === 20 ? bad : dim; c.fillText(cm >= 100 ? `${cm / 100} m` : `${cm}`, cx + 4, cy - rOf(cm) - 2);
  }
  for (const deg of [-60, -30, 0, 30, 60]) {
    const a = (deg - 90) * Math.PI / 180; c.beginPath(); c.moveTo(cx, cy); c.lineTo(cx + Math.cos(a) * R, cy + Math.sin(a) * R);
    c.strokeStyle = "rgba(61,219,217,.07)"; c.stroke();
  }
  sweep = (sweep + 0.012) % 1; const sa = (-150 + sweep * 120) * Math.PI / 180;
  const g = c.createLinearGradient(cx, cy, cx + Math.cos(sa) * R, cy + Math.sin(sa) * R); g.addColorStop(0, "rgba(61,219,217,.25)"); g.addColorStop(1, "rgba(61,219,217,0)");
  c.beginPath(); c.moveTo(cx, cy); c.arc(cx, cy, R, sa - .12, sa); c.closePath(); c.fillStyle = g; c.fill();
  const s = roverStatus, online = lastStatusAt && now() - lastStatusAt < 5000, d = online && s?.dist ? s.dist : null;
  const beams = [["left", -45], ["front", 0], ["right", 45]];
  for (const [key, deg] of beams) {
    const target = d ? Number(d[key]) : NaN;
    if (target > 0) dispD[key] = dispD[key] > 0 ? dispD[key] + (target - dispD[key]) * Math.min(1, dt * 9) : target;
    else dispD[key] = target;
    const v = dispD[key], a0 = (deg - 90 - 15) * Math.PI / 180, a1 = (deg - 90 + 15) * Math.PI / 180;
    let r = 0, col = dim, alpha = .18, label = "—";
    if (v > 0) { r = rOf(v); col = v < 20 ? bad : v < 50 ? warn : cyan; alpha = .32; label = `${v.toFixed(0)} cm`; }
    else if (v === -2) { r = R; col = cyan; alpha = .07; label = "> 3 m"; }
    else if (d) { r = R * .35; col = dim; alpha = .12; label = "no echo"; }
    if (r > 0) {
      c.beginPath(); c.moveTo(cx, cy); c.arc(cx, cy, r, a0, a1); c.closePath();
      c.globalAlpha = alpha; c.fillStyle = col; c.fill(); c.globalAlpha = 1;
      if (v > 0) { c.beginPath(); c.arc(cx, cy, r, a0, a1); c.strokeStyle = col; c.lineWidth = 3; c.shadowColor = col; c.shadowBlur = 10; c.stroke(); c.shadowBlur = 0; c.lineWidth = 1; }
      else if (d && !(v === -2)) { c.beginPath(); c.arc(cx, cy, r, a0, a1); c.strokeStyle = col; c.setLineDash([3, 4]); c.stroke(); c.setLineDash([]); }
    }
    const am = (deg - 90) * Math.PI / 180, lr = Math.max(r, R * .3) + 14;
    c.fillStyle = v > 0 ? col : dim; c.textAlign = "center"; c.font = "600 11px JetBrains Mono, monospace";
    c.fillText(`${key.toUpperCase()} ${label}`, cx + Math.cos(am) * Math.min(lr, R + 4), Math.max(12, cy + Math.sin(am) * Math.min(lr, R + 4)));
  }
  c.save(); c.translate(cx, cy); c.fillStyle = s?.obstacle ? bad : cyan; c.shadowColor = c.fillStyle; c.shadowBlur = 12;
  c.beginPath(); c.moveTo(0, -12); c.lineTo(9, 8); c.lineTo(0, 4); c.lineTo(-9, 8); c.closePath(); c.fill(); c.restore();
  requestAnimationFrame(drawRadar);
}
requestAnimationFrame(drawRadar);

function spark(cv, pts, { min, max, color, unit, fmt = v => v.toFixed(0), window: win, marks = [] }) {
  const [c, w, h] = fitCanvas(cv); c.clearRect(0, 0, w, h);
  const pad = 6, t1 = now(), t0 = t1 - win, X = t => pad + (t - t0) / win * (w - 2 * pad), Y = v => h - pad - (v - min) / (max - min) * (h - 2 * pad);
  c.strokeStyle = "rgba(61,219,217,.08)"; c.lineWidth = 1;
  for (let i = 1; i < 4; i++) { const yy = pad + i * (h - 2 * pad) / 4; c.beginPath(); c.moveTo(pad, yy); c.lineTo(w - pad, yy); c.stroke(); }
  c.fillStyle = CSS("--faint"); c.font = "10px JetBrains Mono, monospace"; c.textAlign = "left";
  c.fillText(`${fmt(max)}${unit}`, pad + 2, pad + 10); c.fillText(`${fmt(min)}${unit}`, pad + 2, h - pad - 2);
  for (const m of marks) { c.strokeStyle = m.color; c.setLineDash([3, 3]); const yy = Y(m.v); c.beginPath(); c.moveTo(pad, yy); c.lineTo(w - pad, yy); c.stroke(); c.setLineDash([]); }
  const p = pts.filter(q => q.t >= t0 && q.v !== null && Number.isFinite(q.v));
  if (p.length > 1) {
    c.beginPath();
    const P = p.map(q => [X(q.t), Y(Math.max(min, Math.min(max, q.v)))]);
    c.moveTo(P[0][0], P[0][1]);
    for (let i = 1; i < P.length - 1; i++) { const mx = (P[i][0] + P[i + 1][0]) / 2, my = (P[i][1] + P[i + 1][1]) / 2; c.quadraticCurveTo(P[i][0], P[i][1], mx, my); }
    c.lineTo(P[P.length - 1][0], P[P.length - 1][1]);
    c.strokeStyle = color; c.lineWidth = 1.6; c.stroke();
    c.lineTo(X(p[p.length - 1].t), h - pad); c.lineTo(X(p[0].t), h - pad); c.closePath();
    const g = c.createLinearGradient(0, 0, 0, h); g.addColorStop(0, color + "55"); g.addColorStop(1, color + "00"); c.fillStyle = g; c.fill();
  }
  if (p.length) { const q = p[p.length - 1]; c.beginPath(); c.arc(X(q.t), Y(Math.max(min, Math.min(max, q.v))), 3.2, 0, 7); c.fillStyle = color; c.shadowColor = color; c.shadowBlur = 8; c.fill(); c.shadowBlur = 0;
    c.textAlign = "right"; c.fillStyle = color; c.font = "600 11px JetBrains Mono, monospace"; c.fillText(`${fmt(q.v)}${unit}`, w - pad - 2, pad + 10); }
  return c;
}
function drawCharts() {
  const cut = now() - 60000; while (rttHist.length && rttHist[0].t < cut) rttHist.shift();
  const pts = rttHist.filter(r => r.ms !== null).map(r => ({ t: r.t, v: r.ms }));
  const top = Math.max(100, ...pts.map(p => p.v)) * 1.1;
  const c = spark($("linkChart"), pts, { min: 0, max: Math.ceil(top / 50) * 50, color: "#3ddbd9", unit: " ms", window: 60000, marks: [{ v: 600, color: "rgba(255,204,51,.5)" }] });
  const w = $("linkChart")._w, h = $("linkChart")._h;
  c.fillStyle = "#f43f5e"; for (const r of rttHist.filter(r => r.lost)) { const xx = 6 + (r.t - (now() - 60000)) / 60000 * (w - 12); c.fillRect(xx - 1, 6, 2, h - 12); }
  const bp = battHist.map(b => ({ t: b.t, v: b.v }));
  spark($("battChart"), bp, { min: 6.4, max: 8.6, color: "#34d399", unit: " V", fmt: v => v.toFixed(2), window: 600000,
    marks: [{ v: 7.0, color: "rgba(255,204,51,.6)" }, { v: 6.6, color: "rgba(255,77,94,.7)" }] });
  drawTrail(); drawPlan();
}
setInterval(drawCharts, 500);

function setPlanner(v, quiet) {
  plannerSel = v; try { localStorage.setItem("arrowPlanner", v); } catch (e) {}
  $("planAstar").classList.toggle("active", v === "astar"); $("planGreedy").classList.toggle("active", v === "greedy"); $("planTrail").classList.toggle("active", v === "trail");
  if (!quiet) { queueWrite(true); logEvent(`Route planner → ${v === "astar" ? "A*" : v === "greedy" ? "Greedy best-first" : "Trail (breadcrumbs)"}`, "info"); }
}
$("planAstar").addEventListener("click", () => setPlanner("astar"));
$("planGreedy").addEventListener("click", () => setPlanner("greedy"));
$("planTrail").addEventListener("click", () => setPlanner("trail"));
setPlanner(plannerSel, true);
$("planDemoBtn").addEventListener("click", () => {
  if (!wsOpen()) { toast("Planner demo needs the direct link to the rover"); return; }
  pendingPlanDemo = true; pendingPlanDemoAt = now(); queueWrite(true);
  logEvent("Planner demo: the rover is running A* and Greedy on a test map", "info");
});
setInterval(() => { if (pendingPlanDemo && now() - pendingPlanDemoAt > 3000) pendingPlanDemo = false; }, 500);
function renderPlanStats() {
  const m = planMsg; if (!m) return;
  const tag = $("planTag");
  if (m.demo) {
    tag.textContent = "DEMO"; tag.className = "tag warn"; $("lgGreedy").hidden = false;
    const ms = us => (us / 1000).toFixed(us < 10000 ? 2 : 1);
    const ratio = m.exp2 ? (m.exp / m.exp2).toFixed(1) : "—";
    $("planStats").textContent = `Demo map, planned on the rover. A* (solid): ${m.len} m, searched ${m.exp} cells in ${ms(m.us)} ms. ` +
      `Greedy (dashed): ${m.len2} m, searched ${m.exp2} cells in ${ms(m.us2)} ms. A* finds the lowest-cost route, preferring ground already driven ` +
      `(unexplored cells cost 3×); Greedy heads straight for home and searched ${ratio}× fewer cells. The real map returns in 1 min.`;
  } else {
    $("lgGreedy").hidden = true;
    const a = roverStatus?.auto || {};
    if (!m.home) { tag.textContent = "NO HOME"; tag.className = "tag"; $("planStats").textContent = "The map starts at HOME: it appears once the GPS has a fix (or press SET HOME HERE)."; return; }
    if (m.algo === "Trail") { tag.textContent = "TRAIL"; tag.className = "tag"; $("planStats").textContent = "Trail mode: RETURN retraces the GPS breadcrumbs and drives round obstacles. The map still records blocked cells."; return; }
    tag.textContent = m.ok ? m.algo : "NO ROUTE"; tag.className = `tag ${m.ok ? "live" : "warn"}`;
    $("planStats").textContent = m.ok
      ? `${m.algo} route: ${m.len} m home, searched ${m.exp} cells in ${(m.us / 1000).toFixed(2)} ms · ${a.replans ?? 0} plans so far · ${a.blocked ?? 0} blocked cells.`
      : "No route planned yet. RETURN plans one when it starts (and again when an obstacle blocks the way).";
  }
}
function drawPlan() {
  const cv = $("planMap"); const [c, w, h] = fitCanvas(cv); c.clearRect(0, 0, w, h);
  const m = planMsg;
  c.fillStyle = CSS("--faint"); c.font = "11px Chakra Petch, sans-serif"; c.textAlign = "center";
  if (!m || !m.w) { c.fillText(wsOpen() ? "Route map appears once HOME is set (or press Planner demo)" : "Route map needs the direct link", w / 2, h / 2); return; }
  const cs = Math.max(4, Math.min((w - 20) / m.w, (h - 20) / m.h)), ox = (w - cs * m.w) / 2, oy = (h - cs * m.h) / 2;
  const X = gx => ox + (gx - m.x0 + .5) * cs, Y = gy => oy + (m.h - 1 - (gy - m.y0) + .5) * cs;
  for (let j = 0; j < m.h; j++) for (let i = 0; i < m.w; i++) {
    const v = m.g.charCodeAt(j * m.w + i) - 48, px = ox + i * cs, py = oy + (m.h - 1 - j) * cs;
    c.strokeStyle = "rgba(124,150,230,.07)"; c.strokeRect(px + .5, py + .5, cs - 1, cs - 1);
    if (v === 1) { c.fillStyle = "rgba(61,219,217,.22)"; c.fillRect(px + 1, py + 1, cs - 2, cs - 2); }
    if (v === 2) { c.fillStyle = "rgba(244,63,94,.85)"; c.fillRect(px + 1.5, py + 1.5, cs - 3, cs - 3); }
  }
  const line = (arr, style, dash, width) => {
    if (!arr || arr.length < 4) return;
    c.beginPath(); for (let k = 0; k < arr.length; k += 2) { const a = X(arr[k]), b = Y(arr[k + 1]); k ? c.lineTo(a, b) : c.moveTo(a, b); }
    c.strokeStyle = style; c.lineWidth = width; c.setLineDash(dash); c.lineJoin = "round"; c.lineCap = "round"; c.stroke(); c.setLineDash([]);
  };
  if (m.path2) line(m.path2, CSS("--amber"), [5, 5], 2);
  if (m.path) { const g = c.createLinearGradient(0, 0, w, h); g.addColorStop(0, "#3ddbd9"); g.addColorStop(1, "#5b8def"); c.shadowColor = "#3ddbd9"; c.shadowBlur = 8; line(m.path, g, [], 3); c.shadowBlur = 0; }
  if (m.home) { c.fillStyle = "#9b87f5"; c.beginPath(); c.arc(X(0), Y(0), Math.max(4, cs * .32), 0, 7); c.fill(); c.fillStyle = CSS("--dim"); c.fillText("HOME", X(0), Y(0) - cs * .5 - 3); }
  c.fillStyle = "#34d399"; c.shadowColor = "#34d399"; c.shadowBlur = 10; c.beginPath(); c.arc(X(m.rx), Y(m.ry), Math.max(4, cs * .3), 0, 7); c.fill(); c.shadowBlur = 0;
  c.textAlign = "left"; c.fillStyle = CSS("--dim"); c.fillText(`${m.cell} m cells · north up`, 8, h - 8);
}

function sunTimes(date, lat, lng) {
  const rad = Math.PI / 180, dayMs = 864e5, J1970 = 2440588, J2000 = 2451545, J0 = 0.0009, e = rad * 23.4397;
  const d = date.valueOf() / dayMs - 0.5 + J1970 - J2000, lw = rad * -lng, phi = rad * lat;
  const n = Math.round(d - J0 - lw / (2 * Math.PI)), ds = J0 + lw / (2 * Math.PI) + n;
  const M = rad * (357.5291 + 0.98560028 * ds), C = rad * (1.9148 * Math.sin(M) + 0.02 * Math.sin(2 * M) + 0.0003 * Math.sin(3 * M));
  const L = M + C + rad * 102.9372 + Math.PI, dec = Math.asin(Math.sin(e) * Math.sin(L));
  const noon = J2000 + ds + 0.0053 * Math.sin(M) - 0.0069 * Math.sin(2 * L);
  const w = Math.acos((Math.sin(-0.833 * rad) - Math.sin(phi) * Math.sin(dec)) / (Math.cos(phi) * Math.cos(dec)));
  const set = J2000 + J0 + (w + lw) / (2 * Math.PI) + n + 0.0053 * Math.sin(M) - 0.0069 * Math.sin(2 * L), rise = noon - (set - noon);
  const toDate = j => new Date((j + 0.5 - J1970) * dayMs);
  return [toDate(rise), toDate(set)];
}
let lightCal = { bright: null, dark: null };
try { const v = JSON.parse(localStorage.getItem("arrowLightCal") || "{}"); if (v && typeof v === "object") lightCal = { bright: Number.isFinite(v.bright) ? v.bright : null, dark: Number.isFinite(v.dark) ? v.dark : null }; } catch (e) {}
try { const v = localStorage.getItem("arrowAutoFlash"); if (v !== null) $("autoFlash").checked = v === "1"; } catch (e) {}
$("autoFlash").addEventListener("change", e => { lsSet("arrowAutoFlash", e.target.checked); if (!e.target.checked && flashAuto.on) { flashAuto.on = false; if (camOn) { camSend("flash", 0); flashSlider.value = 0; showFlash(0); } } });
function lightPct(mv) {
  const { bright, dark } = lightCal;
  if (bright !== null && dark !== null && Math.abs(bright - dark) > 80) return Math.max(0, Math.min(100, (mv - dark) / (bright - dark) * 100));
  return Math.max(0, Math.min(100, 100 - mv / 3300 * 100));
}
function saveCal(which) {
  const mv = Number(telem?.light?.mv);
  if (!telem?.light?.present || !Number.isFinite(mv)) { toast("No light reading yet: is the LDR wired to G39?"); return; }
  lightCal[which] = Math.round(mv); try { localStorage.setItem("arrowLightCal", JSON.stringify(lightCal)); } catch (e) {}
  toast(`${which === "bright" ? "Bright" : "Dark"} level saved: ${Math.round(mv)} mV`); renderLight(telem.light);
}
$("calBright").addEventListener("click", () => saveCal("bright"));
$("calDark").addEventListener("click", () => saveCal("dark"));
$("calReset").addEventListener("click", () => { lightCal = { bright: null, dark: null }; try { localStorage.removeItem("arrowLightCal"); } catch (e) {} toast("Light calibration cleared"); });
const flashAuto = { on: false, want: false, since: 0 };
const hhmm = d => d.toTimeString().slice(0, 5);
function renderLight(li) {
  const el = $("tLight");
  if (!li || !li.present) headAuto.on = false;
  if (!li) { tile("tLight", "missing", "—", telem ? "no recent report" : "waiting for the rover", 0); showHead(); return; }
  if (!li.present) { showHead(); tile("tLight", "missing", "not wired", "connect the LDR: VCC → 3V3, GND → GND, AO → G39 (VN)", 0); return; }
  const mv = Number(li.mv), pct = Math.round(lightPct(mv));
  const g = telem?.gps, pos = g?.fix ? { lat: Number(g.lat), lon: Number(g.lon) } : homePt || { lat: 12.97, lon: 77.59 };
  const nowD = new Date(), [rise, set] = sunTimes(nowD, pos.lat, pos.lon);
  const night = nowD < new Date(rise - 20 * 60e3) || nowD > new Date(+set + 20 * 60e3);
  const level = pct >= 55 ? "Bright" : pct >= 25 ? "Dim" : "Dark";
  const cal = lightCal.bright !== null && lightCal.dark !== null;
  tile("tLight", level === "Dark" ? "warn" : level === "Bright" ? "ok" : "", `${level} · ${pct}%`,
       `${Math.round(mv)} mV · ${night ? `night (sunrise ${hhmm(rise)})` : `day (sunset ${hhmm(set)})`}${cal ? "" : " · not calibrated"}${flashAuto.on ? " · FLASH ON" : ""}`, pct);
  $("lightCalNote").textContent = cal ? `Calibrated: bright ${lightCal.bright} mV, dark ${lightCal.dark} mV. Auto flash: on below ${night ? 50 : 25}% (${night ? "night" : "day"}).`
    : "Calibrate once: point the sensor at normal light → BRIGHT, cover it with your hand → DARK.";
  { const hOnBelow = night ? 50 : 25, hOffAbove = hOnBelow + 12;
    const hw = headAuto.on ? pct < hOffAbove : pct < hOnBelow;
    if (hw !== headAuto.want) { headAuto.want = hw; headAuto.since = now(); }
    if (hw !== headAuto.on && now() - headAuto.since >= 3000) {
      headAuto.on = hw; if (headMode === "auto") { queueWrite(true); logEvent(hw ? "Auto headlights ON (dark)" : "Auto headlights OFF (enough light)", "info"); }
    }
    showHead(); }
  if (!$("autoFlash").checked || !camOn || !camGotFrame) { if (!camOn) flashAuto.on = false; return; }
  const onBelow = night ? 50 : 25, offAbove = onBelow + 12;
  const want = flashAuto.on ? pct < offAbove : pct < onBelow;
  if (want !== flashAuto.want) { flashAuto.want = want; flashAuto.since = now(); }
  if (want !== flashAuto.on && now() - flashAuto.since >= 3000) {
    flashAuto.on = want;
    const lvl = want ? (night ? 45 : 30) : 0;
    camSend("flash", lvl); flashSlider.value = lvl; showFlash(lvl);
    logEvent(want ? `Auto flash ON (${level.toLowerCase()}, ${night ? "night" : "day"})` : "Auto flash OFF (enough light)", "info");
  }
}

function geoM(a, b) { const k = 111320, dy = (b.lat - a.lat) * 110540, dx = (b.lon - a.lon) * k * Math.cos(a.lat * Math.PI / 180); return Math.hypot(dx, dy); }
function bearingDeg(a, b) { const dy = (b.lat - a.lat) * 110540, dx = (b.lon - a.lon) * 111320 * Math.cos(a.lat * Math.PI / 180); return (Math.atan2(dx, dy) * 180 / Math.PI + 360) % 360; }
const compass = d => ["N", "NE", "E", "SE", "S", "SW", "W", "NW"][Math.round(d / 45) % 8];
function roverHeading() {
  const p = telem?.gps;
  if (p && Number(p.speedKmh) > 1.5 && Number.isFinite(Number(p.courseDeg))) return Number(p.courseDeg);
  for (let i = trail.length - 2; i >= 0; i--) if (geoM(trail[i], trail[trail.length - 1]) >= 3) return bearingDeg(trail[i], trail[trail.length - 1]);
  return null;
}
let trailSaveAt = 0;
function saveTrail() { if (now() - trailSaveAt < 5000) return; trailSaveAt = now(); try { localStorage.setItem("arrowTrail", JSON.stringify(trail.slice(-1500))); } catch (e) {} }
try { const t = JSON.parse(localStorage.getItem("arrowTrail") || "[]"); if (Array.isArray(t)) for (const q of t) if (Number.isFinite(q?.lat) && Number.isFinite(q?.lon)) trail.push({ lat: q.lat, lon: q.lon }); } catch (e) {}
const MAP = { ok: typeof window.L !== "undefined", m: null, follow: true, style: "sat", tiles: null, rover: null, acc: null, home: null, line: null, route: null, people: null, last: null };
try { const v = localStorage.getItem("arrowMapStyle"); if (v === "street" || v === "sat") MAP.style = v; } catch (e) {}
if (!MAP.ok) { $("trailMap").hidden = false; $("liveMap").hidden = true; $("mapWait").hidden = true; }
function mapTiles() {
  if (!MAP.m) return;
  if (MAP.tiles) MAP.m.removeLayer(MAP.tiles);
  MAP.tiles = MAP.style === "sat"
    ? L.tileLayer("https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}", { maxZoom: 21, maxNativeZoom: 19, attribution: "Imagery © Esri" })
    : L.tileLayer("https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png", { maxZoom: 21, maxNativeZoom: 19, attribution: "© OpenStreetMap" });
  MAP.tiles.addTo(MAP.m);
  $("mapSat").classList.toggle("active", MAP.style === "sat"); $("mapStreet").classList.toggle("active", MAP.style === "street");
}
function mapEnsure(lat, lon) {
  if (!MAP.ok || MAP.m) return !!MAP.m;
  if (!Number.isFinite(lat) || !Number.isFinite(lon)) return false;
  MAP.m = L.map("liveMap", { zoomControl: true, attributionControl: true }).setView([lat, lon], 19);
  mapTiles();
  MAP.line = L.polyline([], { color: "#3ee6ff", weight: 3, opacity: .9 }).addTo(MAP.m);
  MAP.route = L.layerGroup().addTo(MAP.m); MAP.people = L.layerGroup().addTo(MAP.m);
  MAP.m.on("dragstart", () => setFollow(false));
  $("mapWait").hidden = true;
  setTimeout(() => MAP.m.invalidateSize(), 50);
  mapHome(); mapPeople(); mapRoute();
  return true;
}
function setFollow(on) { MAP.follow = on; $("mapFollow").classList.toggle("on", on); $("mapFollow").setAttribute("aria-pressed", String(on)); if (on && MAP.last && MAP.m) MAP.m.panTo(MAP.last); }
function pin(cls, text) { return L.divIcon({ className: "", html: `<div class="mk-pin ${cls}">${String(text).replace(/[^A-Za-z0-9]/g, "").slice(0, 4)}</div>`, iconSize: [26, 26], iconAnchor: [13, 13] }); }
function mapRover(lat, lon, accM, heading) {
  if (!mapEnsure(lat, lon)) return;
  const ll = [lat, lon]; MAP.last = ll;
  if (!MAP.rover) {
    MAP.rover = L.marker(ll, { icon: L.divIcon({ className: "mk-rover", html: '<svg viewBox="0 0 34 34"><path d="M17 3 28 29 17 23 6 29Z" fill="#3cf29b" stroke="#04070c" stroke-width="2" stroke-linejoin="round"/></svg>', iconSize: [34, 34], iconAnchor: [17, 17] }), zIndexOffset: 1000, title: "Rover" }).addTo(MAP.m);
    MAP.acc = L.circle(ll, { radius: accM, color: "#3cf29b", weight: 1, fillOpacity: .08 }).addTo(MAP.m);
  }
  MAP.rover.setLatLng(ll); MAP.acc.setLatLng(ll).setRadius(accM);
  const svg = MAP.rover.getElement()?.querySelector("svg");
  if (svg) { svg.style.transform = `rotate(${heading ?? 0}deg)`; svg.style.opacity = heading === null ? ".75" : "1"; }
  MAP.line.setLatLngs(trail.map(q => [q.lat, q.lon]));
  if (MAP.follow) MAP.m.panTo(ll, { animate: true });
}
function mapHome() {
  if (!MAP.ok || !homePt) return;
  if (!MAP.m && !mapEnsure(homePt.lat, homePt.lon)) return;
  if (!MAP.home) MAP.home = L.marker([homePt.lat, homePt.lon], { icon: pin("mk-home", "H"), title: "Home", zIndexOffset: 500 }).addTo(MAP.m).bindTooltip("HOME");
  MAP.home.setLatLng([homePt.lat, homePt.lon]);
}
function mapPeople() {
  if (!MAP.m) return;
  MAP.people.clearLayers();
  for (const r of peopleRows) {
    const lat = Number(r.lat), lon = Number(r.lon);
    if (!r.fix || !Number.isFinite(lat) || !Number.isFinite(lon)) continue;
    const box = document.createElement("div");
    if (r.thumb) { const im = document.createElement("img"); im.src = r.thumb; im.alt = "person"; box.append(im); }
    const t = document.createElement("div"); t.textContent = `${r.person ? `P${r.person}` : "Person"} · ${String(r.time || "").replace("T", " ")}`;
    const c = document.createElement("div"); c.textContent = `${Math.round((Number(r.confidence) || 0) * 100)}% · ${lat.toFixed(6)}, ${lon.toFixed(6)}`;
    box.append(t, c);
    L.marker([lat, lon], { icon: pin("mk-person", r.person ? `P${r.person}` : "P"), title: "Person found" }).bindPopup(box).addTo(MAP.people);
  }
}
function mapRoute() {
  if (!MAP.m || !homePt) return;
  MAP.route.clearLayers();
  const m = planMsg; if (!m || m.demo) return;
  const cell = Number(m.cell) || 3, kx = 111320 * Math.cos(homePt.lat * Math.PI / 180);
  const at = (x, y) => [homePt.lat + y * cell / 110540, homePt.lon + x * cell / kx];
  if (typeof m.g === "string") for (let j = 0; j < m.h; j++) for (let i = 0; i < m.w; i++) if (m.g[j * m.w + i] === "2") {
    const x = m.x0 + i, y = m.y0 + j;
    L.rectangle([at(x - .5, y - .5), at(x + .5, y + .5)], { color: "#ff4d5e", weight: 1, fillOpacity: .35 }).bindTooltip("blocked (sonar)").addTo(MAP.route);
  }
  if (Array.isArray(m.path) && m.path.length >= 4) {
    const pts = []; for (let i = 0; i + 1 < m.path.length; i += 2) pts.push(at(m.path[i], m.path[i + 1]));
    L.polyline(pts, { color: "#9d8cff", weight: 3, dashArray: "6 6" }).bindTooltip(`${m.algo} route home · ${m.len ?? "?"} m`).addTo(MAP.route);
  }
}
$("mapFollow").addEventListener("click", () => setFollow(!MAP.follow));
$("mapHomeBtn").addEventListener("click", () => { if (!MAP.m || !homePt) { toast("Home isn't set yet"); return; } setFollow(false); MAP.m.setView([homePt.lat, homePt.lon], Math.max(MAP.m.getZoom(), 18)); });
$("mapFit").addEventListener("click", () => {
  if (!MAP.m) return;
  const pts = trail.map(q => [q.lat, q.lon]); if (homePt) pts.push([homePt.lat, homePt.lon]); if (MAP.last) pts.push(MAP.last);
  for (const r of peopleRows) if (r.fix && Number.isFinite(Number(r.lat))) pts.push([Number(r.lat), Number(r.lon)]);
  if (pts.length) { setFollow(false); MAP.m.fitBounds(L.latLngBounds(pts).pad(.2), { maxZoom: 19 }); }
});
$("mapSat").addEventListener("click", () => { MAP.style = "sat"; try { localStorage.setItem("arrowMapStyle", "sat"); } catch (e) {} mapTiles(); });
$("mapStreet").addEventListener("click", () => { MAP.style = "street"; try { localStorage.setItem("arrowMapStyle", "street"); } catch (e) {} mapTiles(); });
$("mapClear").addEventListener("click", () => { trail.length = 0; try { localStorage.removeItem("arrowTrail"); } catch (e) {} if (MAP.line) MAP.line.setLatLngs([]); toast("Trail cleared"); });
window.addEventListener("resize", () => MAP.m && MAP.m.invalidateSize());

function drawTrail() {
  if (MAP.ok) return;
  const cv = $("trailMap"); const [c, w, h] = fitCanvas(cv); c.clearRect(0, 0, w, h);
  const pts = trail.slice(); if (homePt) pts.push(homePt);
  c.strokeStyle = "rgba(61,219,217,.06)"; for (let gx = 0; gx < w; gx += 24) { c.beginPath(); c.moveTo(gx, 0); c.lineTo(gx, h); c.stroke(); } for (let gy = 0; gy < h; gy += 24) { c.beginPath(); c.moveTo(0, gy); c.lineTo(w, gy); c.stroke(); }
  c.fillStyle = CSS("--faint"); c.font = "10px JetBrains Mono, monospace"; c.textAlign = "center";
  if (!pts.length) { c.fillText("GPS TRAIL · waiting for a fix", w / 2, h / 2); return; }
  const lat0 = pts[0].lat, k = 111320, kx = k * Math.cos(lat0 * Math.PI / 180);
  const xy = p => [(p.lon - pts[0].lon) * kx, (p.lat - lat0) * k];
  let minX = 0, maxX = 0, minY = 0, maxY = 0; for (const p of pts) { const [a, b] = xy(p); minX = Math.min(minX, a); maxX = Math.max(maxX, a); minY = Math.min(minY, b); maxY = Math.max(maxY, b); }
  const span = Math.max(10, maxX - minX, maxY - minY), sc = Math.min(w, h) * .8 / span, ox = w / 2 - (minX + maxX) / 2 * sc, oy = h / 2 + (minY + maxY) / 2 * sc;
  const P = p => { const [a, b] = xy(p); return [ox + a * sc, oy - b * sc]; };
  if (trail.length > 1) { c.beginPath(); trail.forEach((p, i) => { const [a, b] = P(p); i ? c.lineTo(a, b) : c.moveTo(a, b); }); c.strokeStyle = "#3ddbd9"; c.lineWidth = 1.5; c.stroke(); }
  if (homePt) { const [a, b] = P(homePt); c.fillStyle = "#9b87f5"; c.beginPath(); c.arc(a, b, 5, 0, 7); c.fill(); c.fillText("HOME", a, b - 8); }
  if (trail.length) { const [a, b] = P(trail[trail.length - 1]); c.fillStyle = "#34d399"; c.shadowColor = "#34d399"; c.shadowBlur = 10; c.beginPath(); c.arc(a, b, 4, 0, 7); c.fill(); c.shadowBlur = 0; }
  const bar = Math.pow(10, Math.floor(Math.log10(span / 3))); c.strokeStyle = CSS("--dim"); c.beginPath(); c.moveTo(10, h - 10); c.lineTo(10 + bar * sc, h - 10); c.stroke();
  c.textAlign = "left"; c.fillStyle = CSS("--dim"); c.fillText(`${bar} m`, 12, h - 14);
}

function renderLink() {
  const open = wsOpen();
  const target = wsTarget();
  if (standby) chip("chipLink", "", "STANDBY"); else
  chip("chipLink", open ? "ok" : link.ws ? "warn" : target ? "bad" : "", open ? `${link.rttLast !== null ? Math.round(link.rttLast) + " ms" : "UP"}` : link.ws ? "CONNECTING" : target ? "DOWN" : "NO IP");
  $("linkMode").textContent = open ? (cloud.ready ? "DIRECT + CLOUD" : "DIRECT · NO INTERNET") : (cloud.ready ? "CLOUD ONLY" : "NO LINK");
  $("linkMode").className = `tag ${open ? "live" : "warn"}`;
  const recent = link.rtt.slice(-20); const avg = recent.length ? recent.reduce((a, b) => a + b, 0) / recent.length : null;
  $("rttValue").textContent = avg !== null && open ? `${Math.round(avg)} ms` : link.fbLatency !== null ? `${link.fbLatency} ms` : "—";
  $("rttNote").textContent = open ? `direct · last ${Math.round(link.rttLast ?? 0)} ms` : "cloud write (no direct link)";
  $("latencyValue").textContent = $("rttValue").textContent;
  const total = link.acked + link.lost;
  $("ackValue").textContent = total ? `${(link.acked / total * 100).toFixed(link.lost ? 2 : 0)}%` : "—";
  $("ackNote").textContent = `${link.acked} of ${total} acked · seq ${link.ackSeq}`;
  $("lossValue").textContent = String(link.lost); $("lossValue").className = link.lost ? "warn" : "ok";
  $("lossNote").textContent = link.pending.size ? `${link.pending.size} in flight` : "no ack in 2 s";
  $("rateValue").textContent = String(link.sentTimes.filter(t => now() - t <= 1000).length);
  $("hudLink").textContent = open ? `DIRECT ${Math.round(link.rttLast ?? 0)} ms` : cloud.ready ? "CLOUD LINK" : "NO LINK";
  const hint = $("inputHint");
  if (!open && target && !link.ws) hint.textContent = `Direct link down (${target}) — ${cloud.ready ? "using the cloud link" : "reconnecting (no internet, so no cloud backup)"}.`;
  else if (open && hint.textContent.startsWith("Direct link down")) hint.textContent = source === "PHONE" ? "Drag the joystick. Release to stop. Keys also work." : "Hold W A S D or the arrow keys. Release to stop.";
}
setInterval(renderLink, 250);
function tick() {
  const d = new Date(); $("clock").textContent = d.toTimeString().slice(0, 8);
  const t = Math.floor((Date.now() - PAGE_T0) / 1000); $("missionTime").textContent = `T+${String(Math.floor(t / 60)).padStart(2, "0")}:${String(t % 60).padStart(2, "0")}`;
  const pads = navigator.getGamepads ? [...navigator.getGamepads()].filter(Boolean) : [];
  $("chipPad").hidden = !pads.length;
  chip("chipPad", pads.length ? "ok" : "", pads.length ? (padActive ? "DRIVING" : "READY") : "—");
}
setInterval(tick, 1000); tick();

function startDriveTest(seconds = 10, spd = 50) {
  if (testDrive) return Promise.resolve(null);
  if (emergency) { toast("Clear the E-STOP first (press MANUAL)"); return Promise.resolve(null); }
  mode = "MANUAL"; keys.clear(); x = y = 0; padActive = false; resetStick(); updateKeyVisuals(); updateModeButtons();
  const st = roverStatus || {};
  testDrive = { t0: now(), until: now() + seconds * 1000, seconds, speed: spd, samples: [], sent0: link.sent, acked0: link.acked, lost0: link.lost,
                holds0: Number(st.rx?.holds) || 0, rttMax: 0, wsOpen: wsOpen() };
  $("driveTestBtn").classList.add("running"); $("driveTestBtn").textContent = "STOP TEST";
  logEvent(`Drive test started: forward ${spd}% for ${seconds} s`, "info");
  queueWrite(true);
  return new Promise(res => { testDrive.resolve = res; });
}
function finishDriveTest(why = "done") {
  const T = testDrive; if (!T) return;
  testDrive = null; queueWrite(true);
  $("driveTestBtn").classList.remove("running"); $("driveTestBtn").textContent = "RUN DRIVE TEST";
  const run = T.samples.filter(s => s.t - T.t0 > 700);
  const driving = run.filter(s => s.armed && !s.estop && !s.hold && (s.dl !== 0 || s.dr !== 0)).length;
  const pct = run.length ? Math.round(driving / run.length * 100) : 0;
  const holds = (T.samples.length ? T.samples[T.samples.length - 1].holds : T.holds0) - T.holds0;
  const disarmed = run.some(s => !s.armed);
  const sent = link.sent - T.sent0, acked = link.acked - T.acked0, lost = link.lost - T.lost0;
  const maxDuty = Math.max(0, ...run.map(s => Math.max(Math.abs(s.dl), Math.abs(s.dr))));
  const pass = why === "done" && pct >= 95 && holds === 0 && !disarmed && lost === 0;
  const result = { pass, why, seconds: T.seconds, speed: T.speed, drivingPct: pct, statusSamples: run.length, holds, disarmed, sent, acked, lost, maxDuty,
                   link: T.wsOpen ? (cloud.ready ? "direct + cloud" : "direct only") : "cloud only", rttMax: Math.round(T.rttMax) };
  const box = $("driveTestResult"); box.hidden = false; box.className = `test-result ${pass ? "pass" : "fail"}`;
  box.innerHTML = "";
  const h = document.createElement("b"); h.textContent = pass ? "PASS · drove continuously" : `CHECK · ${why === "done" ? "drive was interrupted" : why}`;
  const p = document.createElement("span");
  p.textContent = `${T.seconds} s at ${T.speed}% · driving ${pct}% of the time · pauses ${holds} · ${disarmed ? "DISARMED during test · " : ""}` +
                  `commands ${acked}/${sent} acked, ${lost} lost · max duty ${maxDuty}% · ${result.link}`;
  box.append(h, p);
  logEvent(`Drive test ${pass ? "PASSED" : "needs a look"}: driving ${pct}% · pauses ${holds} · lost ${lost}`, pass ? "ok" : "warn");
  if (T.resolve) T.resolve(result);
}
function driveTestTick() {
  if (!testDrive) return;
  if (link.rttLast) testDrive.rttMax = Math.max(testDrive.rttMax, link.rttLast);
  const left = Math.max(0, Math.ceil((testDrive.until - now()) / 1000));
  $("driveTestBtn").textContent = `STOP TEST · ${left} s`;
  if (now() >= testDrive.until) finishDriveTest("done");
}
if (!tickWorker) setInterval(driveTestTick, 100);
{ const btn = $("driveTestBtn"), conf = $("driveTestConfirm");
  btn.addEventListener("click", () => { if (testDrive) { finishDriveTest("stopped by you"); return; } conf.hidden = !conf.hidden; });
  $("driveTestGo").addEventListener("click", () => { conf.hidden = true; startDriveTest(Number($("driveTestSecs").value) || 10, Number(speed.value)); });
  $("driveTestCancel").addEventListener("click", () => { conf.hidden = true; }); }

window.__arrowTest = {
  SESSION_ID, link, telemetry: () => telem, status: () => roverStatus,
  rawSet: obj => fbSet("rover/command", obj), cloud: () => ({ ready: cloud.ready, tries: cloud.tries, lastErr: cloud.lastErr }),
  freeze: on => { frozen = !!on; clearTimeout(sendTimer); sendTimer = null; },
  nextSeq: () => ++seq,
  driveTest: (seconds = 10, spd = 50) => startDriveTest(seconds, spd),
  stopDriveTest: () => finishDriveTest("stopped"),
  camera: () => ({ camOn, camGotFrame, host: camHost(), info: camInfo, fresh: camFresh() }),
  ai: () => ({ aiInfo, fresh: aiFresh(), view: $("camView").value })
};
$("sessionText").textContent = SESSION_ID;
$("speedValue").textContent = `${speed.value}%`;
logEvent(`Dashboard v17.0 started · session ${SESSION_ID}`, "info");
setSource("PHONE");
loadCloud();
