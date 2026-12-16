# First hour with the E84

**Goal:** make LED1 blink, see the Hello World message, change the blink timing, and rebuild. You only need a Windows PC, this kit, and a USB data cable. The first vendor download can take several minutes. No display, camera, cloud account for ML, or circuit wiring is needed for this exercise.

## 1. Connect the right port

Read the kit marking. These steps target **KIT_PSE84_AI**. Connect the PC to **J1**, marked KitProg3 on the board. It gives the PC the programmer, debugger and COM port. Leave J2 free for this exercise. If you later wire an external part, check the exact voltage and connector pinout in the [kit guide](https://www.infineon.com/evaluation-board/kit-pse84-ai#documents). Many signals on this kit use 1.8 V.

## 2. Set up the PC once

1. Use [Infineon's ModusToolbox installer](https://www.infineon.com/design-resources/development-tools/sdk/modustoolbox-software) to install Tools, Programming Tools with the KitProg3 driver, Arm GCC, and the Edge Protect Security Suite for this target. The tested combination is Tools 3.9, Programming Tools 2.0, Arm GCC 14.2.1 and Edge Protect 2.4.0. If prompted, sign in through the vendor installer.
2. Install Git and Python 3.11 or newer. In PowerShell, check `git --version` and `python --version`. VS Code and the Infineon ModusToolbox and Cortex-Debug extensions are useful for debugging. You can do this exercise in PowerShell.
3. Use the repository's **Code** button to clone it with Git. Keep the checkout on a normal local drive with no spaces in its path. Open PowerShell in the checkout root, where you see `README.md` and `tools/`, and run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\setup-host.ps1
.\.venv\Scripts\python.exe tools/e84.py doctor
.\.venv\Scripts\python.exe tools/e84.py kits
```

The first command installs the serial library into this project's `.venv`. `doctor` checks the vendor executables. `kits` shows the probe serial and COM port. If a tool is missing, install the corresponding vendor package. If installed elsewhere, set `E84_MTB_TOOLS` and `E84_PROGRAMMING_TOOLS` in the current terminal to the two package roots. If no kit appears, check J1, the cable and Windows Device Manager.

## 3. Keep a way back

Use the full KitProg3 serial printed by `kits`. Set `$kit` in the same PowerShell session for subsequent commands.

```powershell
$kit = 'PASTE_FULL_KITPROG3_SERIAL_HERE'
.\.venv\Scripts\python.exe tools/e84.py restore -k $kit --check-only
```

If a valid backup already exists, use it. If this board still has the factory firmware and its backup folder is missing, run the following, then confirm the check passes. If the shared kit already runs a different app, confirm with the person who last programmed it where its recovery image lives. Creating a new dump would save the current app under the factory-backup name.

```powershell
.\.venv\Scripts\python.exe tools/e84.py backup -k $kit
.\.venv\Scripts\python.exe tools/e84.py restore -k $kit --check-only
```

Keep the backup folder with this serial. The tools refuse to overwrite an existing folder. If the check fails, resolve it before flashing. See [debugging and recovery](debug-and-recover.md).

## 4. Make it blink

```powershell
.\.venv\Scripts\python.exe tools/e84.py new mtb-example-psoc-edge-hello-world 01-hello-world
.\.venv\Scripts\python.exe tools/e84.py build 01-hello-world
.\.venv\Scripts\python.exe tools/e84.py flash 01-hello-world -k $kit
.\.venv\Scripts\python.exe tools/e84.py monitor -k $kit
```

Skip `new` if `workspace/01-hello-world` already exists. Look for three successful subproject builds and `Verified OK` while flashing. In the monitor, press **SW2** to reset and look for `Hello World!`. LED1 should blink. Use Ctrl+C to exit the monitor.

In `workspace/01-hello-world/proj_cm33_ns/main.c`, find `BLINKY_LED_DELAY_MSEC`. Change it from `1000U` to `250U`, build and flash again, then verify that the LED toggles faster. Record the edit and what you observed. Your own app can start from a second copy of the same example.

If Project Creator was interrupted, use `.\.venv\Scripts\python.exe tools/e84.py deps 01-hello-world` and rebuild. If Windows says the port is in use, close the terminal or dashboard holding that same COM port. Use [Infineon's Hello World README](https://github.com/Infineon/mtb-example-psoc-edge-hello-world) for the stock program and BSP details.

## 5. Pick one feature

Follow [one feature lab](features.md). If you want to work in VS Code, run `.\.venv\Scripts\python.exe tools/e84.py code 01-hello-world` and follow the [debug walkthrough](debug-and-recover.md). Keep the first experiment small enough that you can explain what you changed and how you verified it.
