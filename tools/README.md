# Host tools and dashboard

Open PowerShell at the repo root. Run the host setup in [the first lab](../docs/first-hour.md) once. Use `.\tools\e84.cmd` from that folder. In the commands below, set `$kit` to the full serial from `kits`.

## Choose a tool

| Task | Command after `e84.cmd` |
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

The dashboard needs the lab sensor shell on the target. Run `.\tools\e84.cmd cmd info -k $kit`. An appropriate reply contains `"fw":"e84-shell"`. A fresh stock board can do the Hello World and MicroPython labs without the sensor shell.

1. Close clients that hold this COM port. Run `.\tools\e84.cmd dashboard` from the checkout. Open the printed loopback URL if the browser does not open automatically.
2. In **Board**, select the COM port using the serial suffix. Click **Connect** and leave **Link** at **115200**. Move the board and check that the IMU chart changes. Try LED1 and check its acknowledgement in the console.
3. Click **Disconnect** before using that COM port elsewhere. Stop the launcher with Ctrl+C.

If the board is missing, use **Refresh ports** after checking J1 and `kits`. If the dashboard server port is already taken, run `dashboard --port 8485`. Use `--no-browser` to start the server without opening a tab. The **Browser serial picker** option uses Web Serial in Chrome/Edge. The launcher COM picker is the regular path.

The server listens only on loopback. Each board should have one active serial client. The Link selector supports 115200, 1M and 2M on the tested shell. Use the launcher to negotiate a change and verify the actual sample rate. A 115200 link limits the full sensor stream before the small IMU-only stream. The dashboard resets high baud on a normal disconnect.

## Lab shell commands

Use `.\tools\e84.cmd cmd "<command>" -k $kit` for a single reply. Use `shell -k $kit` for an interactive prompt.

| Command | Reply or effect |
|---|---|
| `info`, `ping`, `help` | Firmware and sensor state, a link check, or command help |
| `read all`, `read imu`, `read mag` | Read a JSON sensor packet |
| `led 1 1`, `led 1 0`, `rgb 1 0 0` | Control LEDs |
| `i2cscan` | List responding addresses on the shell's I²C bus |
| `radar on`, `radar`, `radar off` | Start acquisition, check status, or stop acquisition |
| `baud` | Inspect link speed and framing counters |
| `mag` and `mag cal start` / `mag cal stop` | Inspect magnetometer state or run RAM calibration. Compass axes still need a bench check. |

Use the host-side stream command for a capture:

```powershell
.\tools\e84.cmd stream 20 imu --csv logs\motion.csv -k $kit
```

For Python, import `Board` from `tools/e84.py` by running from the `tools/` directory with `..\.venv\Scripts\python.exe`. Use `with Board("FULL_PROBE_SERIAL") as board:` to release the port when done. `board.info()` and `board.read("imu")` provide the same data as the CLI. The optional `tools/compare.py` records multiple simultaneously connected shell kits with one serial or port per kit argument. Polling is sequential.
