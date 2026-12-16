---
name: psoc-edge-e84
description: Bring up, program, debug, and bench-test the Infineon KIT_PSE84_AI PSOC Edge E84 AI kit with ModusToolbox and KitProg3. Use for its USB camera variant, e84-shell sensor protocol, serial dashboard, Wi-Fi and BLE demos, or its per-board factory recovery. Other PSOC Edge kits need their own board configuration.
---

# Work with KIT_PSE84_AI

Use the project containing `tools/e84.py` and `docs/first-hour.md` as the working directory. Read the [first lab](../../../docs/first-hour.md) for a new checkout, the [host tool guide](../../../tools/README.md) for serial and dashboard commands, and the [feature index](../../../docs/features.md) for the next experiment. If the skill was copied out of the repo, locate the kit workspace before assuming a tool or generated app exists.

## Choose the right path

- **A fresh Windows host.** Install ModusToolbox Tools, Programming Tools and Arm GCC, then run `tools/setup-host.ps1` in PowerShell. Use `.\.venv\Scripts\python.exe tools/e84.py doctor` and `.\.venv\Scripts\python.exe tools/e84.py kits`. The repo carries the host tools. Use Infineon's Project Creator to fetch its applications locally.
- **Identify or program a board.** J1 is KitProg3, which provides programming, debugging and the UART. J2 is the MCU USB port used by the USB camera in host mode. Identify the full serial first. Verify the per-serial factory backup before programming a new kit. Keep the UART terminal and dashboard disconnected from the selected port during commands.
- **Build an example.** Use `e84 new <example-id> <name>` and `e84 build <name>`. Use `e84 deps <name>` after changing dependency files. Run dependency jobs serially because apps share the vendor checkouts. Create apps on a path without spaces. Use the official `KIT_PSE84_AI` board ID and retain the three subprojects.
- **Use the dashboard.** Read the [dashboard guide](../../../docs/dashboard.md). Use `e84 cmd info -k <serial>` for the lab shell and `workbench` for the dashboard image. Match the profile to the running app. Wi-Fi Scan, BLE Find Me, radar gestures and ML Profiler use separately flashed Infineon apps. Use Other labs / UART for other applications. Start at 115200, select the exact COM port, and disconnect before opening it elsewhere.
- **Diagnose a firmware stall.** Default OpenOCD acquisition can reset the chip. For a snapshot that preserves the failure, pass `set ENABLE_ACQUIRE 0` before the target config and resume after reading. Keep stock-demo results separate from the shell's different acquisition path.

For firmware experiments, record the kit serial locally, firmware, exact command, observed result and final boot state. Restore the agreed image following temporary tests. Use the [verification record](../../../docs/verification.md) to distinguish hardware, build-only and proposed capabilities.
