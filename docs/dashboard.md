# Board dashboard

Use the dashboard after [Hello World](first-hour.md). The browser runs on your computer and talks to the kit over J1. Select the profile for the app already running on the kit. Programming happens through KitProg3 and the CLI.

## Start the dashboard

1. Plug the kit into **J1** and run `.\tools\e84.cmd kits` from the repo root. Note the COM port and full probe serial. Close the serial monitor and any active debugger for this kit.
2. Run `.\tools\e84.cmd dashboard`. Open the printed local URL if a tab does not open. Select the firmware profile and the board by its COM port and serial suffix.
3. Connect at **115200**. In **Sensor dashboard**, move the board and look for changes in the accelerometer. In **Wi-Fi Scan** or **BLE Find Me**, look for their startup or activity messages. Press the kit's reset button SW2 if you missed startup.
4. Click **Disconnect** when finished. Stop the server with Ctrl+C in its terminal. One client can own a COM port at a time. When testing multiple kits, use a different port for each session and label them by their serials.

If no port appears, check J1, run `kits`, and click **Refresh ports**. Use `dashboard --port 8485` if the default port is busy. The board selector uses the local launcher. The **Browser serial picker** is an alternative in Chrome or Edge. Web Bluetooth also needs a supported browser and an enabled Bluetooth adapter.

## Sensor dashboard firmware

The lab-provisioned sensor image is `e84-shell 0.6.0`. Older e84-shell images with the same sensor commands work too. The new image adds `workbench` for acquisition status. The lab source lives at `workspace/e84-dashboard`, separate from the baseline `workspace/e84-shell`. The public checkout includes the browser and host tools. To use the full sensor profile, start with a lab-provisioned kit or obtain the lab firmware separately. The stock apps below are available directly through Infineon's Project Creator.

With the lab source available locally, use the full probe serial from `kits` and verify that it has a factory backup before programming.

```powershell
$kit = 'FULL_PROBE_SERIAL'
.\tools\e84.cmd restore -k $kit --check-only
.\tools\e84.cmd build e84-dashboard
.\tools\e84.cmd flash e84-dashboard -k $kit
.\tools\e84.cmd cmd workbench -k $kit
.\tools\e84.cmd dashboard
```

If the backup is missing, follow the [backup guidance](debug-and-recover.md) before flashing. A fresh boot of the sensor image reports protocol `1`, zero stream period, and radar disabled.

| Try this | What the dashboard shows or changes |
|---|---|
| Tilt or spin the kit | BMI270 acceleration in m/s² and rotation rate in °/s, with live plots. |
| Check the environment | SHT40 temperature and humidity, DPS368 pressure and pressure-derived altitude. The temperature follows the powered board and the altitude is an estimate. |
| Rotate the kit through different orientations | BMM350 field vector, magnitude, sensor temperature and experimental heading. Start calibration, rotate about all axes, and finish. The calibration is held in RAM. Heading alignment still needs a physical reference check. |
| Clap, speak or whistle | Both PDM microphone levels and peak level in dBFS. The zero-crossing number is a rough pitch estimate. These are features computed from audio, with no raw audio in the dashboard capture. |
| Start radar and move a hand through its field of view | Frame status, motion presence, estimated range and range bins. You can set threshold and hold time. This is the presence preset. Gesture classification is a separate example. Stop radar when finished. |
| Try the button and LEDs | Watch SW1 change state. Toggle the two user LEDs or choose one of the eight RGB combinations. |
| Inspect the sensor bus | **Scan I²C** should find `0x18`, `0x44`, `0x68`, `0x77` on the stock bus. With address `68`, register `00` and `1` byte, **Read register** should return `24` (hex BMI270 chip ID). The BMM350 is on I3C and has its own status. |
| Capture a short session | Choose a stream group and rate. Use **Pause stream** or **Sample once**. The other plots hold their last values when you choose a narrower group. **Start recording** buffers up to 12,000 selected samples, then **Export JSONL** saves them with host timestamps. |
| Tune throughput | Start at 10 Hz and 115200 baud. Try 1,000,000 or 2,000,000 baud for a faster full stream. Read the actual measured samples/s in the header. A normal disconnect returns the link to 115200. |

The lower console exposes the firmware's text commands. Try `help`, `info`, `workbench` or `read imu`. If the board stops responding after a firmware or link change, disconnect, press SW2 and reopen at 115200. For recovery or capture from an agent, see [host tools](../tools/README.md) and [debugging](debug-and-recover.md).

## Stock Wi-Fi and Bluetooth labs

Disconnect the dashboard and switch apps using the same backed-up serial. Create each app only once. In the lab workspace the apps are already saved as `20-wifi-scan` and `21-ble-findme`.

```powershell
.\tools\e84.cmd new mtb-example-psoc-edge-wifi-scan 20-wifi-scan
.\tools\e84.cmd build 20-wifi-scan
.\tools\e84.cmd flash 20-wifi-scan -k $kit
```

Select **Wi-Fi Scan** and connect. The board scans on its own. The table shows the observed SSID, RSSI, channel, BSSID and security. Press SW1 to try the example's filter cycle. The dashboard displays scan results and leaves joining a network to a different application. Keep nearby network details local when sharing captures. [Infineon Wi-Fi Scan example](https://github.com/Infineon/mtb-example-psoc-edge-wifi-scan)

```powershell
.\tools\e84.cmd new mtb-example-psoc-edge-btstack-findme 21-ble-findme
.\tools\e84.cmd build 21-ble-findme
.\tools\e84.cmd flash 21-ble-findme -k $kit
```

