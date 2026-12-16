# Host tools and dashboard

Open PowerShell at the repo root. Run the host setup in [the first lab](../docs/first-hour.md) once. Use `.\.venv\Scripts\python.exe tools/e84.py` from that folder. In the commands below, set `$kit` to the full serial from `kits`.

## Choose a tool

| Task | Command after `python tools/e84.py` |
|---|---|
| Check the host and see which board is connected | `doctor` and `kits` |
| Find official examples by keyword | `examples radar` |
| Create and build an app | `new EXAMPLE_ID APP`, then `build APP` |
| Restore missing library checkouts | `deps APP` |
| Open VS Code or view UART output | `code APP` or `monitor -k $kit` |
| Program a backed-up board | `flash APP -k $kit` or `flash PATH_TO_HEX -k $kit` |
| Download and flash the tested Infineon MicroPython release | `micropython -k $kit` |
| Save or verify a factory backup | `backup -k $kit` or `restore -k $kit --check-only` |
| Restore the matching backup | `restore -k $kit` after reading [recovery](../docs/debug-and-recover.md) |
| Run a local dashboard | `dashboard` |

`monitor` is read-only terminal output. To type into a REPL use a serial terminal with keyboard input. `shell` is for the lab's e84-shell protocol.

## Dashboard

Run `.\tools\dashboard.cmd` on Windows or `sh tools/dashboard.sh` on macOS and Linux. The server listens only on loopback. Use `--no-browser` to start it without opening a tab. Select your kit and the profile that matches its current firmware. The [dashboard guide](../docs/dashboard.md) covers the profiles, flash commands, controls and separate accessory labs.

## Lab shell commands

Use `.\.venv\Scripts\python.exe tools/e84.py cmd "<command>" -k $kit` for a single reply. Use `shell -k $kit` for an interactive prompt.

| Command | Reply or effect |
|---|---|
| `info`, `ping`, `help` | Firmware and sensor state, a link check, or command help |
| `workbench` | Acquisition status in the dashboard image (`0.6.0`) |
| `read all`, `read imu`, `read mag` | Read a JSON sensor packet |
| `led 1 1`, `led 1 0`, `rgb 1 0 0` | Control LEDs |
| `i2cscan` | List responding addresses on the shell's I²C bus |
| `radar on`, `radar`, `radar off` | Start acquisition, check status, or stop acquisition |
| `baud` | Inspect link speed and framing counters |
| `mag` and `mag cal start` / `mag cal stop` | Inspect magnetometer state or run RAM calibration. Compass axes still need a bench check. |

Use the host-side stream command for a capture:

```powershell
.\.venv\Scripts\python.exe tools/e84.py stream 20 imu --csv logs\motion.csv -k $kit
```

For Python, import `Board` from `tools/e84.py` by running from the `tools/` directory with `..\.venv\Scripts\python.exe`. Use `with Board("FULL_PROBE_SERIAL") as board:` to release the port when done. `board.info()` and `board.read("imu")` provide the same data as the CLI. The optional `tools/compare.py` records multiple simultaneously connected shell kits with one serial or port per kit argument. Polling is sequential.
