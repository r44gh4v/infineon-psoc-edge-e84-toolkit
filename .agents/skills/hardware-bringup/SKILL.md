---
name: hardware-bringup
description: Identify, set up, test, troubleshoot, and document a new embedded development board, sensor breakout, display, amplifier, radio module, or other electronics component. Use for first bring-up, unfamiliar vendor tools, minimal bench tests, and reusable human or agent handoffs. Use a board-specific skill when one exists.
---

# Bring up unfamiliar hardware

## Establish identity and electrical requirements

1. Capture the model and revision from markings, labels, board photos, firmware identity, or USB enumeration. Separate the development board from the MCU and any modules on it. If two revisions look alike, use a discriminating observation before choosing a pinout or image.
2. Prefer the vendor reference manual, schematic and example README. Record the exact document or release relevant to this unit. For a component, also identify the host board, supply and logic levels, ground, interface mode, address or chip select, reset and enable states. Resolve unknown power or level requirements before wiring.
3. Observe the present state first. Note which port can program the board, which is the application port, and what existing firmware or calibration would be overwritten. Save a usable recovery image or establish the vendor recovery route when relevant. Match writes to a unique target identity and preserve shared equipment state.

## Prove a small end-to-end example

- Use the vendor-supported setup for the exact hardware and the user's host OS. Record the SDK, BSP, toolchain and example versions. Keep per-project dependencies and generated files distinct from reusable sources.
- Define the first visible result before executing. For a board, a stock blink or UART example can prove enumeration, toolchain, programming and runtime. For a component, prefer a read-only identity or status register, then one bounded example operation. Use the simplest connection and one observable at a time.
- Verify each layer separately: detection, build, programming, boot, feature output. A successful compile, completed flash, or detected bus address is evidence for that layer. Measure real behavior before marking the feature verified.
- If something fails, capture the exact symptom and test one change at a time. Compare a stock example with the custom configuration. Record whether the debugger, reset or instrumentation changes the state. Stop repeated writes when the board identity or recovery path becomes unclear.

## Leave a worksheet the next person can run

- Put one quick-start path first with prerequisites, commands, expected outputs, and the first useful change. Follow it with optional labs, troubleshooting and sources.
- Mark **hardware verified**, **build only**, **vendor documented**, and **pending** separately. Record test duration, firmware or configuration, exact observable evidence, and the final state. Use the [bench record](references/bench-record.md) when handing off an unfamiliar setup.
- Document versions and assumptions close to the step they affect. Use repository-relative paths and placeholders for device identities. Verify the handoff from a clean checkout where feasible.
- Keep a shareable set of authored instructions and tools. Keep private traces, backups, credentials, generated dependencies, and vendor redistributions with unconfirmed terms out of the exported history.
