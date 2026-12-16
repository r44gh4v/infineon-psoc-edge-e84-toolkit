# Board dashboard

The dashboard runs on your computer and talks to the kit through KitProg3 (J1). You can try its preview before connecting a board. Run [Hello World](first-hour.md) for the full toolchain setup if you need to build or flash firmware.

## Build Workbench from a fresh checkout

Follow the Windows tool setup in [the first lab](first-hour.md). Then run this from the repo root.

```powershell
.\.venv\Scripts\python.exe tools/build_workbench.py
```

The script uses ModusToolbox Project Creator to fetch missing Infineon examples and downloads the matching Bosch sensor sources. It checks source revisions before applying the workshop changes and builds locally. The first run can take several minutes. The output is `workspace/e84-workbench/build/app_combined.hex`. The dashboard finds that build automatically. Reload the page if it was already open.

Building does not program a board or create a backup. To run an unattended check on a kit already running the integrated version, close the dashboard connection and run:

```powershell
.\.venv\Scripts\python.exe tools/check_workbench.py -k COM9 --radios
```

Replace `COM9` with the kit port. Omit `--radios` to check sensors and radar only. Radio checks start Find Me advertising until reboot and scan for access points. The report prints a count and leaves network names out.

## Which firmware should I flash?

**Already running Workbench?** Choose **Board → Connect**. Check the reported version and sample rate. Use **Demo data** for a simulated session. **End demo** clears it. **Setup** opens instructions without leaving your tab.

**Changing firmware?** Disconnect first. Choose **Firmware**, read its description, then click **Flash**. Check the image name and probe serial before clicking **Flash selected board**. Selecting a view alone never programs the kit. Computer media and raw UART are under **Other viewers** and have no Flash action.

The browser remembers the last verified image per probe on this localhost address. This is a hint, not a flash readback. Workbench reports its version on Connect. The dashboard can also recognize the DEEPCRAFT radar banner and ML profiler timing lines while listening in a compatible serial view. If Workbench does not answer Connect, leave the connection open and press SW2 to replay the startup banner. The dashboard switches when it recognizes an image. After external programming, select the matching image yourself, especially for the binary camera protocol. Silent devices cannot identify themselves.

The launcher checks the selected probe's local factory backup before it invokes ModusToolbox Programming Tools. After programming and verification, the page selects the matching profile. Close the firmware window and click **Connect**. Select **Workbench sensors** in the firmware picker to return to the sensor image.

For a factory kit, start the Windows dashboard launcher with ModusToolbox Programming Tools installed, connect **J1**, and select the kit. Select **Workbench sensors → Flash**, then click **Save or verify factory backup** before flashing. The button saves the factory image for a new kit and verifies its checksums. If a backup already exists for the selected serial, the button verifies it. Then click **Flash selected board**. If the image is marked **build required**, the local firmware must be built before the webpage can program it. Keep the kit connected until each operation finishes.

If an image says **build required**, build its reference application using the instructions below, then reload the dashboard to refresh the list.

### Kit camera and Face ID

1. On a fresh Windows checkout with ModusToolbox set up, run these commands once from the workshop folder:

   ```powershell
   .\.venv\Scripts\python.exe tools/e84.py new mtb-example-psoc-edge-ml-face-id 23-usb-face-id
   .\.venv\Scripts\python.exe tools/e84.py build 23-usb-face-id
   ```

2. Connect the supplied USB camera to **J2** on the kit. Keep **J1** connected to the computer for programming and serial video.
3. Disconnect the dashboard serial session, then use **Firmware → USB camera and Face ID → Flash → Flash selected board**.
4. Close the dialog and click **Open camera viewer** in the Workbench. In a Chromium browser with Web Serial, click **Connect Device**, select the same COM port, then click **Start Stream**. The viewer opens the port at 2,000,000 baud and shows video plus the model's face-detection metadata. If the port is busy, close other terminals and disconnect the dashboard.
5. To test recognition, click **Enroll User** and follow the pose prompts with a consenting participant. Wait for **Enrollment completed**, then check that the viewer counts the participant as a known face.
6. To switch labs, click **Stop Stream** and **Disconnect** in the camera viewer first. Return to the dashboard's **Firmware** picker.

The dashboard serves a compatibility fix for older Infineon camera viewers whose checksum differs from the kit firmware. Open the viewer through the dashboard so the fix is applied.

