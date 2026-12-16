"""Loopback HTTP transport for the E84 dashboard."""
import json
import secrets
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit

import serial

PAGE = Path(__file__).with_name("dashboard.html")
ROOT = PAGE.parent.parent
BUILT_WORKBENCH = "workspace/e84-workbench/build/app_combined.hex"
BENCH_WORKBENCH = "firmware/e84-workbench-0.6.2-dev.hex"
IMAGES = {
    "sensors": ("Workbench sensors", "shell", (BENCH_WORKBENCH, BUILT_WORKBENCH, "firmware/e84-workbench-0.6.1-dev.hex", "logs/dashboard-before-unified.hex", "workspace/e84-shell/build/app_combined.hex"), "Use Workbench to stream motion, temperature, humidity, pressure, compass and microphone levels, view radar presence and range, and control board I/O. The integrated image also scans Wi-Fi and advertises Bluetooth Find Me."),
    "gesture": ("Radar gestures", "gesture", ("workspace/10-radar-example/build/app_combined.hex",), "Run the DEEPCRAFT radar gesture classifier and inspect its reported labels and scores. Press SW2 after connecting to replay startup output."),
    "ml": ("ML profiler", "ml", ("workspace/22-ml-profiler/build/app_combined.hex",), "Run Infineon’s regression dataset and compare CPU and NPU inference timings. Press SW2 after connecting to rerun the local regression."),
    "camera": ("USB camera and Face ID", "camera", ("workspace/23-usb-face-id/build/app_combined.hex",), "Plug the camera into J2 and the computer into J1. Open the integrated Face ID viewer in Chrome or Edge. The viewer uses its own serial connection for JPEG video and face metadata."),
}
RADIO_FALLBACKS = {
    "wifi": ("Wi-Fi scan", "wifi", ("workspace/20-wifi-scan/build/app_combined.hex",), "Scan nearby access points."),
    "ble": ("Bluetooth Find Me", "ble", ("workspace/21-ble-findme/build/app_combined.hex",), "Advertise an Immediate Alert Bluetooth service."),
}


def firmware_images():
    if any((ROOT / path).is_file() for path in (BENCH_WORKBENCH, BUILT_WORKBENCH)):
        return IMAGES
    return {**IMAGES, **RADIO_FALLBACKS}
CAMERA_VIEWER = ROOT / "workspace/23-usb-face-id/proj_cm55/web_streaming"
# Older Face ID viewers use Modbus CRC even though their firmware sends CCITT.
LEGACY_CAMERA_CRC = """crc ^= data[i];
                for (let j = 0; j < 8; j++) {
                    if (crc & 0x0001) {
                        crc = (crc >> 1) ^ 0xA001;
                    } else {
                        crc >>= 1;
                    }
                }"""
CAMERA_CCITT_CRC = """crc ^= data[i] << 8;
                for (let j = 0; j < 8; j++) {
                    crc = ((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0)) & 0xFFFF;
                }"""

CAMERA_ASSETS = {
    "/camera/face_id_web_streaming.html": "text/html; charset=utf-8",
    "/camera/facial-recognition-icon.eps.png": "image/png",
}


def image_path(paths):
    return next((ROOT / path for path in paths if (ROOT / path).is_file()), None)


def run_programmer(command, label, timeout=240):
    cli = [sys.executable, str(PAGE.with_name("e84.py"))]
    result = subprocess.run(cli + command, cwd=ROOT, capture_output=True, text=True,
                            errors="replace", timeout=timeout)
    if result.returncode:
        details = (result.stdout + result.stderr).strip()[-2200:]
        raise ValueError(f"{label} failed.\n{details}")


def verify_backup(serial_number):
    run_programmer(["restore", "-k", serial_number, "--check-only"], "Backup check")
ASSETS = {
    "/dashboard.css": "text/css; charset=utf-8",
    "/dashboard-data.js": "text/javascript; charset=utf-8",
    "/dashboard-panels.js": "text/javascript; charset=utf-8",
    "/dashboard-visuals.js": "text/javascript; charset=utf-8",
    "/dashboard-media.js": "text/javascript; charset=utf-8",
    "/vendor/echarts.min.js": "text/javascript; charset=utf-8",
}
IDLE_SECONDS = 15