Select **BLE Find Me** and connect serial. **Connect Bluetooth** opens the browser chooser. Select your kit's **Find Me Target**. If more than one demo is advertising nearby, use one at a time or identify the target by the address in UART with a BLE client. Try **Mild alert**, look for `Alert Level = 1` in UART, then click **Clear alert** and look for `Alert Level = 0`. If browser Bluetooth is unavailable, a BLE client can write one byte without response to Alert Level (`0x2A06`) in Immediate Alert (`0x1802`). [Infineon BLE Find Me example](https://github.com/Infineon/mtb-example-psoc-edge-btstack-findme)

Flash `e84-dashboard` to return to the sensor dashboard or `flash-shell` to return to the locally built baseline e84-shell.

## Radar gesture classifier

The sensor image's Radar card uses the presence preset. To view gesture labels and model scores from Infineon's CM55 example, disconnect and switch to this app. Run `new` only once. The lab already has a copy called `10-radar-example`.

```powershell
.\tools\e84.cmd new mtb-example-psoc-edge-ml-deepcraft-deploy-radar 10-radar-example
.\tools\e84.cmd build 10-radar-example
.\tools\e84.cmd flash 10-radar-example -k $kit
```

Select **Radar gestures** at 115200. Look for class scores and a changing output count before testing push and circle at the position shown in the example README. The view reports the model's own scores. Use repeated gestures and idle runs to measure recognition accuracy. [Infineon DEEPCRAFT Deploy Radar](https://github.com/Infineon/mtb-example-psoc-edge-ml-deepcraft-deploy-radar)

## NPU profiler

Create `mtb-example-psoc-edge-ml-profiler` as `22-ml-profiler`. Set `ML_PROFILER_CPU=cm55` and `ML_VALIDATION_SOURCE=local` in that app's `common.mk`. Build and flash with the same `build` and `flash -k $kit` commands used for the radio labs. Select **ML profiler**, connect and press SW2. The example runs its supplied regression data and reports CPU and NPU cycles, clocks and the regression result. The dashboard converts cycles to time using each processor's clock. Streaming validation through Infineon's ML Configurator uses its own protocol and port session. [Infineon ML Profiler](https://github.com/Infineon/mtb-example-psoc-edge-ml-profiler)

## Other board and MCU features

**Other labs / UART** shows logs at the example's baud and can send text if the app accepts commands. Flash the selected example separately and use the output path listed below. The accessory and accelerator paths are candidates for their own bench tests.

| Feature | Where to see it work |
|---|---|
| Included USB camera | Attach the USB camera to J2 as a USB host accessory. Infineon's Face ID example documents a browser stream through the J1 UART. Open `proj_cm55/web_streaming/face_id_web_streaming.html` from that app after releasing the port here. [Infineon USB camera viewer](https://github.com/Infineon/mtb-example-psoc-edge-ml-face-id/blob/master/docs/web_streaming.md) |
| MIPI DSI graphics and touch | Match the supported panel and any J16 power or touch requirements to §3.2.3 and §3.3.8 of the kit guide. Verify graphics and touch on the physical panel while watching boot logs in UART. [Kit guide](https://www.infineon.com/assets/row/public/documents/30/44/infineon-kit-pse84-ai-user-guide-usermanual-en.pdf), [LVGL example](https://github.com/Infineon/mtb-example-psoc-edge-gfx-lvgl-demo) |
| Speaker, DAC and amplifier | Use the output circuit and speaker connection required by your board build. Flash the I²S example and verify actual sound, or attach J2 to the PC for the USB Audio Playback example. Check the kit guide before wiring the speaker. [Kit guide](https://www.infineon.com/assets/row/public/documents/30/44/infineon-kit-pse84-ai-user-guide-usermanual-en.pdf), [I²S example](https://github.com/Infineon/mtb-example-psoc-edge-i2s), [USB Audio Playback](https://github.com/Infineon/mtb-example-psoc-edge-usb-device-audio-playback) |
| Raw microphone audio, analog inputs and audio DSP | The sensor profile shows digital microphone statistics. Use USB Audio Recorder for PCM and an OS audio app to record it. For analog microphone routing check the board population and kit guide. Use Infineon's Audio Enhancement lab to compare processed and raw audio. [USB Audio Recorder](https://github.com/Infineon/mtb-example-psoc-edge-usb-device-audio-recorder), [Audio Enhancement design guide](https://github.com/Infineon/mtb-example-psoc-edge-ae-application/blob/master/docs/ae_design_guide.md) |
| NPU and gesture or vision inference | Run the profiler for model timings, or use a DEEPCRAFT demo and look for its classification output while presenting a known gesture or visual input. The numbers in the sensor profile come from the shell's sensor processing. [ML profiler](https://github.com/Infineon/mtb-example-psoc-edge-ml-profiler), [Feature labs](features.md) |
| Expansion GPIO, ADC, PWM, UART, SPI and additional I²C or I3C | Use the `KIT_PSE84_AI` board diagrams and ModusToolbox Device Configurator to choose a free pin and its voltage domain. Start from the matching peripheral example, then add its readings or controls to your application. [Board support package](https://github.com/Infineon/TARGET_KIT_PSE84_AI), [Kit guide](https://www.infineon.com/assets/row/public/documents/30/44/infineon-kit-pse84-ai-user-guide-usermanual-en.pdf) |
| Cortex-M33, Cortex-M55, external flash and RAM | Use Build and the IDE debugger to inspect the selected application's core, memory regions and linker map. Use a vendor example for any specific hardware block you need to characterize. [Board map](board-map.md), [Debugging and recovery](debug-and-recover.md) |

See the [verification record](verification.md) for tested combinations and open checks.
