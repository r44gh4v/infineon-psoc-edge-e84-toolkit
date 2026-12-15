"""Compare live E84 sensor readings without changing the firmware.

From the kit folder: python tools/compare.py COM9 COM10 --seconds 20
Use two to seven distinct e84-shell boards. Ctrl+C stops early.
"""
import argparse
import csv
import math
import time
from contextlib import ExitStack
from datetime import datetime
from pathlib import Path

import e84


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kits", nargs="+", help="COM ports or KitProg serials")
    parser.add_argument("--seconds", type=int, default=20, choices=range(1, 3601), metavar="1..3600")
    args = parser.parse_args()
    if not 2 <= len(args.kits) <= 7:
        parser.error("select two to seven kits")
    serials = [e84.pick_kit(k)["serial"] for k in args.kits]
    if len(set(serials)) != len(serials):
        parser.error("each kit must appear only once")
    folder = Path(__file__).resolve().parents[1] / "logs"
    folder.mkdir(exist_ok=True)
    path = folder / datetime.now().strftime("compare-%Y%m%d-%H%M%S-%f.csv")
    with ExitStack() as stack:
        boards = [stack.enter_context(e84.Board(sn)) for sn in serials]
        for b in boards:
            if (b.info() or {}).get("fw") != "e84-shell":
                raise SystemExit(f"{b.kit['port']} needs e84-shell")
        out = stack.enter_context(path.open("x", newline="", encoding="utf-8"))
        rows = csv.writer(out)
        rows.writerow(["elapsed_s", "serial", "port", "board_ms", "temp_C", "rh_pct",
                       "pressure_hPa", "mic_dBFS", "rotation_deg_s"])
        print(f"Recording to {path}")
        print(" Time    Port      C     RH%       hPa   dBFS   deg/s")
        start = time.monotonic()
        for i in range(args.seconds * 2):
            time.sleep(max(0, start + i / 2 - time.monotonic()))
            if time.monotonic() - start >= args.seconds:
                break
            for b in boards:
                d = b.read("all") or {}
                port = b.kit["port"]
                if any(d.get(k) is None for k in ("t", "temp", "rh", "press_hpa", "mic_db", "gyr")):
                    raise SystemExit(f"{port} missing a sensor reading. Check e84 cmd info -k {port}")
                t = round(time.monotonic() - start, 3)
                values = [d["temp"], d["rh"], d["press_hpa"], max(d["mic_db"]), round(math.hypot(*d["gyr"]), 2)]
                rows.writerow([t, b.kit["serial"], port, d["t"], *values])
                print(f"{t:5.2f}  {port:>6} {values[0]:6.2f} {values[1]:6.1f} {values[2]:9.2f} {values[3]:6.1f} {values[4]:7.1f}")
            out.flush()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("Stopped. Recorded rows are saved.")
