import csv
import datetime as dt
import io
import json
import mimetypes
import os
import re
import subprocess
import sys
import threading
import time
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, unquote, quote, parse_qs
from xml.sax.saxutils import escape

HERE = os.path.dirname(os.path.abspath(__file__))
DASH_DIR = os.path.join(HERE, "web")
DET_DIR = os.path.join(HERE, "detections")
AI_SCRIPT = os.path.join(HERE, "arrow_person_detect.py")
# Dashboard server port (open http://localhost:8100)
PORT = 8100
AI_PORT = 8101
KEEPALIVE_S = 45
# Firebase URL: env var ARROW_FIREBASE_URL, else web/firebase-config.js
def _firebase_url():
    url = os.environ.get("ARROW_FIREBASE_URL", "")
    if not url:
        try:
            with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "web", "firebase-config.js"), encoding="utf-8") as f:
                m = re.search(r'databaseURL\s*:\s*"([^"]+)"', f.read())
                url = m.group(1) if m else ""
        except OSError:
            pass
    return url.rstrip("/") or "http://127.0.0.1:9"


FIREBASE = _firebase_url()
VERSION = "server-v2.1"
MODEL_CANDIDATES = [os.path.join(os.path.dirname(os.path.abspath(__file__)), "yolov8s.pt")]

if sys.stdout is None or sys.stderr is None:
    _log = open(os.path.join(HERE, "arrow_server.log"), "a", buffering=1, encoding="utf-8")
    sys.stdout = sys.stderr = _log


def log(msg):
    print(f"{dt.datetime.now():%H:%M:%S} {msg}", flush=True)


# Starts and stops the person-detection process
class AiManager:
    def __init__(self):
        self.lock = threading.Lock()
        self.proc = None
        self.started_at = 0.0
        self.keepalive_at = 0.0
        self.last_error = ""
        self.restarts = []
        self.wanted = False
        self.cam_ip = ""
        threading.Thread(target=self._watchdog, daemon=True).start()

    def _python(self):
        exe = sys.executable or "python"
        return exe

    def start(self, cam=None):
        with self.lock:
            self.keepalive_at = time.time()
            self.wanted = True
            if cam:
                self.cam_ip = cam
            if self.proc and self.proc.poll() is None:
                return "running"
            log_path = os.path.join(HERE, "ai.log")
            out = open(log_path, "w", encoding="utf-8")
            flags = 0x08000000 if os.name == "nt" else 0
            env = dict(os.environ, PYTHONUNBUFFERED="1", PYTHONIOENCODING="utf-8")
            cmd = [self._python(), "-u", AI_SCRIPT, "--port", str(AI_PORT), "--out", "detections",
                   "--gps-url", f"http://127.0.0.1:{PORT}/api/gps"]
            model = next((m for m in MODEL_CANDIDATES if os.path.isfile(m)), None)
            if model:
                cmd += ["--model", model]
            if self.cam_ip:
                cmd += ["--cam", self.cam_ip]
            self.proc = subprocess.Popen(cmd, cwd=HERE, stdout=out, stderr=subprocess.STDOUT, creationflags=flags, env=env)
            self.started_at = time.time()
            self.last_error = ""
            log(f"AI started (pid {self.proc.pid})")
            return "starting"

    def stop(self, why="stop requested"):
        with self.lock:
            self.wanted = False
            p, self.proc = self.proc, None
        if p and p.poll() is None:
            p.terminate()
            try:
                p.wait(5)
            except subprocess.TimeoutExpired:
                p.kill()
            log(f"AI stopped ({why})")
            try:
                import requests
                requests.put(f"{FIREBASE}/rover/ai.json?print=silent",
                             json={"online": False, "count": 0, "ids": [], "updatedAt": int(time.time() * 1000)}, timeout=2)
            except Exception:
                pass

    def keepalive(self, cam=None):
        return self.start(cam)

    def tail(self, n=12):
        try:
            with open(os.path.join(HERE, "ai.log"), encoding="utf-8", errors="replace") as f:
                return f.readlines()[-n:]
        except OSError:
            return []

    def ai_status(self):
        try:
            import urllib.request
            with urllib.request.urlopen(f"http://127.0.0.1:{AI_PORT}/status", timeout=0.6) as r:
                return json.loads(r.read().decode())
        except Exception:
            return None

    def status(self):
        running = bool(self.proc and self.proc.poll() is None)
        st = self.ai_status() if running else None
        return {"running": running, "ready": bool(st and st.get("online")), "wanted": self.wanted,
                "startedAt": int(self.started_at * 1000) if running else None,
                "idleStopInS": max(0, round(KEEPALIVE_S - (time.time() - self.keepalive_at))) if running else None,
                "error": self.last_error, "summary": st, "log": [l.rstrip() for l in self.tail(8)]}

    def _watchdog(self):
        while True:
            time.sleep(2)
            p = self.proc
            if p is None:
                continue
            if p.poll() is None:
                if time.time() - self.keepalive_at > KEEPALIVE_S:
                    self.stop("nobody watching — camera can rest")
                continue
            code = p.returncode
            lines = self.tail(6)
            self.last_error = (lines[-1].strip() if lines else f"exit code {code}")[:300]
            log(f"AI exited (code {code}): {self.last_error}")
            with self.lock:
                self.proc = None
            now = time.time()
            self.restarts = [t for t in self.restarts if now - t < 120] + [now]
            if self.wanted and time.time() - self.keepalive_at < KEEPALIVE_S and len(self.restarts) <= 3:
                time.sleep(4)
                log("restarting AI")
                self.start()


