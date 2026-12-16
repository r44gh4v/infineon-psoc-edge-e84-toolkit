#!/usr/bin/env python3
"""
e84: one tool to find, flash, talk to and control PSOC Edge E84 AI kits.

  e84 kits                         list connected kits (serial, COM port, KitProg3 FW)
  e84 shell     [-k KIT] [--baud R] interactive console to e84-shell firmware (or any firmware)
  e84 cmd  "read all" [-k KIT]     send one command, print the JSON reply
  e84 stream [hz] [what] [--csv F] [--baud 1000000]
                                   live sensor stream (what = all|imu|env|sht|dps|io|mic|radar|mag|compass)
  e84 monitor   [-k KIT]           raw serial monitor (Ctrl+C to quit)
  e84 flash <hex|app-dir> [-k KIT] program a .hex or a built ModusToolbox app
  e84 flash-shell [-k KIT]         program the e84-shell control firmware
  e84 build <app> [--program]      make build (and program) a ModusToolbox app in the workspace
  e84 new <example-id> <name>      create a new app from an Infineon example (KIT_PSE84_AI)
  e84 examples [filter]            list examples available for KIT_PSE84_AI
  e84 code <app>                   open an app in VS Code (Infineon extension: Build / Program / Debug F5)
  e84 micropython [-k KIT]         download + flash Infineon's MicroPython (I2C/SPI/PDM/Wi-Fi), REPL on COM port
  e84 reset  [-k KIT]              hardware reset via the debugger
  e84 backup [-k KIT] / restore    factory-demo backup / restore (wraps backups/*.ps1)
  e84 dashboard                    open the browser dashboard (Web Serial)

KIT can be a serial-number prefix (e.g. 19200389), a COM port (COM8), or omitted when one kit is plugged in.
--baud R (shell/stream/cmd, or env E84_BAUD): the link always starts at 115200 and is switched to R
(1000000, 2000000) with a confirm-or-revert handshake; 115200 is restored on exit.

Python use:
    from e84 import Board
    b = Board()            # auto-detect
    b.rgb(1, 0, 1); print(b.read("env")); b.close()
    b = Board(baud=1000000)  # or b.set_baud(1000000); close() goes back to 115200
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

try:
    import serial
    import serial.tools.list_ports
except ImportError:  # pragma: no cover
    sys.exit("pyserial missing. Run python -m pip install -r tools/requirements.txt "
             "with the same Python interpreter you use to launch this tool.")

HERE = Path(__file__).resolve().parent
KIT_DIR = HERE.parent
WORKSPACE = KIT_DIR / "workspace"
MTB = Path(os.environ.get("E84_MTB_TOOLS", Path.home() / "ModusToolbox" / "tools_3.9"))
PROGTOOLS = Path(os.environ.get("E84_PROGRAMMING_TOOLS", "C:/Infineon/Tools/ModusToolboxProgtools-2.0"))
OPENOCD = PROGTOOLS / "openocd" / "bin" / "openocd.exe"
OPENOCD_SCRIPTS = PROGTOOLS / "openocd" / "scripts"
FWLOADER = PROGTOOLS / "fw-loader" / "bin" / "fw-loader.exe"
BASH = MTB / "modus-shell" / "bin" / "bash.exe"
PROJECT_CREATOR = MTB / "project-creator" / "project-creator-cli.exe"
SHELL_HEX = WORKSPACE / "e84-shell" / "build" / "app_combined.hex"
KITPROG_VID, KITPROG_PID = 0x04B4, 0xF155
BAUD = 115200                                  # boot rate of e84-shell (BSP config); every session starts here
BAUD_DEFAULT = BAUD
FAST_BAUDS = (1000000, 2000000)        # what e84-shell's "baud" command accepts besides 115200
BAUDS = (BAUD_DEFAULT,) + FAST_BAUDS
BAUD_CONFIRM_S = 2.0                           # firmware reverts to 115200 if "baud ok" does not arrive in time


# --------------------------------------------------------------------------- discovery
def find_kits():
    """Return [{'serial', 'port'}] for every KitProg3 USB-UART."""
    kits = []
    for p in serial.tools.list_ports.comports():
        if p.vid == KITPROG_VID and p.pid == KITPROG_PID:
            kits.append({"serial": p.serial_number or "?", "port": p.device})
    return sorted(kits, key=lambda k: k["serial"])


def pick_kit(sel: str | None):
    kits = find_kits()
    if not kits:
        sys.exit("No KitProg3 found. Plug the kit's J1 USB-C port into the PC.")
    if sel is None:
        if len(kits) > 1:
            sys.exit("Several kits connected; choose one with -k:\n" + "\n".join(f"  {k['serial']}  {k['port']}" for k in kits))
        return kits[0]
    matches = [k for k in kits if sel.upper() == k["port"].upper() or k["serial"].upper().startswith(sel.upper())]
    if len(matches) > 1:
        sys.exit("Ambiguous kit. Supply a full serial or COM port.")
    if matches:
        return matches[0]
    sys.exit(f"No kit matches '{sel}'. Connected: " + ", ".join(f"{k['serial']}({k['port']})" for k in kits))


# --------------------------------------------------------------------------- board API
class BaudError(RuntimeError):
    """The link-speed handshake failed. .baud is the rate the link is on afterwards (None if the board is silent)."""

    def __init__(self, msg: str, baud: int | None):
        super().__init__(msg)
        self.baud = baud


class Board:
    """Talks to the e84-shell firmware. Every reply is one JSON line.

    The link always opens at 115200 (the firmware's boot rate). baud=R (or set_baud(R)) then switches both
    sides to R; close() switches back to 115200 so the next tool finds the board at the boot rate."""

    def __init__(self, kit: str | None = None, timeout: float = 1.0, baud: int | None = None):
        self.kit = pick_kit(kit)
        self.baud = BAUD_DEFAULT
        try:
            self.ser = serial.Serial(self.kit["port"], BAUD_DEFAULT, timeout=timeout)
        except serial.SerialException as e:
            if "denied" in str(e).lower() or "busy" in str(e).lower():
                sys.exit(f"{self.kit['port']} is in use by another program (dashboard tab, serial monitor, "
                         f"VS Code Serial Monitor or another e84 shell). Close it and retry.")
            raise
        try:   # on any failure below, release the COM port (Windows keeps it locked while the object lives)
            time.sleep(0.05)
            self.ser.reset_input_buffer()
            if self.cmd("echo 0", timeout=0.6) is None:
                # Silent at 115200: other firmware, or e84-shell left at a fast rate by a killed session.
                found = self._probe(BAUD_DEFAULT, FAST_BAUDS, since=time.time())
                if found is not None and found != BAUD_DEFAULT and (baud or BAUD_DEFAULT) != found:
                    try:
                        self.set_baud(BAUD_DEFAULT)
                    except BaudError:
                        pass
                if found is not None:
                    self.cmd("echo 0", timeout=0.6)
            if baud and int(baud) != self.baud:
                self.set_baud(int(baud))
        except BaseException:
            self.ser.close()
            raise

    def close(self):
        if getattr(self, "ser", None) is None or not self.ser.is_open:
            return
        if self.baud != BAUD_DEFAULT:
            try:
                self.set_baud(BAUD_DEFAULT)
            except BaudError:
                pass
        self.ser.close()

    # ---- link speed
    def _ping(self, timeout: float = 0.4) -> bool:
        self.ser.reset_input_buffer()
        self.ser.write(b"\nping\n")          # leading newline flushes any glitch byte into an empty line
        return self._wait(lambda d: "pong" in d, timeout) is not None

    def _probe(self, first: int, others, since: float, wait_first: bool = False) -> int | None:
        """Find the rate the board answers 'ping' at. wait_first: first wait out the firmware's 2 s revert
        (counted from `since`). If nothing answers, wait for the revert anyway and try 115200 once more.
        Sets ser.baudrate and self.baud; returns the rate found, or None."""
        old_timeout = self.ser.timeout
        self.ser.timeout = 0.1                # short readline() so each ping attempt stays short
        try:
            if wait_first:
                self.ser.baudrate = BAUD_DEFAULT
                time.sleep(max(0.0, since + BAUD_CONFIRM_S + 0.3 - time.time()))
            tried = []
            for r in [first] + list(others):
                if r in tried:
                    continue
                tried.append(r)
                self.ser.baudrate = r
                if self._ping():
                    self.baud = r
                    return r
            wait = since + BAUD_CONFIRM_S + 0.3 - time.time()
            if wait > 0:
                time.sleep(wait)
            self.ser.baudrate = BAUD_DEFAULT
            self.baud = BAUD_DEFAULT
            if self._ping(0.6):
                return BAUD_DEFAULT
            # Kick: NUL bytes at 115200 are framing errors at any fast rate; e84-shell >= 0.5.1 counts them
            # and falls back to 115200 by itself (link watchdog).
            self.ser.write(b"\0" * 32)
            self.ser.flush()
            time.sleep(0.3)
            return BAUD_DEFAULT if self._ping(0.6) else None
        finally:
            self.ser.timeout = old_timeout

    def set_baud(self, rate: int):
        """Switch the link to `rate` with the firmware's confirm-or-revert handshake. Returns the firmware's
        confirmation. Raises BaudError (link left at 115200 if possible) or ValueError (rate not supported)."""
        rate = int(rate)
        if rate not in BAUDS:
            raise ValueError(f"unsupported rate {rate}; use one of {', '.join(map(str, BAUDS))}")
        t0 = time.time()
        self.ser.reset_input_buffer()
        self.ser.write(f"\nbaud {rate}\n".encode())
        ack = self._wait(lambda d: d.get("cmd") == "baud" or d.get("ok") is False, 1.5)
        if ack is None:
            # Ack lost, or the board is silent: maybe it switched anyway. Find out where it is.
            found = self._probe(BAUD_DEFAULT, (rate,) + FAST_BAUDS, since=t0, wait_first=True)
            if found == rate:
                return {"ok": True, "cmd": "baud ok", "rate": rate, "recovered": True}
            raise BaudError(f"baud {rate}: no reply from the board" +
                            ("" if found else " (not answering at any rate; try: e84 reset)"), found)
        if ack.get("ok") is False:
            raise BaudError(f"baud {rate}: firmware said: {ack.get('err')} (e84-shell >= 0.5.0 needed: e84 flash-shell)",
                            self.baud)
        # The ack line arrived complete, so the firmware has drained TX and switched (microseconds later).
        self.ser.baudrate = rate
        time.sleep(0.01)
        self.ser.reset_input_buffer()
        self.ser.write(b"\nbaud ok\n")
        ok = self._wait(lambda d: d.get("cmd") == "baud ok", 1.0)
        if ok is not None and ok.get("rate") == rate:
            self.baud = rate
            return ok
        # Failed at the new rate: wait out the firmware's 2 s revert, then try `rate` FIRST (the firmware may
        # have committed with its confirmation lost; a 115200 ping would trip its link watchdog and knock it
        # back), then 115200, then the other fast rates. Fast-rate bytes are harmless to a board at 115200.
        found = self._probe(rate, (BAUD_DEFAULT,) + FAST_BAUDS, since=t0, wait_first=True)
        if found == rate:
            return {"ok": True, "cmd": "baud ok", "rate": rate, "recovered": True}
        if found is None:
            raise BaudError(f"baud {rate}: handshake failed and the board does not answer at any rate (try: e84 reset)", None)
        if found != BAUD_DEFAULT and rate != BAUD_DEFAULT:   # answers at yet another fast rate: back to 115200
            try:
                self.set_baud(BAUD_DEFAULT)
            except BaudError:
                pass
        raise BaudError(f"baud {rate}: no confirmation at {rate} (USB-UART bridge or cable can't do it?); "
                        f"link is back at {self.baud}", self.baud)

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def _readjson(self, deadline: float):
        """Next JSON line before `deadline`. Non-JSON junk (KitProg3 after programming, glitch bytes around a
        baud change, echo) is skipped, including junk glued in front of a JSON line."""
        while time.time() < deadline:
            line = self.ser.readline().decode(errors="replace").strip()
            i = line.find("{")
            if i < 0:
                continue
            try:
                d = json.loads(line[i:])
            except json.JSONDecodeError:
                continue
            if isinstance(d, dict):
                return d
        return None

    def _wait(self, pred, timeout: float):
        """First JSON line within `timeout` for which pred(d) is true (others are skipped)."""
        deadline = time.time() + timeout
        while True:
            d = self._readjson(deadline)
            if d is None or pred(d):
                return d

    def cmd(self, text: str, timeout: float = 1.5):
        text = text.strip()
        self.ser.write((text + "\n").encode())
        deadline = time.time() + timeout
        verb = text.split(maxsplit=1)[0] if text else ""
        while True:
            reply = self._readjson(deadline)
            if reply is None:
                return None
            # A freshly flashed board can finish processing the startup echo command late.
            if reply.get("cmd") == "echo" and verb != "echo":
                continue
            if "t" in reply and verb != "read":
                continue
            return reply

    # convenience wrappers
    def info(self):              return self.cmd("info")
    def led(self, n, v):         return self.cmd(f"led {n} {v}")
    def rgb(self, r, g, b):      return self.cmd(f"rgb {int(bool(r))} {int(bool(g))} {int(bool(b))}")
    def button(self):            return self.cmd("btn")["btn"]
    def read(self, what="all"):  return self.cmd(f"read {what}")
    def i2c_scan(self):          return self.cmd("i2cscan")["i2c"]
    def i2c_read(self, a, r, n): return self.cmd(f"i2cr {a:x} {r:x} {n}")["data"]

    def stream(self, hz=10, what="all"):
        """Generator of sensor dicts. Stops the stream when the generator is closed."""
        r = self.cmd(f"stream {hz} {what}")
        if r is not None and r.get("ok") is False:
            raise RuntimeError(r.get("err", "stream failed"))
        try:
            while True:
                d = self._wait(lambda msg: "t" in msg, 5)
                if d is None:
                    raise RuntimeError("No samples for 5 seconds. Check the cable and reconnect.")
                yield d
        finally:
            # stop and drain until the firmware acknowledges, so later cmd() replies line up
            self.ser.write(b"stream off\n")
            deadline = time.time() + 2
            while time.time() < deadline:
                d = self._readjson(deadline)
                if d is None or d.get("cmd") == "stream":
                    break


# --------------------------------------------------------------------------- tool helpers
def run(cmd, **kw):
    print("$", " ".join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], **kw).returncode


def openocd(kit_serial: str | None, commands: str, smif=True):
    args = [OPENOCD, "-s", OPENOCD_SCRIPTS]
    if smif:
        args += ["-c", "set SMIF_BANKS { 0 {addr 0x60000000 size 0x4000000} }"]
    if kit_serial:
        args += ["-c", f"adapter serial {kit_serial}"]
    args += ["-f", "interface/kitprog3.cfg", "-f", "target/infineon/pse84xgxs2.cfg", "-c", commands]
    return run(args)


def mtb_environment():
    temp = KIT_DIR / "logs" / "build-temp"
    temp.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=temp.as_posix())
    # The bundled Cygwin Git rejected the Windows job's injected config pairs.
    # This changes only the environment inherited by the ModusToolbox process.
    env.pop("GIT_CONFIG_COUNT", None)
    return env


def mtb_bash(script: str):
    return run([BASH, "-lc", script], env=mtb_environment())


def cyg(path: Path) -> str:
    p = str(path.absolute()).replace("\\", "/")
    return f"/cygdrive/{p[0].lower()}{p[2:]}"


# --------------------------------------------------------------------------- commands
def c_kits(a):
    kits = find_kits()
    if not kits:
        print("No kits found.")
        return
    fw = ""
    try:
        fw = subprocess.run([str(FWLOADER), "--device-list"], capture_output=True, text=True, timeout=30).stdout
    except Exception:
        pass
    for k in kits:
        ver = next((l.split("FW Version")[1].strip() for l in fw.splitlines() if k["serial"] in l and "FW Version" in l), "?")
        print(f"{k['serial']}  {k['port']:6}  KitProg3 FW {ver}")


def want_baud(a) -> int | None:
    """--baud R / E84_BAUD for the long-lived sessions; None means stay at the 115200 boot rate."""
    r = getattr(a, "baud", None) or os.environ.get("E84_BAUD")
    if not r:
        return None
    try:
        r = int(r)
    except ValueError:
        sys.exit(f"--baud/E84_BAUD: not a number: {r}")
    if r not in BAUDS:
        sys.exit(f"--baud {r}: not supported; use one of {', '.join(map(str, BAUDS))}")
    return None if r == BAUD_DEFAULT else r


def open_board(a) -> Board:
    """Board at 115200, then the --baud handshake. If the fast rate fails, warn and carry on at 115200."""
    b = Board(a.kit)
    r = want_baud(a)
    if r:
        try:
            ack = b.set_baud(r)
            print(f"[e84] link at {r} baud" + (" (recovered after a lost ack)" if ack.get("recovered") else ""),
                  file=sys.stderr)
        except BaudError as e:
            if e.baud is None:
                b.ser.close()
                sys.exit(f"[e84] {e}")
            print(f"[e84] {e}; continuing at {b.baud}", file=sys.stderr)
    return b


def c_cmd(a):
    with open_board(a) as b:
        r = b.cmd(a.text)
        if r is None:
            sys.exit("No reply. The board may be running other firmware, or stuck after a reset.\n"
                     "Try: e84 reset   (still nothing? e84 flash-shell)")
        print(json.dumps(r, indent=None))


def c_shell(a):
    b = None
    if want_baud(a):     # fast link: negotiate through Board (needs e84-shell); 115200 stays a plain terminal
        b = open_board(a)
        kit, ser = b.kit, b.ser
        ser.timeout = 0.1
    else:
        kit = pick_kit(a.kit)
        ser = serial.Serial(kit["port"], BAUD, timeout=0.1)
    print(f"Connected to {kit['serial']} on {kit['port']} at {ser.baudrate} baud. Type commands ('help'), Ctrl+C to quit.\n"
          "(Don't type 'baud <rate>' here, the terminal can't follow it: use 'e84 shell --baud R'.)")
    stop = threading.Event()

    def reader():
        while not stop.is_set():
            data = ser.read(4096)
            if data:
                sys.stdout.write(data.decode(errors="replace"))
                sys.stdout.flush()

    t = threading.Thread(target=reader, daemon=True)
    t.start()
    ser.write(b"echo 0\n")
    try:
        while True:
            line = input()
            ser.write((line + "\n").encode())
    except (KeyboardInterrupt, EOFError):
        pass
    finally:
        stop.set()
        ser.write(b"stream off\n")
        t.join(1.0)
        if b is not None:
            ser.timeout = 1.0
            b.close()        # back to 115200
        else:
            ser.close()


def c_monitor(a):
    kit = pick_kit(a.kit)
    with serial.Serial(kit["port"], BAUD, timeout=0.2) as ser:
        print(f"--- monitor {kit['port']} @ {BAUD} (Ctrl+C to quit) ---")
        try:
            while True:
                data = ser.read(4096)
                if data:
                    sys.stdout.write(data.decode(errors="replace"))
                    sys.stdout.flush()
        except KeyboardInterrupt:
            pass


def c_stream(a):
    f = open(a.csv, "w", newline="") if a.csv else None
    header = None
    with open_board(a) as b:
        try:
            for d in b.stream(a.hz, a.what):
                if f:
                    flat = {}
                    for k, v in d.items():
                        if isinstance(v, list):
                            for i, x in enumerate(v):
                                flat[f"{k}{'xyz'[i] if len(v) == 3 else i}"] = x
                        else:
                            flat[k] = v
                    if header is None:
                        header = list(flat)
                        f.write(",".join(header) + "\n")
                    f.write(",".join(str(flat.get(h, "")) for h in header) + "\n")
                print(json.dumps(d))
        except KeyboardInterrupt:
            pass
        except RuntimeError as e:   # firmware rejected the stream (e.g. unknown target)
            if f:
                f.close()
            sys.exit(f"stream: {e}")
    if f:
        f.close()
        print(f"saved {a.csv}")


def c_flash(a):
    target = Path(a.target)
    # an app name (like "e84-shell") means the app in the workspace, same as `e84 build` / `e84 code`
    if not target.exists() and not target.is_absolute() and (WORKSPACE / target).exists():
        target = WORKSPACE / target
    if not target.exists():
        sys.exit(f"{a.target} not found (give a .hex file or an app name in the workspace)")
    if target.is_dir():
        hexf = target / "build" / "app_combined.hex"
        if not hexf.exists():
            sys.exit(f"{hexf} not found. Build first: e84 build {target.name}")
    else:
        hexf = target
    kit = pick_kit(a.kit)
    hx = str(hexf.resolve()).replace("\\", "/")
    rc = openocd(kit["serial"], f"init; reset init; program {{{hx}}} verify; reset run; shutdown")
    sys.exit(rc)


def c_flash_shell(a):
    if not SHELL_HEX.exists():
        if not (WORKSPACE / "e84-shell" / "Makefile").is_file():
            sys.exit("e84-shell is not provisioned in this checkout. See the Dashboard section in tools/README.md.")
        print("Building e84-shell first...")
        if mtb_bash(f"cd {shlex.quote(cyg(WORKSPACE / 'e84-shell'))} && make build -j8 TOOLCHAIN=GCC_ARM"):
            sys.exit(1)
    a.target = str(SHELL_HEX)
    c_flash(a)


def c_build(a):
    app = app_dir(a.app)
    rc = mtb_bash(f"cd {shlex.quote(cyg(app))} && make build -j8 TOOLCHAIN={shlex.quote(a.toolchain)} CONFIG={shlex.quote(a.config)}")
    if rc == 0 and a.program:
        a.target = str(app)
        c_flash(a)
    sys.exit(rc)


def app_dir(name: str) -> Path:
    p = Path(name)
    app = (p if p.is_absolute() or (p / "Makefile").is_file() else WORKSPACE / p).resolve()
    if not app.is_relative_to(WORKSPACE.resolve()) or not (app / "Makefile").is_file():
        sys.exit(f"Choose a ModusToolbox app under {WORKSPACE}")
    if " " in str(app):
        sys.exit(f"ModusToolbox needs a path without spaces: {app}")
    return app


def vscode_workspace(app: Path) -> Path:
    """Generate the VS Code files (Build/Program/Debug tasks, Cortex-Debug launch configs) if missing."""
    ws = app / f"{app.name}.code-workspace"
    if not ws.exists():
        if mtb_bash(f"cd {shlex.quote(cyg(app))} && make vscode") != 0:
            sys.exit("make vscode failed (see the output above)")
    return ws


def c_new(a):
    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]*", a.name):
        sys.exit("Use letters, numbers, hyphens and underscores for an application name.")
    if (WORKSPACE / a.name).exists():
        sys.exit(f"Application already exists: {WORKSPACE / a.name}")
    if any(ch.isspace() for ch in str(WORKSPACE)):
        sys.exit(f"ModusToolbox needs a path without spaces: {WORKSPACE}")
    WORKSPACE.mkdir(exist_ok=True)
    rc = run([PROJECT_CREATOR, "--board-id", "KIT_PSE84_AI", "--app-id", a.example,
              "--user-app-name", a.name, "--target-dir", WORKSPACE], env=mtb_environment())
    if rc == 0:
        vscode_workspace(WORKSPACE / a.name)
        print(f"\nOpen it in VS Code:  e84 code {a.name}")
    sys.exit(rc)


def c_deps(a):
    app = app_dir(a.app)
    sys.exit(mtb_bash(f"cd {shlex.quote(cyg(app))} && make getlibs"))


def c_doctor(_):
    print(f"Python {sys.version.split()[0]} | pyserial {serial.VERSION}")
    print(f"Kit folder: {KIT_DIR}")
    missing = False
    for label, path in (("ModusToolbox shell", BASH), ("Project Creator", PROJECT_CREATOR),
                        ("OpenOCD", OPENOCD), ("KitProg updater", FWLOADER)):
        ok = path.is_file()
        print(f"{'OK' if ok else 'MISSING'}  {label}: {path}")
        missing |= not ok
    if any(ch.isspace() for ch in str(WORKSPACE)):
        print("MISSING  A workspace path without spaces is required for builds.")
        missing = True
    print("Optional VS Code launcher:", shutil.which("code") or "not found")
    kits = find_kits()
    print("Connected KitProg3:", ", ".join(f"{k['port']} ({k['serial']})" for k in kits) or "none")
    sys.exit(int(missing))


MPY_REPO = "Infineon/micropython-psoc-edge"
MPY_DIR = KIT_DIR / "firmware" / "micropython"
MPY_TESTED_VERSION = "v1.0.0"


def c_micropython(a):
    """Download a specific Infineon MicroPython release for the AI kit and flash it."""
    import urllib.error
    import urllib.request

    kit = pick_kit(a.kit)
    a.kit = kit["serial"]
    name = "mpy-psoc-edge_KIT_PSE84_AI.hex"
    dest = MPY_DIR / MPY_TESTED_VERSION / name
    url = f"https://github.com/{MPY_REPO}/releases/download/{MPY_TESTED_VERSION}/{name}"
    print(f"Downloading MicroPython {MPY_TESTED_VERSION} for KIT_PSE84_AI ...", flush=True)
    try:
        with urllib.request.urlopen(url, timeout=60) as response:
            image = response.read()
    except (urllib.error.URLError, TimeoutError) as error:
        sys.exit(f"Could not download the Infineon release: {error}. See {url}")
    if not image.startswith(b":"):
        sys.exit(f"Expected an Intel HEX image. See {url}")
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(image)
    print(f"Flashing {dest}")
    a.target = str(dest)
    try:
        c_flash(a)
    except SystemExit as e:
        if e.code:
            raise
    print(f"\nMicroPython REPL: open a serial terminal on {kit['port']} at 115200 8N1, or run "
          f"mpremote connect {kit['port']}. Close any existing monitor first.")


def c_code(a):
    """Open an app in VS Code with the Infineon ModusToolbox extension (Build / Program / Debug with F5)."""
    ws = vscode_workspace(app_dir(a.app))
    code = shutil.which("code") or shutil.which("code.cmd")
    if not code:
        sys.exit("VS Code 'code' command not found on PATH")
    sys.exit(subprocess.call([code, str(ws)]))


def c_examples(a):
    out = subprocess.run([str(PROJECT_CREATOR), "--list-apps", "KIT_PSE84_AI"], capture_output=True, text=True).stdout
    lines = out.split('supported by the BSP "KIT_PSE84_AI":')[-1].split()
    for l in lines:
        if not a.filter or a.filter.lower() in l.lower():
            print(l)


def c_reset(a):
    kit = pick_kit(a.kit)
    sys.exit(openocd(kit["serial"], "init; reset run; shutdown", smif=False))


def c_backup(a):
    sys.exit(run([shutil.which("pwsh") or "powershell", "-ExecutionPolicy", "Bypass", "-File", KIT_DIR / "backups" / "backup-oob.ps1", "-Serial", pick_kit(a.kit)["serial"], "-ProgrammingTools", PROGTOOLS]))


def c_restore(a):
    args = [shutil.which("pwsh") or "powershell", "-ExecutionPolicy", "Bypass", "-File", KIT_DIR / "backups" / "restore-oob.ps1", "-Serial", pick_kit(a.kit)["serial"], "-ProgrammingTools", PROGTOOLS, "-PythonExe", sys.executable]
    if a.check_only:
        args.append("-CheckOnly")
    if a.dir:
        args += ["-BackupDir", a.dir]
    sys.exit(run(args))


def c_dashboard(a):
    from dashboard_server import run_dashboard
    run_dashboard(a.port, find_kits, open_browser=not a.no_browser)


def main():
    ap = argparse.ArgumentParser(prog="e84", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest="c", required=True)

    baud_help = (f"link speed after connecting at 115200: {', '.join(map(str, FAST_BAUDS))} "
                 "(default 115200, or env E84_BAUD); needs e84-shell >= 0.5.0")
    ap.add_argument("--baud", type=int, default=None, help=baud_help)

    def add(name, fn, kit=True, baud=False, **kw):
        p = sp.add_parser(name, **kw)
        if kit:
            p.add_argument("-k", "--kit", help="serial prefix or COM port")
        if baud:   # SUPPRESS: "e84 --baud R stream" and "e84 stream --baud R" both work
            p.add_argument("--baud", type=int, default=argparse.SUPPRESS, help=baud_help)
        p.set_defaults(fn=fn)
        return p

    add("kits", c_kits, kit=False)
    add("doctor", c_doctor, kit=False, help="check Python and ModusToolbox tools")
    p = add("deps", c_deps, kit=False, help="fetch an application's tracked ModusToolbox dependencies"); p.add_argument("app")
    add("shell", c_shell, baud=True)
    add("monitor", c_monitor)
    p = add("cmd", c_cmd, baud=True); p.add_argument("text")
    p = add("stream", c_stream, baud=True,
            description="Live sensor stream. At 115200 a full 'all' sample tops out around 25-35 Hz; "
                        "use --baud 1000000 (or 2000000) for 'all' at 50-100 Hz.")
    p.add_argument("hz", nargs="?", type=int, default=10); p.add_argument("what", nargs="?", default="all"); p.add_argument("--csv")
    p = add("flash", c_flash); p.add_argument("target")
    add("flash-shell", c_flash_shell)
    p = add("build", c_build); p.add_argument("app"); p.add_argument("--program", action="store_true")
    p.add_argument("--toolchain", default="GCC_ARM"); p.add_argument("--config", default="Debug")
    p = add("new", c_new, kit=False); p.add_argument("example"); p.add_argument("name")
    p = add("examples", c_examples, kit=False); p.add_argument("filter", nargs="?")
    p = add("code", c_code, kit=False); p.add_argument("app")
    add("micropython", c_micropython)
    add("reset", c_reset)
    add("backup", c_backup)
    p = add("restore", c_restore); p.add_argument("--dir"); p.add_argument("--check-only", action="store_true")
    p = add("dashboard", c_dashboard, kit=False); p.add_argument("--port", type=int, default=8484); p.add_argument("--no-browser", action="store_true")

    a = ap.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
