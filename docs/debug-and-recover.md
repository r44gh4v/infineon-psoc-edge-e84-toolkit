# Debug, recover, and return a shared kit

## Debug Hello World in VS Code

1. Build the app from [the first lab](first-hour.md). Close any other debug session and select the intended backed-up kit. Connect only that probe for the default IDE launch.
2. Open `.\.venv\Scripts\python.exe tools/e84.py code 01-hello-world`. In Run and Debug, choose **Multi-Core Debug (KitProg3_MiniProg4)** and press **F5**. The default launch can reprogram the board.
3. Expect a pause at secure CM33 `main`. Explore the stack or add a breakpoint in `proj_cm33_ns/main.c`. Resume when ready. Open a serial monitor to see the Hello World banner if the UART is free.
4. Use **Shift+F5** to end the debug session before running another flash or reset. If the GDB server quits on startup, check whether another window owns the same probe. A default OpenOCD acquisition can reset the board. Use a non-resetting attach when collecting the state of an existing stall.

## Return to an earlier firmware

Use the image associated with the kit and confirm which app should be left running. For a team-supplied shell image, use `e84 flash ABSOLUTE_PATH_TO_APPROVED_HEX -k SERIAL`. If you have the lab-local shell sources, `e84 flash-shell -k SERIAL` can build or reload them. The public checkout does not contain that application.

For the saved factory image, use the same full serial that was used to create the backup:

```powershell
.\.venv\Scripts\python.exe tools/e84.py restore -k $kit --check-only
.\.venv\Scripts\python.exe tools/e84.py restore -k $kit
```

The first command verifies sizes and SHA-256. The second writes the saved RRAM area and populated QSPI ranges and verifies the writes. The normal restore does not erase every unused range. Test the factory application's actual startup separately. A flash verification only proves the written ranges matched the saved image.

## When the board is silent

- Confirm J1 and the selected COM port with `e84 kits`. Use a known USB data cable.
- Confirm you are running the expected app and serial speed. `e84 cmd info` requires e84-shell. Use `e84 monitor` for normal text firmware.
- Close other clients on the port. Stop duplicate debug sessions before deciding the probe failed.
- If a reset is appropriate, use `.\.venv\Scripts\python.exe tools/e84.py reset -k $kit`. It resets the target. Use the documented image and the matching backup if recovery needs programming.

When handing off a kit, record its serial, running application, backup status and anything you changed. Keep per-kit data and raw logs outside the public repo.
