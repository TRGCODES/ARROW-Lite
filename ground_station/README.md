# Ground station

Runs on the laptop. Serves the dashboard and phone app and runs the AI.

| File | What it does |
|---|---|
| `arrow_server.py` | Web server on port 8100: dashboard, phone app, rover/camera finder, AI start/stop |
| `arrow_person_detect.py` | YOLOv8 + ByteTrack person detection on port 8101, saves sightings |
| `arrow_bytetrack.yaml` | Tracker settings |
| `web/index.html`, `controller.js`, `style.css` | Dashboard |
| `web/app.html` | Phone app (ARROW Pilot) |
| `web/firebase-config.example.js` | Template for your `firebase-config.js` |
| `install.bat` | Windows: install Python packages |
| `ARROW.vbs` / `Stop ARROW.bat` | Windows: start / stop |
| `start.sh` | macOS / Linux: install if needed and start |

## Run

```bash
pip install -r requirements.txt
python arrow_server.py
```

Open http://localhost:8100 (dashboard) or http://localhost:8100/phone (QR code for the phone app).

## Pages and API

| URL | Purpose |
|---|---|
| `/` | Dashboard |
| `/app` | Phone app |
| `/phone` | QR code for the phone app |
| `/api/status` | Server, AI and camera status |
| `/api/sightings` | People found |
