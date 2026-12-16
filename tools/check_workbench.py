"""Check Workbench sensors and optional radios on one kit without flashing."""
import argparse
import time

from e84 import Board


def reply(board, command, timeout=4):
    data = board.cmd(command, timeout=timeout)
    if data is None or data.get("ok") is False:
        raise RuntimeError(f"{command}: {data or 'no reply'}")
    return data


def wait_for(board, command, predicate, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        data = reply(board, command)
        if predicate(data):
            return data
        time.sleep(0.15)
    raise RuntimeError(f"{command}: timed out")


def check(kit, radios):
    with Board(kit) as board:
        info = reply(board, "info")
        expected = {"bmi270", "sht40", "dps368", "mic", "bmm350"}
        missing = {name for name in expected if info.get("sensors", {}).get(name) is not True}
        if info.get("ver") != "0.6.2-dev" or missing:
            raise RuntimeError(f"Expected Workbench 0.6.2-dev with sensors ready. Missing: {sorted(missing)}")
        print("PASS Workbench 0.6.2-dev and sensor detection", flush=True)
        reply(board, "stream off")
        sample = reply(board, "read all")
        if not all(sample.get(k) is not None for k in ("acc", "temp", "press_hpa", "mic_db", "mag")):
            raise RuntimeError("One or more sensor readings are missing.")
        print("PASS live motion, climate, pressure, audio and compass readings", flush=True)
        reply(board, "radar on")
        try:
            radar = wait_for(board, "radar", lambda d: d.get("live") and d.get("frames", 0) >= 12, 8)
            print(f"PASS radar frames ({radar['frames']})", flush=True)
            if radios:
                reply(board, "ble on")
                wait_for(board, "ble", lambda d: d.get("ready") is True, 10)
                reply(board, "wifi scan")
                count = 0
                deadline = time.monotonic() + 30
                while time.monotonic() < deadline:
                    result = reply(board, "wifi next")
                    if result.get("cmd") == "wifi next":
                        count += 1
                    elif not result.get("busy") and not result.get("queued"):
                        if result.get("result") or result.get("dropped"):
                            raise RuntimeError(f"Wi-Fi scan did not complete cleanly: {result}")
                        break
                    else:
                        time.sleep(0.15)
                else:
                    raise RuntimeError("Wi-Fi scan timed out.")
                final = reply(board, "radar")
                if not final.get("live") or final["frames"] <= radar["frames"]:
                    raise RuntimeError("Radar stopped advancing during the radio checks.")
                for field in ("spi_overflows", "spi_timeouts", "stalls"):
                    if final.get(field) != radar.get(field):
                        raise RuntimeError(f"Radar counter changed during radio checks: {field}")
                print(f"PASS BLE ready, Wi-Fi scan complete ({count} access points), radar still advancing",
                      flush=True)
        finally:
            reply(board, "radar off")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-k", "--kit", required=True)
    parser.add_argument("--radios", action="store_true",
                        help="Scan nearby Wi-Fi and start local Find Me advertising until board reboot.")
    args = parser.parse_args()
    try:
        check(args.kit, args.radios)
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"FAIL {error}\n")
