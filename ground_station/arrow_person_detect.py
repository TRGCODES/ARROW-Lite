import argparse
import base64
import csv
import datetime as dt
import html
import json
import os
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import requests

TRACKER_YAML = os.path.join(os.path.dirname(os.path.abspath(__file__)), "arrow_bytetrack.yaml")
with open(TRACKER_YAML, "w") as _f:
    _f.write("tracker_type: bytetrack\ntrack_high_thresh: 0.25\ntrack_low_thresh: 0.1\nnew_track_thresh: 0.3\n"
             "track_buffer: 120\nmatch_thresh: 0.85\nfuse_score: true\n")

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
PERSON_CLASS = 0


# Read the camera IP that the ESP32-CAM publishes to Firebase
def find_camera_ip(timeout=5):
    try:
        r = requests.get(f"{FIREBASE}/rover/camera.json", timeout=min(timeout, 3))
        r.raise_for_status()
        info = r.json() or {}
        if info.get("ip"):
            ip = info["ip"]
            try:
                requests.get(f"http://{ip}/status", timeout=2)
                return ip
            except Exception:
                print(f"[setup] camera not answering at {ip} (old address?) — trying arrow-cam.local")
    except Exception as e:
        print(f"[setup] Firebase not reachable ({e.__class__.__name__}) — trying arrow-cam.local")
    import socket
    try:
        return socket.gethostbyname("arrow-cam.local")
    except OSError:
        raise RuntimeError("Camera not found (Firebase or arrow-cam.local) — is the ESP32-CAM powered and on the same Wi-Fi?")


# Reads JPEG frames from the camera stream
class MjpegReader(threading.Thread):

    def __init__(self, url):
        super().__init__(daemon=True)
        self.url = url
        self.lock = threading.Lock()
        self.latest = None
        self.latest_id = 0
        self.connected = False
        self.frames_in = 0
        self.stop_flag = False
        self.fps = 0.0
        self._fps_t, self._fps_n = time.time(), 0

    def run(self):
        while not self.stop_flag:
            try:
                with requests.get(self.url, stream=True, timeout=(5, 10)) as r:
                    r.raise_for_status()
                    self.connected = True
                    print(f"[camera] connected to {self.url}")
                    buf = b""
                    for chunk in r.iter_content(chunk_size=16384):
                        if self.stop_flag:
                            return
                        buf += chunk
                        while True:
                            start = buf.find(b"\xff\xd8")
                            end = buf.find(b"\xff\xd9", start + 2) if start >= 0 else -1
                            if start < 0 or end < 0:
                                break
                            jpg = buf[start:end + 2]
                            buf = buf[end + 2:]
                            with self.lock:
                                self.latest = jpg
                                self.latest_id += 1
                            self.frames_in += 1
                            self._fps_n += 1
                            if time.time() - self._fps_t >= 2:
                                self.fps = self._fps_n / (time.time() - self._fps_t)
                                self._fps_t, self._fps_n = time.time(), 0
                        if len(buf) > 2_000_000:
                            buf = b""
            except Exception as e:
                if self.connected:
                    print(f"[camera] stream lost ({e.__class__.__name__}); retrying in 2 s")
                self.connected = False
                time.sleep(2)

    def get(self):
        with self.lock:
            return self.latest, self.latest_id


class SharedState:
    def __init__(self):
        self.lock = threading.Lock()
        self.jpeg = None
        self.jpeg_id = 0
        self.summary = {"online": False}
        self.viewers = 0
        self.people = []
        self.people_at = 0.0
        self.hud = ""


STATE = SharedState()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def _cors(self):
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Cache-Control", "no-store")

    def do_GET(self):
        if self.path.startswith("/status"):
            with STATE.lock:
                body = json.dumps(STATE.summary).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self._cors()
            self.end_headers()
            self.wfile.write(body)
            return
        if self.path.startswith("/stream"):
            self.send_response(200)
            self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=frame")
            self._cors()
            self.end_headers()
            last = -1
            with STATE.lock:
                STATE.viewers += 1
            try:
                while True:
                    with STATE.lock:
                        jpg, jid = STATE.jpeg, STATE.jpeg_id
                    if jpg is None or jid == last:
                        time.sleep(0.02)
                        continue
                    last = jid
                    self.wfile.write(b"--frame\r\nContent-Type: image/jpeg\r\nContent-Length: "
                                     + str(len(jpg)).encode() + b"\r\n\r\n" + jpg + b"\r\n")
            except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError, OSError):
                return
            finally:
                with STATE.lock:
                    STATE.viewers -= 1
        self.send_response(404)
        self._cors()
        self.end_headers()