AI = AiManager()


GPS = {"gps": None, "at": 0.0}
CAM_FIND = {"ip": "", "at": 0.0, "busy": False}


def _is_arrow_cam(ip, timeout=0.5):
    import urllib.request
    try:
        with urllib.request.urlopen(f"http://{ip}/status", timeout=timeout) as r:
            return b"arrow-cam" in r.read(4096)
    except Exception:
        return False


def _local_ipv4s():
    import socket
    ips = set()
    try:
        for ip in socket.gethostbyname_ex(socket.gethostname())[2]:
            ips.add(ip)
    except OSError:
        pass
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("10.255.255.255", 1))
        ips.add(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    return [ip for ip in ips if not ip.startswith(("127.", "169.254.", "0."))]


ROVER_FIND = {"ip": "", "at": 0.0, "busy": False}


def _is_arrow_rover(ip, timeout=0.5):
    import urllib.request
    try:
        with urllib.request.urlopen(f"http://{ip}:81/", timeout=timeout) as r:
            return b'"arrow":"rover"' in r.read(512)
    except Exception:
        return False


# Find the rover on the LAN (Firebase status first, then scan)
def find_rover():
    if ROVER_FIND["ip"] and time.time() - ROVER_FIND["at"] < 20:
        return ROVER_FIND["ip"]
    if ROVER_FIND["busy"]:
        return ROVER_FIND["ip"]
    ROVER_FIND["busy"] = True
    try:
        import socket
        from concurrent.futures import ThreadPoolExecutor
        if ROVER_FIND["ip"] and _is_arrow_rover(ROVER_FIND["ip"], 0.8):
            ROVER_FIND["at"] = time.time(); return ROVER_FIND["ip"]
        try:
            ip = socket.gethostbyname("arrow-rover.local")
            if _is_arrow_rover(ip, 0.8):
                ROVER_FIND.update(ip=ip, at=time.time()); return ip
        except OSError:
            pass
        hosts = []
        for mine in _local_ipv4s():
            net = mine.rsplit(".", 1)[0]
            hosts += [f"{net}.{i}" for i in range(1, 255) if f"{net}.{i}" != mine]
        if hosts:
            with ThreadPoolExecutor(max_workers=64) as ex:
                for ip, ok in zip(hosts, ex.map(lambda h: _is_arrow_rover(h, 0.4), hosts)):
                    if ok:
                        ROVER_FIND.update(ip=ip, at=time.time())
                        log(f"rover found on the Wi-Fi at {ip}")
                        return ip
        return ""
    finally:
        ROVER_FIND["busy"] = False


# Find the ESP32-CAM on the LAN
def find_camera():
    if CAM_FIND["ip"] and time.time() - CAM_FIND["at"] < 30 and _is_arrow_cam(CAM_FIND["ip"], 0.8):
        return CAM_FIND["ip"]
    if CAM_FIND["busy"]:
        return CAM_FIND["ip"]
    CAM_FIND["busy"] = True
    try:
        import socket
        from concurrent.futures import ThreadPoolExecutor
        for cand in [AI.cam_ip, CAM_FIND["ip"]]:
            if cand and _is_arrow_cam(cand, 0.8):
                CAM_FIND.update(ip=cand, at=time.time()); return cand
        try:
            ip = socket.gethostbyname("arrow-cam.local")
            if _is_arrow_cam(ip, 0.8):
                CAM_FIND.update(ip=ip, at=time.time()); return ip
        except OSError:
            pass
        hosts = []
        for mine in _local_ipv4s():
            net = mine.rsplit(".", 1)[0]
            hosts += [f"{net}.{i}" for i in range(1, 255) if f"{net}.{i}" != mine]
        if hosts:
            with ThreadPoolExecutor(max_workers=64) as ex:
                for ip, ok in zip(hosts, ex.map(lambda h: _is_arrow_cam(h, 0.4), hosts)):
                    if ok:
                        CAM_FIND.update(ip=ip, at=time.time())
                        log(f"camera found on the Wi-Fi at {ip}")
                        return ip
        return ""
    finally:
        CAM_FIND["busy"] = False


def _csv_rows():
    out = []
    for name in ("sightings.csv", "people_found.csv"):
        path = os.path.join(DET_DIR, name)
        if not os.path.exists(path):
            continue
        try:
            with open(path, newline="", encoding="utf-8", errors="replace") as f:
                for r in csv.DictReader(f):
                    if r.get("person"):
                        out.append(r)
        except OSError:
            pass
    seen, uniq = set(), []
    for r in sorted(out, key=lambda r: r.get("time", "")):
        k = (r.get("time"), r.get("person"))
        if k not in seen:
            seen.add(k); uniq.append(r)
    return uniq


def read_sightings():
    rows = []
    if True:
        for r in _csv_rows():
            def num(k):
                try:
                    return float(r.get(k) or "")
                except ValueError:
                    return None
            fix = str(r.get("gps_fix", "")).lower() == "true"
            lat, lon = num("lat"), num("lon")
            photo, crop = r.get("photo", ""), r.get("crop", "")
            rows.append({
                "time": r.get("time", ""), "person": r.get("person", ""), "trackId": r.get("track_id", ""),
                "confidence": num("confidence"), "fix": fix and lat is not None and lon is not None,
                "lat": lat, "lon": lon, "sats": r.get("satellites", ""),
                "photo": photo, "crop": crop,
                "photoUrl": "/photos/" + quote(photo) if photo else "", "cropUrl": "/photos/" + quote(crop) if crop else "",
            })
    rows.reverse()
    for i, r in enumerate(rows):
        r["n"] = len(rows) - i
    return rows


def maps_url(lat, lon):
    return f"https://www.google.com/maps?q={lat:.6f},{lon:.6f}"


def col(n):
    s = ""
    n += 1
    while n:
        n, r = divmod(n - 1, 26)
        s = chr(65 + r) + s
    return s


def build_xlsx(rows):
    head = ["#", "Person", "Date", "Time", "Latitude", "Longitude", "GPS", "Satellites", "Confidence %", "Map", "Photo"]
    widths = [6, 9, 12, 10, 13, 13, 9, 11, 13, 14, 16]
    xml_rows = []

    def cell(c, r, v, style=0):
        ref = f"{col(c)}{r}"
        s = f' s="{style}"' if style else ""
        if v is None or v == "":
            return f'<c r="{ref}"{s}/>'
        if isinstance(v, tuple):
            return f'<c r="{ref}" t="str"{s}><f>{escape(v[0])}</f><v>{escape(v[1])}</v></c>'
        if isinstance(v, (int, float)):
            return f'<c r="{ref}"{s}><v>{v}</v></c>'
        return f'<c r="{ref}" t="inlineStr"{s}><is><t>{escape(str(v))}</t></is></c>'

    xml_rows.append('<row r="1">' + "".join(cell(i, 1, h, 1) for i, h in enumerate(head)) + "</row>")
    for k, r in enumerate(reversed(rows), start=2):
        t = r["time"]
        date, clock = (t.split("T") + [""])[:2]
        link = ("HYPERLINK(\"%s\",\"Open map\")" % maps_url(r["lat"], r["lon"]), "Open map") if r["fix"] else "no fix"
        photo_abs = os.path.join(DET_DIR, r["photo"]).replace("\\", "/")
        photo = ("HYPERLINK(\"file:///%s\",\"Open photo\")" % photo_abs.lstrip("/"), "Open photo") if r["photo"] else ""
        vals = [k - 1, f"P{r['person']}" if r["person"] else "", date, clock,
                r["lat"] if r["fix"] else "", r["lon"] if r["fix"] else "", "fix" if r["fix"] else "no fix",
                int(r["sats"]) if str(r["sats"]).isdigit() else "", round((r["confidence"] or 0) * 100), link, photo]
        styles = [0, 0, 0, 0, 2, 2, 0, 0, 0, 3, 3]
        xml_rows.append(f'<row r="{k}">' + "".join(cell(i, k, v, styles[i]) for i, v in enumerate(vals)) + "</row>")
    last = f"{col(len(head) - 1)}{max(1, len(rows) + 1)}"
    sheet = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
             '<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">'
             '<sheetViews><sheetView workbookViewId="0"><pane ySplit="1" topLeftCell="A2" activePane="bottomLeft" state="frozen"/></sheetView></sheetViews>'
             '<cols>' + "".join(f'<col min="{i+1}" max="{i+1}" width="{w}" customWidth="1"/>' for i, w in enumerate(widths)) + '</cols>'
             '<sheetData>' + "".join(xml_rows) + '</sheetData>'
             f'<autoFilter ref="A1:{last}"/></worksheet>')
    styles = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
              '<styleSheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">'
              '<numFmts count="1"><numFmt numFmtId="164" formatCode="0.000000"/></numFmts>'
              '<fonts count="3"><font><sz val="11"/><name val="Calibri"/></font>'
              '<font><b/><sz val="11"/><color rgb="FFFFFFFF"/><name val="Calibri"/></font>'
              '<font><u/><sz val="11"/><color rgb="FF0563C1"/><name val="Calibri"/></font></fonts>'
              '<fills count="3"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill>'
              '<fill><patternFill patternType="solid"><fgColor rgb="FF0D1B2B"/><bgColor indexed="64"/></patternFill></fill></fills>'
              '<borders count="1"><border><left/><right/><top/><bottom/><diagonal/></border></borders>'
              '<cellStyleXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0"/></cellStyleXfs>'
              '<cellXfs count="4"><xf numFmtId="0" fontId="0" fillId="0" borderId="0" xfId="0"/>'
              '<xf numFmtId="0" fontId="1" fillId="2" borderId="0" xfId="0" applyFont="1" applyFill="1"/>'
              '<xf numFmtId="164" fontId="0" fillId="0" borderId="0" xfId="0" applyNumberFormat="1"/>'
              '<xf numFmtId="0" fontId="2" fillId="0" borderId="0" xfId="0" applyFont="1"/></cellXfs>'
              '<cellStyles count="1"><cellStyle name="Normal" xfId="0" builtinId="0"/></cellStyles></styleSheet>')
    workbook = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
                '<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" '
                'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">'
                '<sheets><sheet name="People found" sheetId="1" r:id="rId1"/></sheets>'
                '<definedNames><definedName name="_xlnm._FilterDatabase" localSheetId="0" hidden="1">'
                f"'People found'!$A$1:${col(len(head) - 1)}${max(1, len(rows) + 1)}</definedName></definedNames></workbook>")
    ctypes = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
              '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
              '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
              '<Default Extension="xml" ContentType="application/xml"/>'
              '<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>'
              '<Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>'
              '<Override PartName="/xl/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml"/></Types>')
    rels = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
            '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
            '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/></Relationships>')
    wb_rels = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
               '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
               '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet1.xml"/>'
               '<Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/></Relationships>')
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml", ctypes)
        z.writestr("_rels/.rels", rels)
        z.writestr("xl/workbook.xml", workbook)
        z.writestr("xl/_rels/workbook.xml.rels", wb_rels)
        z.writestr("xl/worksheets/sheet1.xml", sheet)
        z.writestr("xl/styles.xml", styles)
    return buf.getvalue()


