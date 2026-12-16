# PSOC Edge E84 hands-on workshop

A shared starting point for people who know Arduino, ESP32, or a little embedded C or Python and are new to the Infineon **KIT_PSE84_AI**. Everyone can follow the same first lab, then choose their own project.

## Start with one success

**[Make the board blink and print Hello World →](docs/first-hour.md)**

The first lab takes you from a new Windows checkout to a running application. It covers which USB port to use, what to install, how to protect the factory image, and what a successful build and flash look like. Then you change one line of code and see the board respond.

## Where to go next

| What you need | Go here |
|---|---|
| Understand ModusToolbox and the three projects | [Arduino and ESP32 translation guide](docs/board-map.md) |
| Pick a sensor, radio, display, or camera experiment | [Feature labs and small projects](docs/features.md) |
| Try a sensor reading with less C setup | [MicroPython sensor lab](docs/micropython.md) |
| Use VS Code F5 or recover a shared kit | [Debugging and recovery](docs/debug-and-recover.md) |
| Plot sensors, control LEDs, or try Wi-Fi and Bluetooth from a browser | [Board dashboard](docs/dashboard.md) |
| Use the e84 CLI or troubleshoot the serial connection | [Host tool guide](tools/README.md) |
| Check which claims have bench evidence | [Verification record](docs/verification.md) |

## Working with an agent

Open the repo root in Codex. Ask to use [`$psoc-edge-e84`](.agents/skills/psoc-edge-e84/SKILL.md) for this kit. For a different board, module or component, use [`$hardware-bringup`](.agents/skills/hardware-bringup/SKILL.md). [AGENTS.md](AGENTS.md) explains the shared rules and points to the same walkthrough humans use.

Example request: “Use the E84 skill to identify my kit, walk me through the first lab, and show how you verified each step.”

## What's in the checkout

- `docs/` contains the walkthrough, feature labs, and evidence.
- `tools/` contains dashboard launchers for Windows, macOS, and Linux, plus host setup and serial tools.
- `backups/` contains the scripts to make and verify a per-kit recovery image.
- `workspace/` is populated by Infineon's Project Creator. `logs/` and `firmware/` are local output and download locations. Git carries the directory notes.

The first lab and feature examples fetch their vendor projects directly. Use the dashboard guide to build the integrated Workbench firmware locally on Windows. The browser also has profiles for Infineon's Wi-Fi Scan, BLE Find Me, radar gesture, and ML Profiler apps, plus an ordinary UART console. Factory dumps, vendor source trees and binaries, raw bench logs, and individual project plans stay outside the public repository.
