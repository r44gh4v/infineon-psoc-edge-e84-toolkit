"""Loopback HTTP transport for the E84 dashboard."""
import json
import secrets
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit

import serial

PAGE = Path(__file__).with_name("dashboard.html")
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
            elif path == "/api/kits":
                self.reply(200, {"kits": find_kits(), "token": token})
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
            except (ValueError, TypeError, KeyError, serial.SerialException) as exc:
                self.reply(400, {"error": str(exc)})
                return
            if isinstance(result, bytes):
                self.reply(200, result, "application/octet-stream")
            else:
                self.reply(200, result)

        def request_api(self, request):
            with lock:
                if self.path == "/api/open":
                    kit = next((k for k in find_kits() if k["port"] == request["port"]
                                and k["serial"] == request["serial"]), None)
                    baud = request["baud"]
                    if not kit or type(baud) is not int or not 1200 <= baud <= 2000000:
                        raise ValueError("Board disconnected or unsupported baud rate.")
                    if any(dev.port == kit["port"] for dev, _ in sessions.values()):
                        raise ValueError("Port is already open in a dashboard tab.")
                    dev = serial.Serial(kit["port"], request["baud"], timeout=0, write_timeout=0.15)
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