def safe_join(root, rel):
    p = os.path.realpath(os.path.join(root, rel.lstrip("/\\")))
    return p if p == os.path.realpath(root) or p.startswith(os.path.realpath(root) + os.sep) else None


# HTTP routes: dashboard files, /app, /phone and /api/*
class Handler(BaseHTTPRequestHandler):
    server_version = "ARROW/2"

    def log_message(self, *a):
        pass

    def _send(self, code, body, ctype="application/json", extra=None):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        elif isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        try:
            self.wfile.write(body)
        except (ConnectionAbortedError, ConnectionResetError, BrokenPipeError):
            pass

    def _file(self, path):
        if not path or not os.path.isfile(path):
            return self._send(404, {"error": "not found"})
        ctype = mimetypes.guess_type(path)[0] or "application/octet-stream"
        if path.endswith(".js"):
            ctype = "text/javascript"
        with open(path, "rb") as f:
            self._send(200, f.read(), ctype)

    def _local(self):
        return self.client_address[0] in ("127.0.0.1", "::1")

    def do_POST(self):
        if urlparse(self.path).path == "/api/gps":
            try:
                n = min(int(self.headers.get("Content-Length") or 0), 4096)
                g = json.loads(self.rfile.read(n).decode() or "{}")
                if isinstance(g, dict):
                    GPS.update(gps=g, at=time.time())
                return self._send(200, {"ok": True})
            except (ValueError, OSError):
                return self._send(400, {"error": "bad gps json"})
        self.do_GET()

    def do_GET(self):
        u = urlparse(self.path)
        path = unquote(u.path)
        if path == "/api/status":
            return self._send(200, {"server": VERSION, "ai": AI.status(), "time": int(time.time() * 1000),
                                    "aiPort": AI_PORT, "cam": AI.cam_ip or CAM_FIND["ip"],
                                    "gpsAgeS": round(time.time() - GPS["at"], 1) if GPS["at"] else None})
        if path in ("/api/ai/start", "/api/ai/keepalive"):
            q = parse_qs(u.query)
            cam = (q.get("cam") or [""])[0].strip()
            cam = cam if cam and all(ch.isalnum() or ch in ".-" for ch in cam) and len(cam) < 64 else None
            return self._send(200, {"ai": AI.keepalive(cam)})
        if path == "/api/gps":
            return self._send(200, {"gps": GPS["gps"], "ageS": round(time.time() - GPS["at"], 1) if GPS["at"] else 999})
        if path == "/api/find-camera":
            return self._send(200, {"ip": find_camera()})
        if path == "/api/find-rover":
            return self._send(200, {"ip": find_rover()})
        if path == "/api/rover":
            q = parse_qs(u.query)
            ip = (q.get("ip") or [""])[0].strip()
            if ip and len(ip) < 64 and all(ch.isalnum() or ch in ".-" for ch in ip):
                ROVER_FIND.update(ip=ip, at=time.time())
            return self._send(200, {"ip": ROVER_FIND["ip"]})
        if path in ("/app", "/app/"):
            return self._file(safe_join(DASH_DIR, "/app.html"))
        if path in ("/phone", "/phone/"):
            ips = [ip for ip in _local_ipv4s() if not ip.startswith("127.")]
            links = "".join(f'<div class="l"><div class="q" data-u="http://{ip}:{PORT}/app"></div><a href="http://{ip}:{PORT}/app">http://{ip}:{PORT}/app</a></div>' for ip in ips) or "<p>No Wi-Fi address found — connect this laptop to Wi-Fi.</p>"
            html = ("<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'><title>ARROW phone link</title>"
                    "<style>body{margin:0;min-height:100vh;display:grid;place-items:center;background:#0b0f14;color:#e8eef5;font:600 18px system-ui,Arial}"
                    ".l{display:flex;flex-direction:column;align-items:center;gap:14px;margin:18px}a{color:#2ec4b6;font-size:28px}.q{background:#fff;padding:12px;border-radius:12px}"
                    "h1{font-size:22px;letter-spacing:.1em;text-align:center}p{color:#8b98a8;text-align:center}</style>"
                    "<div><h1>ARROW PILOT — OPEN ON YOUR PHONE</h1><p>Phone on the same Wi-Fi as this laptop. Scan the code or type the link.</p>" + links + "</div>"
                    "<script src='https://cdnjs.cloudflare.com/ajax/libs/qrcodejs/1.0.0/qrcode.min.js'></script>"
                    "<script>document.querySelectorAll('.q').forEach(e=>{try{new QRCode(e,{text:e.dataset.u,width:220,height:220})}catch(x){e.remove()}})</script>")
            return self._send(200, html.encode(), "text/html; charset=utf-8")
        if path == "/api/ai/stop":
            AI.stop("dashboard")
            return self._send(200, {"ai": "stopped"})
        if path == "/api/sightings":
            return self._send(200, {"rows": read_sightings()})
        if path == "/api/sightings.xlsx":
            data = build_xlsx(read_sightings())
            name = f"ARROW_people_found_{dt.datetime.now():%Y-%m-%d_%H%M}.xlsx"
            return self._send(200, data, "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
                              {"Content-Disposition": f'attachment; filename="{name}"'})
        if path == "/api/shutdown":
            if not self._local():
                return self._send(403, {"error": "only from this laptop"})
            self._send(200, {"bye": True})
            threading.Thread(target=shutdown, daemon=True).start()
            return
        if path.startswith("/photos/"):
            return self._file(safe_join(DET_DIR, path[len("/photos/"):]))
        if path in ("", "/"):
            path = "/index.html"
        return self._file(safe_join(DASH_DIR, path))


SERVER = None


def shutdown():
    time.sleep(0.3)
    AI.stop("server shutting down")
    if SERVER:
        SERVER.shutdown()


# Start the server (the browser is opened by ARROW.vbs or by you)
def main():
    global SERVER
    try:
        SERVER = ThreadingHTTPServer(("0.0.0.0", PORT), Handler)
    except OSError:
        log(f"port {PORT} is busy — ARROW server is probably already running (or close the old 'python -m http.server').")
        return
    SERVER.daemon_threads = True
    os.makedirs(DET_DIR, exist_ok=True)
    log(f"ARROW server running: http://localhost:{PORT}/  (dashboard: {DASH_DIR})")
    for _ip in _local_ipv4s():
        log(f"phone app (same Wi-Fi): http://{_ip}:{PORT}/app   (QR code: http://localhost:{PORT}/phone)")
    try:
        SERVER.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        AI.stop("server exit")
        log("server stopped")


if __name__ == "__main__":
    main()
