"""Creates your private config files (secrets.h x2 and firebase-config.js) from a few questions."""
import getpass
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROVER = os.path.join(ROOT, "firmware", "arrow_rover", "secrets.h")
CAM = os.path.join(ROOT, "firmware", "arrow_cam", "secrets.h")
WEB = os.path.join(ROOT, "ground_station", "web", "firebase-config.js")
KEYS = ["apiKey", "authDomain", "databaseURL", "projectId", "storageBucket", "messagingSenderId", "appId"]


def ask(prompt, default=None, secret=False):
    label = f"{prompt} [{default}]: " if default else f"{prompt}: "
    while True:
        value = (getpass.getpass(label) if secret else input(label)).strip()
        if value or default:
            return value or default
        print("  This one is needed.")


def c_str(s):
    return s.replace("\\", "\\\\").replace('"', '\\"')


def read_firebase_block():
    print("\nPaste the firebaseConfig block from the Firebase console")
    print("(Project settings -> Your apps -> Web app). Press Enter on an empty line when done:")
    lines = []
    while True:
        line = sys.stdin.readline()
        if not line or (not line.strip() and lines):
            break
        lines.append(line)
    text = "".join(lines)
    cfg = {k: m.group(1) for k in KEYS if (m := re.search(rf'{k}\s*:\s*["\']([^"\']+)["\']', text))}
    if "databaseURL" not in cfg:
        cfg["databaseURL"] = ask("databaseURL was not in the block. Paste the Realtime Database URL")
    return cfg


def confirm_overwrite(path):
    if not os.path.exists(path):
        return True
    return input(f"{os.path.relpath(path, ROOT)} already exists. Overwrite? [y/N]: ").strip().lower() == "y"


def main():
    print("ARROW Lite setup - writes your private config files (they are git-ignored).\n")
    ssid = ask("Wi-Fi name (2.4 GHz)")
    password = ask("Wi-Fi password", secret=True)
    ap_pass = ask("Setup hotspot password (8+ chars)", "arrow1234")
    while len(ap_pass) < 8:
        ap_pass = ask("Must be at least 8 characters")
    ota_pass = ask("Camera OTA upload password", secret=True)
    cfg = read_firebase_block()

    host = re.sub(r"^https?://", "", cfg["databaseURL"]).rstrip("/")
    cfg["databaseURL"] = "https://" + host

    common = (f'#pragma once\n#define WIFI_SSID          "{c_str(ssid)}"\n'
              f'#define WIFI_PASSWORD      "{c_str(password)}"\n'
              f'#define FIREBASE_HOST      "{c_str(host)}"\n')
    files = {
        ROVER: common + f'#define SETUP_AP_PASSWORD  "{c_str(ap_pass)}"\n',
        CAM: common + f'#define OTA_PASSWORD       "{c_str(ota_pass)}"\n#define SETUP_AP_PASSWORD  "{c_str(ap_pass)}"\n',
        WEB: "window.ARROW_FIREBASE = {\n" + ",\n".join(f'  {k}: "{cfg[k]}"' for k in KEYS if k in cfg) + "\n};\n",
    }
    for path, text in files.items():
        if confirm_overwrite(path):
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            print("  wrote", os.path.relpath(path, ROOT))
        else:
            print("  skipped", os.path.relpath(path, ROOT))
    print("\nDone. Next: flash the two sketches (docs/SETUP.md, steps 3 and 4).")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nCancelled. Nothing else was written.")
