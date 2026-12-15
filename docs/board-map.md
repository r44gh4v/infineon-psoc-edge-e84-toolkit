# The E84 in Arduino and ESP32 terms

The setup is closer to ESP-IDF than the Arduino IDE. You choose a target, create an example, build it, then program it through the kit's onboard debugger. The [first lab](first-hour.md) proves the whole loop.

| If you know… | Here it is called… | What to do first |
|---|---|---|
| Board Manager or `idf.py set-target` | Board support package (BSP) | Choose `KIT_PSE84_AI` in Project Creator. It supplies pin definitions and board configuration. |
| Sketch or project | ModusToolbox application | Start from the official example. Edit `proj_cm33_ns/main.c` first. |
| Upload and serial monitor | KitProg3 via J1 | Run `e84 kits`, target the full serial, then open the monitor. |
| Pin configuration or `menuconfig` | Device Configurator | Inspect `design.modus` and the generated pin definitions. Use the board schematic before changing hardware connections. |
| Library Manager or a component manifest | Library Manager and `deps/*.mtb` | Run `e84 deps APP` after changing dependencies. Fetch for apps one at a time if they share `mtb_shared`. |
| USB programming UART | KitProg3 UART | J1 provides this. J2 is connected to the application MCU and can be used by a USB camera in the appropriate host example. |
| Debug logging | UART via `printf` | Start at 115200 8N1 in Hello World. The selected firmware decides the protocol and baud. |
| JTAG debugger | KitProg3 and Cortex-Debug | Start with [the generated VS Code launch](debug-and-recover.md). |

## Why does one example have three projects?

- `proj_cm33_s` starts the secure side of Cortex-M33 and configures protection.
- `proj_cm33_ns` runs most beginner application logic. This is where the Hello World blink lives.
- `proj_cm55` is the other processor project, used in many graphics, audio and inference examples.

The build combines the project images for programming. Keep the working boot and memory configuration from the example while learning application code. The MCU has an Ethos-U55 accelerator for supported models. Read the [official kit page](https://www.infineon.com/evaluation-board/kit-pse84-ai) and [Hello World example](https://github.com/Infineon/mtb-example-psoc-edge-hello-world) for target details.
