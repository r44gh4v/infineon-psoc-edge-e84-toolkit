# What has been verified

These are bench results for KIT_PSE84_AI on Windows, using the USB-camera variant of the board. Use the [first lab](first-hour.md) to verify your own kit and tool versions.

| Check | Result | Scope |
|---|---|---|
| Workshop tools and clean checkout | Project-local Python environment installed pyserial 3.5. Project Creator fetched Hello World. All three targets built and the combined image matched the original bench build byte for byte in that run. | Tested on one Windows host. Vendor manifests and tool releases can change. |
| Programming and IDE debug | Hello World programmed and printed over UART. VS Code stopped at secure CM33 main with CM55 attached. Resume through the live OpenOCD instance produced the UART banner. | One active session on the probe. |
| Backup and recovery | Three saved image sets passed size and SHA-256 checks. A restore exercise verified the written RRAM and populated QSPI ranges, then the lab shell was restored. | A factory menu was observed in an earlier restore on a different kit. A verified write is not a boot test. |
| MicroPython | The pinned download and flash path was replayed from the current launcher. The REPL sensor lab found the SHT40 at 0x44 and returned 43.66 °C on the powered board. Earlier runs verified Wi-Fi scanning and a 320-byte PDM capture. | Interface checks. The temperature reading is not an ambient calibration. |
| Sensor dashboard | `e84-dashboard` 0.6.0 programmed and verified. Chrome received motion, environment, microphone and magnetometer telemetry. It read the BMI270 chip ID, controlled the LEDs and radar, buffered samples, paused and took a single reading, and streamed at 115200, 1M and 2M. The raw UART profile also sent a command and displayed the reply. | One kit, Windows loopback COM transport. Bearings still need a physical reference check. |
| Wi-Fi and BLE | The stock Wi-Fi example reported 11 distinct access points in a dedicated bench check and populated the dashboard table. Chrome connected to the stock BLE Find Me demo via Web Bluetooth. UART confirmed both the mild-alert and clear writes. | Separate firmware images. Association, local IP traffic and simultaneous radio operation remain separate tests. |
| Radar | The stock CM55 gesture example produced 421 inference outputs over 65 seconds. Its dashboard profile displayed labels, scores and 87 new outputs over 15 seconds. A controlled shell test produced 499 frames in 50 seconds with the bounded reader. Substituting the vendor FIFO call into that shell caused a stall with the RX overflow flag set. | Different radar paths and presets. Gesture accuracy and failure of the stock example require separate evidence. |
| ML profiler | The CM55 + Ethos-U55 local example passed all 100 supplied regression inputs. The dashboard extracted average CPU and NPU times of 219.86 µs and 457.58 µs from the reported cycles and clocks. | One supplied model in Debug. Use your own model and inputs to measure application performance. |
| Display and audio output | The [dashboard guide](dashboard.md) points to Infineon's DSI display, USB audio and physical speaker examples. | The physical panel and speaker remain separate validation tasks. |

## Integrated Workbench and dashboard switching

| Check | Result | Scope |
|---|---|---|
| Workbench source assembly | The public build recipe assembled a new application from local Project Creator examples and downloaded, pinned Bosch sources. All three projects built. The combined image matched the previously verified Workbench 0.6.2-dev image byte for byte. | Windows with ModusToolbox 3.9. The test reused locally cached Infineon examples and libraries. |
| Browser programming | The dashboard programmed and verified all four local images on COM9. Workbench 0.6.2-dev was restored and streamed at 10 samples/s. | One kit with a verified factory backup and local firmware builds. |
| Integrated Workbench radios | Two dashboard scans returned five and four access points. Find Me advertising and a BLE Immediate Alert write were observed on the same Workbench build. | Wi-Fi association and IP traffic remain separate tests. |
| Workbench plus CM55 regression | One experimental image ran Workbench motion and radar alongside two CM55 local regression passes. Each scored 100/100. Standard Workbench was restored afterward. | Camera and radar gestures still run in their separate firmware. See [the multicore experiment](workbench-multicore.md). |
| Firmware routing | Workbench reported its version. Radar and ML switched views after distinctive UART output. The dashboard reused the verified flash record for the camera. | An externally flashed camera image can require manual selection. |
| Native USB camera and Face ID | The Web Serial picker opened COM9. The viewer counted 1,226 frames and six CRC errors, reported enrollment complete, and counted one known face. | One camera and one consenting participant. A legacy viewer checksum fix is served by the dashboard. No accuracy or calibration claim follows from this check. |

## Tabbed dashboard browser checks

With the board disconnected, Chrome rendered the offline ECharts package, the sensor tabs, the radar waterfall, distance rings, peak paths, and raw radar profiles. The browser check also exercised keyboard tab navigation, narrow screen layout, JSONL capture loading, invalid or missing readings, and zero values. Wi-Fi, BLE, gesture and profiler plots used representative firmware lines. The USB media test used a generated video stream and a generated audio input. These checks establish rendering and parsing behavior. The hardware results above refer to earlier bench runs.

## Add evidence another builder can use

Record the exact board revision, SDK and example revision, wiring or accessories, command, expected result, observed result and final firmware state. Use a brief excerpt or a sanitized result in shared material. Keep serials, raw console captures, factory images and credentials in the local bench records. If a result was observed only once, record the duration and conditions rather than generalizing.

The local workspace keeps development logs under `logs/`. The public repository contains the human instructions, host tooling, reusable skills and summarized bench evidence.
