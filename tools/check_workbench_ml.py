"""Check the experimental CM55 regression while CM33 serves Workbench commands."""
import argparse
import sys
import tempfile
import time
from pathlib import Path

from e84 import Board, KIT_DIR, WORKSPACE, openocd, pick_kit, run


def ask(board, command):
    result = board.cmd(command, timeout=3)
    if not result or result.get("ok") is False:
        raise RuntimeError(f"{command}: {result}")
    return result


def test(board):
    end = time.monotonic() + 10
    while time.monotonic() < end:
        status = ask(board, "ml status")
        if status.get("state") == 1:
            break
        if status.get("state") == 5:
            raise RuntimeError(f"CM55 startup failed: {status}")
        time.sleep(0.1)
    else:
        raise RuntimeError(f"CM55 did not become ready: {status}")

    ask(board, "radar on")
    try:
        time.sleep(1.5)
        first = ask(board, "radar")["frames"]
        for run in (1, 2):
            ask(board, "ml run")
            end = time.monotonic() + 15
            while time.monotonic() < end:
                axes = ask(board, "read imu")
                if not axes.get("acc"):
                    raise RuntimeError("CM33 stopped serving motion readings during the CM55 run.")
                status = ask(board, "ml status")
                if status.get("state") == 5:
                    raise RuntimeError(f"Regression failed: {status}")
                if status.get("state") == 4:
                    if (status["correct"], status["count"]) != (100, 100):
                        raise RuntimeError(f"Unexpected regression result: {status}")
                    print(f"Run {run}: CM55 regression passed 100/100. CM33 motion data available.", flush=True)
                    break
                time.sleep(0.05)
            else:
                raise RuntimeError(f"Regression timed out: {status}")
        last = ask(board, "radar")
        if not last.get("live") or last["frames"] <= first:
            raise RuntimeError(f"Radar stopped during ML: {last}")
        print(f"CM33 radar advanced from {first} to {last['frames']} frames.", flush=True)
    finally:
        ask(board, "radar off")


def verification_blocks(image):
    """Return each contiguous image range in chunks that fit the probe verifier."""
    bank = 0
    blocks = []
    for line in image.read_text(encoding="ascii").splitlines():
        record = bytes.fromhex(line.removeprefix(":"))
        if len(record) < 5 or len(record) != record[0] + 5 or sum(record) % 256:
            raise ValueError("Malformed Intel HEX record.")
        kind = record[3]
        if kind == 4:
            if record[0] != 2:
                raise ValueError("Invalid Intel HEX extended address.")
            bank = int.from_bytes(record[4:-1], "big") << 16
        elif kind == 0:
            address = bank + int.from_bytes(record[1:3], "big")
            data = record[4:-1]
            if blocks and blocks[-1][0] + len(blocks[-1][1]) == address and len(blocks[-1][1]) + len(data) <= 65536:
                blocks[-1][1].extend(data)
            else:
                blocks.append((address, bytearray(data)))
        elif kind not in (1, 5):
            raise ValueError(f"Unsupported Intel HEX record type {kind}.")
    if not blocks:
        raise ValueError("The experimental image contains no data.")
    return blocks


def flash_and_test(kit):
    serial = pick_kit(kit)["serial"]
    image = WORKSPACE / "e84-workbench-ml/build/app_combined.hex"
    baseline = WORKSPACE / "e84-workbench/build/app_combined.hex"
    if not image.is_file() or not baseline.is_file():
        raise RuntimeError("Build both the experimental and standard Workbench images first.")
    blocks = verification_blocks(image)
    e84 = KIT_DIR / "tools/e84.py"
    if run([sys.executable, e84, "restore", "-k", serial, "--check-only"]):
        raise RuntimeError("The kit's factory backup could not be verified.")
    logs = KIT_DIR / "logs"
    logs.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="workbench-ml-", dir=logs) as scratch:
        folder = Path(scratch)
        commands = ["init", "reset init", f"flash write_image erase {{{image.as_posix()}}}"]
        for address, data in blocks:
            filename = folder / f"{address:08x}.bin"
            filename.write_bytes(data)
            commands.append(f"verify_image {{{filename.as_posix()}}} 0x{address:08x} bin")
        commands += ["reset run", "shutdown"]
        script = folder / "verify.tcl"
        script.write_text("\n".join(commands) + "\n", encoding="ascii")
        try:
            if openocd(serial, f"source {{{script.as_posix()}}}"):
                raise RuntimeError("Programming or per-range verification failed.")
            with Board(serial) as board:
                test(board)
        finally:
            if run([sys.executable, e84, "flash", baseline, "-k", serial]):
                raise RuntimeError("Standard Workbench restoration failed.")
            with Board(serial) as board:
                restored = ask(board, "info")
                if restored.get("ver") != "0.6.2-dev":
                    raise RuntimeError(f"Unexpected firmware after restoration: {restored}")
                print("Standard Workbench restored and responding.", flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("-k", "--kit", required=True)
    p.add_argument("--flash-test", action="store_true",
                   help="Program the experiment, run the checks, and restore standard Workbench.")
    args = p.parse_args()
    try:
        if args.flash_test:
            flash_and_test(args.kit)
        else:
            with Board(args.kit) as board:
                test(board)
    except (OSError, RuntimeError, ValueError) as exc:
        p.exit(1, f"{exc}\n")