def run_dashboard(port, find_kits, open_browser):
    token = secrets.token_urlsafe(24)
    sessions = {}
    lock = threading.Lock()
    stopped = threading.Event()
    programming = threading.Lock()

    def expire():
        while not stopped.wait(1):
            with lock:
                for key, (dev, used) in list(sessions.items()):
                    if time.monotonic() - used > IDLE_SECONDS:
                        sessions.pop(key)
                        dev.close()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def reply(self, status, data, mime="application/json"):
            if mime == "application/json":
                data = json.dumps(data).encode()
            self.send_response(status)
            self.send_header("Content-Type", mime)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            if self.headers.get("Host") != host:
                self.reply(403, {"error": "Open the dashboard from the launcher."})
                return
            path = urlsplit(self.path).path
            if path in ("/", "/dashboard.html"):
                self.reply(200, PAGE.read_bytes(), "text/html; charset=utf-8")
            elif path in ASSETS:
                self.reply(200, (PAGE.parent / path.lstrip("/")).read_bytes(), ASSETS[path])
            elif path in CAMERA_ASSETS:
                asset = CAMERA_VIEWER / path.rsplit("/", 1)[1]
                if asset.is_file():
                    data = asset.read_bytes()
                    if asset.suffix == ".html":
                        html = data.decode("utf-8").replace("\r\n", "\n")
                        data = html.replace(LEGACY_CAMERA_CRC, CAMERA_CCITT_CRC, 1).encode("utf-8")
                    self.reply(200, data, CAMERA_ASSETS[path])
                else:
                    self.reply(404, {"error": "Create the Face ID app as 23-usb-face-id first."})
            elif path == "/api/kits":
                self.reply(200, {"kits": find_kits(), "token": token})
            elif path == "/api/firmware":
                self.reply(200, {"images": [
                    {"id": key, "label": label, "profile": profile, "available": image_path(paths) is not None,
                     "description": description}
                    for key, (label, profile, paths, description) in firmware_images().items()
                ]})
            else:
                self.reply(404, {"error": "Unknown route."})

        def do_POST(self):
            if (self.headers.get("Host") != host or self.headers.get("Origin") != url
                    or self.headers.get("X-E84-Token") != token):
                self.reply(403, {"error": "Reload the dashboard from the launcher."})
                return
            try:
                length = int(self.headers.get("Content-Length", 0))
                if not 0 < length <= 4400:
                    raise ValueError("Invalid command length.")
                request = json.loads(self.rfile.read(length))
                if not isinstance(request, dict):
                    raise ValueError("Expected a JSON object.")
                result = self.request_api(request)
            except (ValueError, TypeError, KeyError, OSError, subprocess.TimeoutExpired) as exc:
                self.reply(400, {"error": str(exc)})
                return
            if isinstance(result, bytes):
                self.reply(200, result, "application/octet-stream")
            else:
                self.reply(200, result)

        def request_api(self, request):
            if self.path in ("/api/flash", "/api/backup"):
                flash = self.path == "/api/flash"
                with lock:
                    kit = next((k for k in find_kits() if k["serial"] == request["serial"]), None)
                    if not kit:
                        raise ValueError("Select a connected kit by its full serial.")
                    if any(dev.port == kit["port"] for dev, _ in sessions.values()):
                        raise ValueError("Disconnect the kit from the dashboard before programming or backup.")
                    if flash:
                        _, profile, paths, _ = firmware_images().get(request["image"], (None, None, (), None))
                        image = image_path(paths)
                        if image is None:
                            raise ValueError("This firmware has not been built in the workshop.")
                    if not programming.acquire(blocking=False):
                        raise ValueError("A firmware flash is already running.")
                try:
                    serial_number = kit["serial"]
                    if not flash:
                        backup_dir = ROOT / "backups" / f"oob-{serial_number}"
                        if not backup_dir.exists():
                            run_programmer(["backup", "-k", serial_number], "Factory backup", timeout=600)
                        verify_backup(serial_number)
                        return {"verified": True}
                    verify_backup(serial_number)
                    run_programmer(["flash", str(image), "-k", serial_number], "Programming and verification")
                    return {"profile": profile}
                finally:
                    programming.release()
            with lock:
                if self.path == "/api/open":
                    if programming.locked():
                        raise ValueError("Wait for programming to finish before connecting.")
                    kit = next((k for k in find_kits() if k["port"] == request["port"]
                                and k["serial"] == request["serial"]), None)
                    baud = request["baud"]
                    if not kit or type(baud) is not int or not 1200 <= baud <= 2000000:
                        raise ValueError("Board disconnected or unsupported baud rate.")
                    if any(dev.port == kit["port"] for dev, _ in sessions.values()):
                        raise ValueError("Port is already open in a dashboard tab.")
                    dev = serial.Serial(kit["port"], request["baud"], timeout=0, write_timeout=0.15)
                    if baud > 115200 and hasattr(dev, "set_buffer_size"):
                        try:
                            dev.set_buffer_size(rx_size=262144)
                        except (OSError, serial.SerialException):
                            pass  # Some KitProg3 drivers retain their default queue size.
                    key = secrets.token_urlsafe(16)
                    sessions[key] = dev, time.monotonic()
                    return {"id": key}
                key = request["id"]
                if self.path == "/api/close":
                    session = sessions.pop(key, None)
                    if session:
                        session[0].close()
                    return {}
                if key not in sessions:
                    raise ValueError("Serial session expired. Reconnect the board.")
                dev, _ = sessions[key]
                sessions[key] = dev, time.monotonic()
                if self.path == "/api/read":
                    return dev.read(16384)
                if self.path == "/api/write":
                    data = request["text"].encode()
                    if not data or len(data) > 1024:
                        raise ValueError("Invalid serial message size.")
                    dev.write(data)
                    return {}
                raise ValueError("Unknown route.")

    with ThreadingHTTPServer(("127.0.0.1", port), Handler) as server:
        host = f"127.0.0.1:{server.server_port}"
        url = f"http://{host}"
        print(f"Dashboard at {url}/dashboard.html. Choose a kit and click Connect. Ctrl+C to stop.", flush=True)
        threading.Thread(target=expire, daemon=True).start()
        if open_browser:
            import webbrowser
            webbrowser.open(f"{url}/dashboard.html")
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            stopped.set()
            with lock:
                for dev, _ in sessions.values():
                    dev.close()