def start_server(port):
    try:
        srv = ThreadingHTTPServer(("0.0.0.0", port), Handler)
    except OSError:
        print(f"[error] port {port} is already in use — another copy of the AI is running "
              f"(close the old PowerShell window running arrow_person_detect.py)", flush=True)
        raise SystemExit(1)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


# Sends detection results to Firebase
class Publisher(threading.Thread):
    def __init__(self, min_gap=0.5, heartbeat=2.0):
        super().__init__(daemon=True)
        self.min_gap, self.heartbeat = min_gap, heartbeat
        self.pending = None
        self.lock = threading.Lock()
        self.session = requests.Session()
        self.warned = False

    def submit(self, data):
        with self.lock:
            self.pending = data

    def run(self):
        last_sent, last_key = 0.0, None
        rest_until = 0.0
        while True:
            time.sleep(0.05)
            with self.lock:
                data = self.pending
            if data is None or time.time() < rest_until:
                continue
            key = (data["count"], tuple(data["ids"]))
            now = time.time()
            if (key != last_key and now - last_sent >= self.min_gap) or now - last_sent >= self.heartbeat:
                try:
                    r = self.session.put(f"{FIREBASE}/rover/ai.json?print=silent", json=data, timeout=4)
                    if r.status_code >= 300 and not self.warned:
                        print(f"[firebase] write failed: HTTP {r.status_code} — add 'ai' to the Firebase rules")
                        self.warned = True
                except requests.RequestException as e:
                    if not self.warned:
                        print(f"[firebase] write error: {e.__class__.__name__} — no internet? The dashboard reads the AI from the local server instead.")
                        self.warned = True
                    rest_until = time.time() + 20
                last_sent, last_key = now, key


# Reads rover GPS so each sighting gets a location
class GpsPoller(threading.Thread):

    def __init__(self, local_url="http://127.0.0.1:8100/api/gps"):
        super().__init__(daemon=True)
        self.lock = threading.Lock()
        self.gps = {}
        self.local_url = local_url
        self.session = requests.Session()
        self.fb_rest_until = 0.0

    def run(self):
        while True:
            got = False
            try:
                r = self.session.get(self.local_url, timeout=1)
                if r.ok:
                    j = r.json() or {}
                    if j.get("gps") and j.get("ageS", 99) < 6:
                        with self.lock:
                            self.gps = j["gps"]
                        got = True
            except (requests.RequestException, ValueError):
                pass
            if not got and time.time() >= self.fb_rest_until:
                try:
                    r = self.session.get(f"{FIREBASE}/rover/telemetry/gps.json", timeout=4)
                    if r.ok:
                        with self.lock:
                            self.gps = r.json() or {}
                except requests.RequestException:
                    self.fb_rest_until = time.time() + 20
            time.sleep(2)

    def get(self):
        with self.lock:
            return dict(self.gps)


