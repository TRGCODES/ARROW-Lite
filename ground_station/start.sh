#!/usr/bin/env bash
# Starts the ARROW ground station on macOS / Linux
cd "$(dirname "$0")"
python3 -c "import ultralytics, requests, cv2" 2>/dev/null || python3 -m pip install -r requirements.txt
echo "Dashboard: http://localhost:8100   Phone QR: http://localhost:8100/phone"
python3 arrow_server.py