**Computer USB media** is for media devices the computer can see. The kit-hosted camera uses the **Kit camera and Face ID** profile above. [Infineon's camera and inference guide](https://github.com/Infineon/mtb-example-psoc-edge-ml-face-id/blob/master/docs/web_streaming.md)

### ML Profiler quick run

Flash **ML profiler** in the Firmware picker, close the dialog, and click **Connect** at 115200 baud. Press the board's **SW2 reset button** with the dashboard connected so it can capture the boot output. The CPU and NPU rows should fill in, followed by the regression result. Face ID runs a different model from this regression and uses the camera viewer.

### What runs together

| Image | Features available in that session |
|---|---|
| Workbench sensors | Motion, climate, pressure, compass, microphone levels, radar range and presence, GPIO, I²C inspection, and serial capture/replay. Version 0.6.2-dev also runs Wi-Fi scans and BLE Find Me without reflashing. |
| Kit camera and Face ID | J2 USB host camera, JPEG video, and on-device face inference from the same image. The vendor viewer owns J1 at 2 Mbaud. |
| Radar gestures / ML Profiler | Vendor gesture classification and CPU/NPU timing labs. Each is a reference workload with its own serial output. |

The camera viewer and sensor shell both use the KitProg3 SCB2 UART with different framing and baud rates. The radar gesture example and Workbench ranging both initialize the same radar SPI controller and program different acquisition profiles. A shared firmware would need a serial mode handoff for camera and an acquisition handoff for radar. The ML Profiler and Face ID also have separate CM55 entry points and inference runtimes. A shared application could use explicit modes, one owner for each peripheral, and on-demand inference on the CM55. Combining the existing images would leave these conflicts unresolved. The [multicore bench experiment](workbench-multicore.md) runs Workbench and the local ML regression in one image.

If the dashboard already shows live sensor readings, keep the image on the board. Connect the computer to **J1 (KitProg3)**, run **`tools/dashboard.cmd`** on Windows or **`sh tools/dashboard.sh`** on macOS/Linux, open the printed address, and choose **Sensor shell** and your kit's COM port. The browser dashboard stays on the computer. The kit runs the matching firmware.

For a kit with an unknown image, disconnect the dashboard and use `e84 kits` to identify its full probe serial. Use `e84 cmd info -k <serial>` at the terminal to check whether the sensor shell responds. Back up the kit before changing its image. On Windows, from the workshop folder, the local baseline can be installed with:

```powershell
.\.venv\Scripts\python.exe tools/e84.py kits
.\.venv\Scripts\python.exe tools/e84.py build e84-shell
.\.venv\Scripts\python.exe tools/e84.py flash e84-shell -k YOUR_FULL_PROBE_SERIAL
.\.venv\Scripts\python.exe tools/e84.py cmd info -k YOUR_FULL_PROBE_SERIAL
```

Replace `YOUR_FULL_PROBE_SERIAL` with the serial shown by `kits`. Build requires ModusToolbox and its dependencies from the [first lab](first-hour.md). Once `info` reports `e84-shell`, close the CLI session and connect in the dashboard at **115200**. Choose the relevant sensor tab. Click **Radar on** for live range and motion. Radar starts disabled after reboot.

The existing combined sensor firmware covers radar, IMU, temperature and humidity, pressure, compass, microphone levels and board I/O. The instructions below also cover separately built reference applications. Their build and flash commands replace the running application. The integrated radio, camera and ML work requires firmware on the kit as well as dashboard support.
## Start the dashboard

Install Python 3.11 or newer once, then run the launcher for your OS from the checkout root. The launcher creates the local environment and installs the requirements on first run. That install needs internet access unless the dependencies are already available locally.

**Windows (Command Prompt or PowerShell)**

```bat
.\tools\dashboard.cmd
```

You can also double-click **dashboard.cmd** in the **tools** folder.

**macOS and Linux (Terminal)**

```sh
sh tools/dashboard.sh
```

The launcher opens your default browser. Add `--no-browser` and open [the local dashboard](http://127.0.0.1:8484/dashboard.html) in a browser of your choice. If your Linux distribution reports that `venv` is unavailable, install its Python venv package, such as `python3-venv` on Debian or Ubuntu. The build and flashing recipes below are tested on Windows.

1. Use **Demo data** to try the sensor tabs with simulated values. The connection indicator reads **Simulated** and the hardware controls stay disabled.
2. For live readings, plug the kit into **J1**. Close any serial monitor holding its port. Run `.\.venv\Scripts\python.exe tools/e84.py kits` if you need the COM port or full probe serial.
3. Match **Firmware** to the application on the board. Select the COM port and click **Connect** at **115200** baud. For stock apps that emit output on boot, press SW2 after connecting.
4. Click **Disconnect** before switching apps or opening a serial terminal. Stop the foreground Python server with Ctrl+C when finished.

If no port appears, check the J1 cable and click **Refresh**. If 8484 is taken, add `--port 8485` and open the printed address. After updating the checkout, stop any older Python dashboard process, rerun the launch command, and refresh the browser so it loads the new chart files. Apache ECharts is included in the checkout and runs offline. The loopback server talks to KitProg3 with pyserial. The **Browser serial picker** is an alternative on compatible browsers. The BLE controls also require an enabled Bluetooth adapter and browser support for Web Bluetooth.

## Sensor dashboard firmware

Use the flash recipe under **Which firmware should I flash?** for the baseline sensor shell. Verify the kit's factory backup with `e84 restore -k YOUR_FULL_PROBE_SERIAL --check-only` before flashing. Follow the [backup guidance](debug-and-recover.md) if it is missing.

The Workbench build combines Wi-Fi, BLE, sensors and radar. Use the build instructions above to reproduce it locally. Select **Workbench sensors** in the Firmware picker, then connect with the **Sensor dashboard** profile. Use **Overview → Wi-Fi → Scan Wi-Fi** after the dashboard shows **Connected**. This scan uses the kit radio and lists nearby access points without joining them. The panel explains why scanning is unavailable if the button is disabled. Bluetooth Find Me demonstrates short-range alerts using the Bluetooth LE Immediate Alert Service. In **BLE Find Me**, click **Start kit Bluetooth**, then **Connect Bluetooth** and choose **Find Me Target**. The BLE alerts appear in the dashboard and leave the LEDs available for manual control. COM9 received an Immediate Alert write while a Wi-Fi scan and radar acquisition were active.


| Try this | What the dashboard shows or changes |
|---|---|
| **Overview** | Six current readings, recent acceleration, the latest radar motion profile, and stream health. **Check sensor readings** requests a fresh sample and reports which sensor groups replied. Enable radar in its tab before checking radar. The check verifies data availability, not calibration or accuracy. |
| **Motion** | A three-dimensional tilt schematic and BMI270 roll and pitch gauges accompany all three acceleration and angular-rate traces. Hold the kit steady for gravity-based tilt. The gyroscope reports °/s. |
| **Temperature & RH** | SHT40 air temperature, relative humidity and the age of the cached reading, each with a current value and its own plot. |
| **Pressure** | DPS368 pressure and sensor temperature, plus the estimated altitude. Altitude uses standard sea-level pressure and can differ from your actual elevation. |
| **Compass** | BMM350 magnetic heading, field strength and axis traces, sensor temperature, and calibration flags. Calibration is held in RAM. Check the heading against a physical reference after rotating the board through all axes. |
| **Audio** | Per-channel RMS and peak levels, their raw dBFS traces, zero-crossing estimate and samples per update. For PCM, use USB media and USB Audio Recorder firmware. |
| **Radar** | Start or stop acquisition and adjust the SNR threshold and presence hold time. The heatmap relates range to time, and the raw profile and detection traces show the board's numerical output. |
| **Board I/O** | SW1, both user LEDs and RGB state, controls, and digital plots. Healthy onboard I²C addresses are `0x18`, `0x44`, `0x68` and `0x77`. Read one byte at address `68`, register `00`, to check the BMI270's hex chip ID `24`. |
| **Data** | Inspect the latest unmodified packet, open a saved JSONL file, and use the UART console. Try `help`, `info`, `workbench` or `read imu`. |
| Tune throughput | Start at 10 Hz and 115200 baud. Try 1,000,000 or 2,000,000 baud for a faster full stream. Read the actual measured samples/s in the header. A normal disconnect returns the link to 115200. |

Choose **History** for a 10-, 30- or 60-second window. Hover a plot for values, toggle series using its legend, and hold Ctrl while scrolling over a line plot to zoom. **Pause** freezes acquisition and **Sample** requests one reading. Select a narrower stream group to reduce throughput. Missing values are gaps and a sensor read error clears its current reading.

**Record** buffers up to 12,000 telemetry and radar-profile records. **Export** saves the original values with a host timestamp and record type. To inspect a saved capture, disconnect, go to **Data**, and select the JSONL file. The charts open at the end of the capture. If the board stops responding after a firmware or link change, disconnect, press SW2 and reopen at 115200. See [host tools](../tools/README.md) and [debugging](debug-and-recover.md).

### Reading the radar view

Start with **Motion** and **Near · 8 m**. Place the kit on a desk and move your hand at different distances. Switch **View** to compare three perspectives.

- **Waterfall** shows distance across the screen and time vertically. New profiles appear at the bottom. Look for bright ridges, and hover for the range, time offset, relative dB and native amplitude. Blank rows mark gaps.
- **Distance rings** show the strongest return in each radial band around the board. An outlined band contains the reported peak while the firmware holds presence. The ring has no bearing information.
- **Peak path** shows how the strongest motion peak moves nearer or farther. This uses the selected **All sensors** or **Radar** telemetry stream. The peak can jump between objects. Dots mark firmware presence, which can persist after an initial trigger.

**Reflections** shows non-motion-subtracted returns. **Full range** adds the far bins and includes the zero-distance DC value in the raw profile. Waterfall color uses a reference for the displayed layer and history window. Ring color uses a reference for the latest profile. In both, the strongest included amplitude is 0 dB. Motion SNR is a ratio. A circular gesture at constant distance can stay in one ring, while a gesture that moves toward or away from the kit may trace out a changing range. To see model labels for gestures, use the separately flashed **Radar gestures** profile below. A room position or depth image would require additional measurements.

## Stock Wi-Fi and Bluetooth labs

Disconnect the dashboard and switch apps using the same backed-up serial. Create each app only once. In the lab workspace the apps are already saved as `20-wifi-scan` and `21-ble-findme`.

```powershell
.\.venv\Scripts\python.exe tools/e84.py new mtb-example-psoc-edge-wifi-scan 20-wifi-scan
.\.venv\Scripts\python.exe tools/e84.py build 20-wifi-scan
.\.venv\Scripts\python.exe tools/e84.py flash 20-wifi-scan -k $kit
```

Select **Wi-Fi Scan** and connect. The board scans on its own. The table shows the observed SSID, RSSI, channel, BSSID and security. Press SW1 to try the example's filter cycle. The dashboard displays scan results and leaves joining a network to a different application. Keep nearby network details local when sharing captures. [Infineon Wi-Fi Scan example](https://github.com/Infineon/mtb-example-psoc-edge-wifi-scan)

```powershell
.\.venv\Scripts\python.exe tools/e84.py new mtb-example-psoc-edge-btstack-findme 21-ble-findme
.\.venv\Scripts\python.exe tools/e84.py build 21-ble-findme
.\.venv\Scripts\python.exe tools/e84.py flash 21-ble-findme -k $kit
```

Select **BLE Find Me** and connect serial. **Connect Bluetooth** opens the browser chooser. Select your kit's **Find Me Target**. If more than one demo is advertising nearby, use one at a time or identify the target by the address in UART with a BLE client. Try **Mild alert**, look for `Alert Level = 1` in UART, then click **Clear alert** and look for `Alert Level = 0`. If browser Bluetooth is unavailable, a BLE client can write one byte without response to Alert Level (`0x2A06`) in Immediate Alert (`0x1802`). [Infineon BLE Find Me example](https://github.com/Infineon/mtb-example-psoc-edge-btstack-findme)

Flash `e84-dashboard` to return to the sensor dashboard or `flash-shell` to return to the locally built baseline e84-shell.

## Radar gesture classifier

The sensor image's Radar card uses the presence preset. To view gesture labels and model scores from Infineon's CM55 example, disconnect and switch to this app. Run `new` only once. The lab already has a copy called `10-radar-example`.

```powershell
.\.venv\Scripts\python.exe tools/e84.py new mtb-example-psoc-edge-ml-deepcraft-deploy-radar 10-radar-example
.\.venv\Scripts\python.exe tools/e84.py build 10-radar-example
.\.venv\Scripts\python.exe tools/e84.py flash 10-radar-example -k $kit
```

Select **Radar gestures** at 115200. Look for class scores and a changing output count before testing push and circle at the position shown in the example README. The view reports the model's own scores. Use repeated gestures and idle runs to measure recognition accuracy. [Infineon DEEPCRAFT Deploy Radar](https://github.com/Infineon/mtb-example-psoc-edge-ml-deepcraft-deploy-radar)

## NPU profiler

Create `mtb-example-psoc-edge-ml-profiler` as `22-ml-profiler`. Set `ML_PROFILER_CPU=cm55` and `ML_VALIDATION_SOURCE=local` in that app's `common.mk`. Build and flash with the same `build` and `flash -k $kit` commands used for the radio labs. Select **ML profiler**, connect and press SW2. The example runs its supplied regression data and reports CPU and NPU cycles, clocks and the regression result. The dashboard converts cycles to time using each processor's clock. Streaming validation through Infineon's ML Configurator uses its own protocol and port session. [Infineon ML Profiler](https://github.com/Infineon/mtb-example-psoc-edge-ml-profiler)

## Other board and MCU features

Select **USB media** to inspect a USB camera plugged into the computer or an audio input that your OS sees. For the kit's microphone PCM, flash **USB Audio Recorder**, attach J2 to the computer, and choose the kit's audio input. Click **Start audio** to see the live waveform and frequency spectrum. Choose a camera and click **Start video** to get its feed and format. Device names can become visible after browser permission is granted. Stop the input when finished. Switching profiles also releases the media devices. The camera attached to the board's J2 as a USB host accessory uses Infineon's separate UART viewer linked below.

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