def _metres(a, b):
    import math
    if not (a and b and a.get("fix") and b.get("fix") and a.get("lat") is not None and b.get("lat") is not None):
        return None
    la1, lo1, la2, lo2 = map(math.radians, (a["lat"], a["lon"], b["lat"], b["lon"]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 6371000 * 2 * math.asin(math.sqrt(h))


# Saves a snapshot and log line for each new person
class SightingLogger:
    KEEP_ONLINE = 30
    HANDOFF_S = 8
    HANDOFF_MATCH = 0.55
    HANDOFF_DIST = 0.25
    MATCH = 0.80

    def __init__(self, folder, gps, log_conf, memory_min=10, move_m=25, confirm_frames=3):
        self.folder, self.gps, self.log_conf = folder, gps, log_conf
        self.memory_s, self.move_m, self.confirm_frames = memory_min * 60, move_m, confirm_frames
        self.hits = {}
        self.link = {}
        self.persons = {}
        self.next_person = 1
        self.rows = []
        self.online_keys = []
        self.session = requests.Session()
        self.total = 0
        self.skipped = 0
        os.makedirs(folder, exist_ok=True)
        self.csv_path = os.path.join(folder, "people_found.csv")
        try:
            with open(self.csv_path, newline="") as f:
                nums = [int(r[1]) for r in csv.reader(f) if len(r) >= 2 and r[1].isdigit()]
            self.next_person = max(nums, default=0) + 1
        except OSError:
            pass
        if not os.path.exists(self.csv_path):
            with open(self.csv_path, "w", newline="") as f:
                csv.writer(f).writerow(["time", "person", "track_id", "confidence", "gps_fix", "lat", "lon", "satellites", "photo", "crop"])

    @staticmethod
    def _fingerprint(cv2, raw, box):
        x1, y1, x2, y2 = box
        w, h = x2 - x1, y2 - y1
        if w < 12 or h < 24:
            return None
        ix1, ix2 = max(0, x1 + int(w * 0.2)), max(0, x2 - int(w * 0.2))
        parts = []
        for ya, yb in ((0.10, 0.50), (0.50, 0.95)):
            crop = raw[max(0, y1 + int(h * ya)):max(0, y1 + int(h * yb)), ix1:ix2]
            if crop.size == 0:
                return None
            hsv = cv2.cvtColor(crop, cv2.COLOR_BGR2HSV)
            mask = cv2.inRange(hsv, (0, 0, 25), (180, 255, 245))
            hist = cv2.calcHist([hsv], [0, 1, 2], mask, [12, 6, 4], [0, 180, 0, 256, 0, 256])
            parts.append(cv2.normalize(hist, hist).flatten())
        import numpy as _np
        return _np.concatenate(parts).astype("float32")

    @staticmethod
    def _sim(cv2, a, b):
        if a is None or b is None or not hasattr(b, "shape") or a.shape != b.shape:
            return 0.0
        n = a.shape[0] // 2
        return min(float(cv2.compareHist(a[:n], b[:n].astype("float32"), cv2.HISTCMP_CORREL)),
                   float(cv2.compareHist(a[n:], b[n:].astype("float32"), cv2.HISTCMP_CORREL)))

    def _same_place(self, person, g):
        d = _metres(person["gps"], g)
        return d is None or d < self.move_m

    def label(self, tid):
        return f"P{self.link[tid]}" if tid in self.link else None

    def update(self, frame_annotated, frame_raw, people, draw_fn=None):
        import cv2
        now = time.time()
        g = self.gps.get()
        present = {p["id"] for p in people if p["id"] is not None}
        for tid in list(self.hits):
            if tid not in present:
                del self.hits[tid]
                if tid in self.link:
                    self.persons[self.link[tid]]["lost_at"] = now
        visible_persons = {self.link[t] for t in present if t in self.link}
        for p in people:
            tid = p["id"]
            if tid is None:
                continue
            self.hits[tid] = self.hits.get(tid, 0) + 1
            if tid in self.link:
                per = self.persons[self.link[tid]]
                fp = self._fingerprint(cv2, frame_raw, p["box"])
                if fp is not None and hasattr(per["hist"], "shape"):
                    per["hist"] = 0.9 * per["hist"] + 0.1 * fp
                per["lost_at"] = None
                per["box"] = p["box"]
                per["fw"] = frame_raw.shape[1]
                continue
            if self.hits[tid] < self.confirm_frames or p["conf"] < self.log_conf:
                continue
            fp = self._fingerprint(cv2, frame_raw, p["box"])
            cands = [(n, per) for n, per in self.persons.items()
                     if n not in visible_persons and now - per["t"] < self.memory_s and self._same_place(per, g)]
            match, why = None, ""
            cx = (p["box"][0] + p["box"][2]) / 2
            fw = frame_raw.shape[1]
            scored = sorted(((self._sim(cv2, fp, per["hist"]), n, per) for n, per in cands), reverse=True, key=lambda t: t[0])
            for score, n, per in scored:
                if per.get("lost_at") and now - per["lost_at"] < self.HANDOFF_S and per.get("box"):
                    ocx = (per["box"][0] + per["box"][2]) / 2
                    if abs(cx - ocx) < self.HANDOFF_DIST * fw and score >= self.HANDOFF_MATCH:
                        match, why = n, f"hand-off, look-alike {score:.2f}"
                        break
                if score >= self.MATCH:
                    runner_up = next((s2 for s2, n2, _ in scored if n2 != n), 0.0)
                    if score - runner_up >= 0.08:
                        match, why = n, f"look-alike {score:.2f}"
                        break
            if match is not None:
                self.link[tid] = match
                self.persons[match]["lost_at"] = None
                visible_persons.add(match)
                self.skipped += 1
                print(f"[sighting] ID {tid} is person P{match} again ({why}) — not saved twice")
                continue
            n = self.next_person
            self.next_person += 1
            self.link[tid] = n
            self.persons[n] = {"hist": fp, "t": now, "gps": g, "lost_at": None, "box": p["box"]}
            visible_persons.add(n)
            if frame_annotated is None:
                labelled = [dict(q, label=f"P{self.link[q['id']]}" if q["id"] in self.link else "person", saved=q["id"] in self.link)
                            for q in people]
                frame_annotated = draw_fn(frame_raw.copy(), labelled) if draw_fn else frame_raw.copy()
            self._save(cv2, frame_annotated, frame_raw, p, n)
        for n in [n for n, per in self.persons.items() if now - per["t"] > self.memory_s and n not in visible_persons]:
            del self.persons[n]
            for t in [t for t, m in self.link.items() if m == n and t not in present]:
                del self.link[t]

    def _save(self, cv2, annotated, raw, p, person):
        g = self.gps.get()
        stamp = dt.datetime.now()
        day = os.path.join(self.folder, stamp.strftime("%Y-%m-%d"))
        os.makedirs(day, exist_ok=True)
        base = f"{stamp.strftime('%H%M%S')}_P{person}"
        x1, y1, x2, y2 = p["box"]
        h, w = raw.shape[:2]
        pad = 20
        crop = raw[max(0, y1 - pad):min(h, y2 + pad), max(0, x1 - pad):min(w, x2 + pad)]
        photo_path, crop_path = os.path.join(day, base + ".jpg"), os.path.join(day, base + "_crop.jpg")
        cv2.imwrite(photo_path, annotated, [cv2.IMWRITE_JPEG_QUALITY, 90])
        if crop.size:
            cv2.imwrite(crop_path, crop, [cv2.IMWRITE_JPEG_QUALITY, 90])
        fix = bool(g.get("fix"))
        lat, lon = (g.get("lat"), g.get("lon")) if fix else (None, None)
        rec = {"time": stamp.isoformat(timespec="seconds"), "person": person, "trackId": p["id"], "confidence": p["conf"],
               "gps": {"fix": fix, "lat": lat, "lon": lon, "sats": g.get("sats"), "utc": g.get("utc")},
               "photo": os.path.relpath(photo_path, self.folder).replace(os.sep, "/"),
               "crop": os.path.relpath(crop_path, self.folder).replace(os.sep, "/")}
        with open(os.path.join(day, base + ".json"), "w") as f:
            json.dump(rec, f, indent=2)
        try:
            with open(self.csv_path, "a", newline="") as f:
                csv.writer(f).writerow([rec["time"], person, p["id"], p["conf"], fix, lat or "", lon or "", g.get("sats", ""),
                                        rec["photo"], rec["crop"]])
        except OSError as e:
            print(f"[sighting] could not add to {self.csv_path} ({e.__class__.__name__}) — close it in Excel", flush=True)
        self.rows.append(rec)
        self.total += 1
        self._write_gallery()
        where = f"{lat:.6f}, {lon:.6f}" if fix else "no GPS fix"
        print(f"[sighting] NEW person P{person} ({p['conf']:.2f}) at {where} → {photo_path}")
        th = crop if crop.size else annotated
        scale = 160 / max(th.shape[:2])
        th = cv2.resize(th, (max(1, int(th.shape[1] * scale)), max(1, int(th.shape[0] * scale))))
        ok, enc = cv2.imencode(".jpg", th, [cv2.IMWRITE_JPEG_QUALITY, 70])
        online = {"t": int(stamp.timestamp() * 1000), "time": rec["time"], "person": person, "trackId": p["id"], "conf": p["conf"],
                  "fix": fix, "lat": lat, "lon": lon, "sats": g.get("sats"),
                  "thumb": "data:image/jpeg;base64," + base64.b64encode(enc.tobytes()).decode() if ok else ""}
        threading.Thread(target=self._push, args=(online,), daemon=True).start()

    def _push(self, online):
        try:
            r = self.session.post(f"{FIREBASE}/rover/detections.json", json=online, timeout=6)
            if r.status_code >= 300:
                print(f"[firebase] sighting not saved online: HTTP {r.status_code} — add 'detections' to the Firebase rules")
                return
            self.online_keys.append(r.json().get("name"))
            while len(self.online_keys) > self.KEEP_ONLINE:
                old = self.online_keys.pop(0)
                self.session.delete(f"{FIREBASE}/rover/detections/{old}.json", timeout=6)
        except requests.RequestException as e:
            print(f"[firebase] sighting upload failed: {e.__class__.__name__} (saved locally)")

    def _write_gallery(self):
        cards = []
        for rec in reversed(self.rows[-200:]):
            g = rec["gps"]
            where = (f'<a href="https://www.openstreetmap.org/?mlat={g["lat"]}&mlon={g["lon"]}#map=18/{g["lat"]}/{g["lon"]}">'
                     f'{g["lat"]:.6f}, {g["lon"]:.6f}</a> · {g.get("sats") or "?"} sats') if g["fix"] else "no GPS fix"
            cards.append(f'<figure><a href="{html.escape(rec["photo"])}"><img src="{html.escape(rec["crop"])}" alt=""></a>'
                         f'<figcaption><b>Person P{rec.get("person", rec["trackId"])}</b> · {rec["confidence"]:.2f}<br>{html.escape(rec["time"].replace("T", " "))}'
                         f'<br>{where}</figcaption></figure>')
        page = ("<!doctype html><meta charset=utf-8><title>ARROW sightings</title>"
                "<style>body{font:14px system-ui;margin:20px;background:#0d1b2b;color:#eef6ff}a{color:#42d9ff}"
                "main{display:grid;grid-template-columns:repeat(auto-fill,minmax(180px,1fr));gap:14px}"
                "figure{margin:0;background:#102238;border:1px solid #203951;border-radius:10px;padding:8px}"
                "img{width:100%;height:200px;object-fit:cover;border-radius:6px}figcaption{font-size:12px;margin-top:6px;line-height:1.5}</style>"
                f"<h1>ARROW sightings ({len(self.rows)} this session)</h1><main>{''.join(cards)}</main>")
        with open(os.path.join(self.folder, "index.html"), "w", encoding="utf-8") as f:
            f.write(page)


# YOLOv8 + ByteTrack loop
def main():
    ap = argparse.ArgumentParser(description="ARROW Lite person detection")
    ap.add_argument("--cam", help="camera IP (default: read from Firebase)")
    ap.add_argument("--conf", type=float, default=0.30, help="min detection confidence (0-1)")
    ap.add_argument("--imgsz", type=int, default=480, help="model input size (320 faster, 640 more accurate)")
    ap.add_argument("--port", type=int, default=8001, help="annotated stream port")
    ap.add_argument("--model", default="yolov8s.pt", help="YOLO model: yolov8n.pt (fast) / yolov8s.pt (better) / yolov8m.pt (best, slow)")
    ap.add_argument("--cam-quality", type=int, default=10, help="camera JPEG quality on start (lower = sharper, 10-15)")
    ap.add_argument("--no-enhance", action="store_true", help="don't brighten dark frames")
    ap.add_argument("--log-conf", type=float, default=0.45, help="min confidence to save a sighting")
    ap.add_argument("--memory", type=float, default=10, help="minutes a saved person is remembered (not saved again)")
    ap.add_argument("--move-m", type=float, default=25, help="save the same person again only if the rover moved this many metres")
    ap.add_argument("--out", default="detections", help="folder for sighting photos")
    ap.add_argument("--gps-url", default="http://127.0.0.1:8100/api/gps", help="local ARROW server GPS (v2.6, works offline)")
    args = ap.parse_args()

    try:
        import cv2
        import numpy as np
        from ultralytics import YOLO
    except ImportError as e:
        sys.exit(f"Missing library ({e.name}). Run:  pip install ultralytics requests")

    cam_ip = args.cam
    while not cam_ip:
        try:
            cam_ip = find_camera_ip()
        except Exception as e:
            print(f"[camera] not found yet ({e}); retrying in 5 s", flush=True)
            time.sleep(5)
    stream_url = f"http://{cam_ip}:81/stream"
    print(f"[setup] camera {cam_ip}  model {args.model}  conf {args.conf}  imgsz {args.imgsz}")
    print("[setup] loading model (first run downloads it once)…")
    model = YOLO(args.model)
    try:
        import openvino  # noqa: F401
        ov_dir = os.path.splitext(args.model)[0] + f"_openvino_model_{args.imgsz}"
        if not os.path.isdir(ov_dir):
            print("[setup] converting the model for OpenVINO (one time, ~1 min)…", flush=True)
            out = model.export(format="openvino", imgsz=args.imgsz, half=False)
            os.replace(out, ov_dir)
        model = YOLO(ov_dir, task="detect")
        print(f"[setup] using OpenVINO model {ov_dir}", flush=True)
    except ImportError:
        print("[setup] tip: pip install openvino  → 2–3× faster AI on Intel laptops", flush=True)
    except Exception as e:
        print(f"[setup] OpenVINO not used ({e.__class__.__name__}: {e}); running PyTorch", flush=True)
    for var, val in (("framesize", 8), ("quality", args.cam_quality)):
        try:
            requests.get(f"http://{cam_ip}/control", params={"var": var, "val": val}, timeout=3)
        except requests.RequestException:
            pass
    print(f"[setup] camera set to 640x480, JPEG quality {args.cam_quality}")
    clahe = cv2.createCLAHE(clipLimit=2.0, tileGridSize=(8, 8))

    reader = MjpegReader(stream_url)
    reader.start()
    start_server(args.port)
    pub = Publisher()
    pub.start()
    gps = GpsPoller(args.gps_url)
    gps.start()
    logger = SightingLogger(args.out, gps, args.log_conf, args.memory, args.move_m)
    print(f"[setup] sightings → {os.path.abspath(args.out)}  (gallery: {os.path.abspath(os.path.join(args.out, 'index.html'))})")
    print(f"[setup] annotated stream: http://localhost:{args.port}/stream   status: http://localhost:{args.port}/status")
    print("[setup] press Ctrl+C to stop\n")

    def enhance(frame):
        if args.no_enhance:
            return frame
        lab = cv2.cvtColor(frame, cv2.COLOR_BGR2LAB)
        if lab[..., 0].mean() < 140 or lab[..., 0].std() < 45:
            lab[..., 0] = clahe.apply(lab[..., 0])
            frame = cv2.cvtColor(lab, cv2.COLOR_LAB2BGR)
        return frame

    def draw(frame, people, hud, bar=True):
        for p in people:
            x1, y1, x2, y2 = p["box"]
            colour = (109, 240, 196) if p.get("saved") else (66, 217, 255)
            cv2.rectangle(frame, (x1, y1), (x2, y2), colour, 2)
            label = p.get("label", "person")
            (tw, th), _ = cv2.getTextSize(label, cv2.FONT_HERSHEY_SIMPLEX, 0.5, 1)
            cv2.rectangle(frame, (x1, max(0, y1 - th - 6)), (x1 + tw + 6, y1), colour, -1)
            cv2.putText(frame, label, (x1 + 3, y1 - 4), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (7, 17, 31), 1, cv2.LINE_AA)
        if bar:
            cv2.rectangle(frame, (0, 0), (frame.shape[1], 24), (7, 17, 31), -1)
            cv2.putText(frame, hud, (8, 17), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (196, 240, 109), 1, cv2.LINE_AA)
        return frame

    def video_loop():
        last = -1
        while True:
            with STATE.lock:
                viewers = STATE.viewers
            jpg, jid = reader.get()
            if viewers <= 0 or jpg is None or jid == last:
                time.sleep(0.01)
                continue
            last = jid
            frame = cv2.imdecode(np.frombuffer(jpg, np.uint8), cv2.IMREAD_COLOR)
            if frame is None:
                continue
            frame = enhance(frame)
            with STATE.lock:
                people = STATE.people if time.time() - STATE.people_at < 1.5 else []
                hud = STATE.hud
            ok, enc = cv2.imencode(".jpg", draw(frame, people, hud, bar=False), [cv2.IMWRITE_JPEG_QUALITY, 75])
            if ok:
                with STATE.lock:
                    STATE.jpeg, STATE.jpeg_id = enc.tobytes(), STATE.jpeg_id + 1

    threading.Thread(target=video_loop, daemon=True).start()

    seen_ids = set()
    last_id = -1
    t_window, n_window, fps = time.time(), 0, 0.0
    last_print = 0.0
    while True:
        jpg, jid = reader.get()
        if jpg is None or jid == last_id:
            time.sleep(0.005)
            if not reader.connected and time.time() - last_print > 5:
                last_print = time.time()
                print("[camera] waiting for frames…", flush=True)
            continue
        last_id = jid
        frame = cv2.imdecode(np.frombuffer(jpg, np.uint8), cv2.IMREAD_COLOR)
        if frame is None:
            continue
        frame = enhance(frame)
        raw = frame.copy()
        t0 = time.time()
        res = model.track(frame, persist=True, classes=[PERSON_CLASS], conf=args.conf,
                          imgsz=args.imgsz, tracker=TRACKER_YAML, verbose=False)[0]
        infer_ms = (time.time() - t0) * 1000

        people = []
        if res.boxes is not None and len(res.boxes):
            xyxy = res.boxes.xyxy.cpu().numpy().astype(int)
            confs = res.boxes.conf.cpu().numpy()
            ids = res.boxes.id.cpu().numpy().astype(int) if res.boxes.id is not None else [None] * len(xyxy)
            fh = frame.shape[0]
            for (x1, y1, x2, y2), c, tid in zip(xyxy, confs, ids):
                if (y2 - y1) < 0.04 * fh and (x2 - x1) < 0.04 * fh:
                    continue
                people.append({"id": None if tid is None else int(tid), "conf": round(float(c), 2),
                               "box": [int(x1), int(y1), int(x2), int(y2)]})
                if tid is not None:
                    seen_ids.add(int(tid))

        n_window += 1
        if time.time() - t_window >= 2:
            fps = n_window / (time.time() - t_window)
            t_window, n_window = time.time(), 0

        def hud_text():
            g = gps.get()
            gtxt = f"GPS {g.get('sats', 0)} sats" + (" FIX" if g.get("fix") else " no fix")
            return f"PEOPLE {len(people)}   AI {fps:4.1f} fps   {infer_ms:4.0f} ms   {gtxt}   SAVED {logger.total}"

        logger.update(None, raw, people, draw_fn=lambda img, ppl: draw(img, ppl, hud_text()))
        for p in people:
            pl = logger.label(p["id"]) if p["id"] is not None else None
            p["saved"] = bool(pl)
            p["label"] = f"{pl} saved  {p['conf']:.2f}" if pl else (f"ID {p['id']}  {p['conf']:.2f}" if p["id"] is not None else f"person {p['conf']:.2f}")

        ids_now = sorted(p["id"] for p in people if p["id"] is not None)
        summary = {
            "online": True, "count": len(people), "ids": ids_now, "uniqueSeen": logger.next_person - 1,
            "fps": round(fps, 1), "inferMs": round(infer_ms), "model": args.model,
            "conf": args.conf, "camera": cam_ip, "updatedAt": int(time.time() * 1000),
            "people": [{k: p[k] for k in ("id", "conf", "box")} for p in people[:10]],
            "sightings": logger.total, "stream": f"http://localhost:{args.port}/stream",
            "camFps": round(reader.fps, 1),
        }
        with STATE.lock:
            STATE.people, STATE.people_at, STATE.hud = people, time.time(), hud_text()
            STATE.summary = summary
        pub.submit(summary)

        if time.time() - last_print > 2:
            last_print = time.time()
            print(f"[ai] people {len(people)}  ids {ids_now}  fps {fps:4.1f}  infer {infer_ms:4.0f} ms  "
                  f"people saved {logger.total}  camera {reader.fps:4.1f} fps", flush=True)

if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        try:
            requests.put(f"{FIREBASE}/rover/ai.json?print=silent",
                         json={"online": False, "count": 0, "ids": [], "updatedAt": int(time.time() * 1000)}, timeout=2)
        except Exception:
            pass
        print("\nStopped.")
