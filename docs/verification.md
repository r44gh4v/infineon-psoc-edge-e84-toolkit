# What has been verified

These are bench results for KIT_PSE84_AI on Windows, using the USB-camera variant of the board. Use the [first lab](first-hour.md) to verify your own kit and tool versions.

| Check | Result | Scope |
|---|---|---|
| Workshop tools and clean checkout | Project-local Python environment installed pyserial 3.5. Project Creator fetched Hello World. All three targets built and the combined image matched the original bench build byte for byte in that run. | Tested on one Windows host. Vendor manifests and tool releases can change. |
| Programming and IDE debug | Hello World programmed and printed over UART. VS Code stopped at secure CM33 main with CM55 attached. Resume through the live OpenOCD instance produced the UART banner. | One active session on the probe. |
| Backup and recovery | Three saved image sets passed size and SHA-256 checks. A restore exercise verified the written RRAM and populated QSPI ranges, then the lab shell was restored. | A factory menu was observed in an earlier restore on a different kit. A verified write is not a boot test. |
| MicroPython | The pinned download and flash path was replayed from the current launcher. The REPL sensor lab found the SHT40 at 0x44 and returned 43.66 °C on the powered board. Earlier runs verified Wi-Fi scanning and a 320-byte PDM capture. | Interface checks. The temperature reading is not an ambient calibration. |
| Dashboard | With the lab sensor shell, a browser received streams at 115200, 1M and 2M, got LED acknowledgements and released the port on disconnect. | A board running another app needs its own serial console. |
| Wi-Fi and BLE | The stock Wi-Fi example reported 11 distinct access points and began another scan. The stock BLE example advertised and acknowledged alert-level writes of 1 and 0. | Association, local IP traffic and concurrent radio operation were not tested. |
| Radar | The stock CM55 gesture example produced 421 inference outputs over 65 seconds. A controlled shell test produced 499 frames in 50 seconds with the bounded reader. Substituting the vendor FIFO call in the same shell caused a stall with the RX overflow flag set. | Different radar paths and presets. These measurements do not establish gesture accuracy or a failure in the stock gesture example. |
| Compass, vision, display and audio output | Compass orientation, the supplied USB camera path, DSI display and speaker output remain separate validation tasks. | Treat examples and wiring guides as starting points. |

## Add evidence another builder can use

Record the exact board revision, SDK and example revision, wiring or accessories, command, expected result, observed result and final firmware state. Use a brief excerpt or a sanitized result in shared material. Keep serials, raw console captures, factory images and credentials in the local bench records. If a result was observed only once, record the duration and conditions rather than generalizing.

The local workspace keeps development logs under `logs/`. The public repository contains the human instructions, host tooling, reusable skills and summarized bench evidence.
