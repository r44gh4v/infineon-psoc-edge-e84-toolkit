# Choose one feature

Finish [Hello World](first-hour.md) once. Then pick the feature that makes your project interesting. Confirm it works in isolation before combining inputs, networking, displays or inference.

| I want to… | Start with | A good pass criterion |
|---|---|---|
| Read an onboard sensor from Python | [MicroPython sensor lab](micropython.md) | Read temperature twice and see valid values without a bus error. |
| Plot motion or trigger an LED from a browser | [Dashboard](dashboard.md) on a lab-provisioned shell kit | Move the board, see the plotted axes change, and disconnect before opening the console again. |
| Find nearby Wi-Fi networks | [Wi-Fi Scan](https://github.com/Infineon/mtb-example-psoc-edge-wifi-scan) | See scan results and a second scan. Joining a network is a separate exercise. |
| Control an LED from another Bluetooth device | [BLE Find Me](https://github.com/Infineon/mtb-example-psoc-edge-btstack-findme) | Find its advertisement and confirm an alert-level change in the board's UART output. |
| Measure microphone level | [PDM to PCM](https://github.com/Infineon/mtb-example-psoc-edge-pdm-pcm) or the tested MicroPython PDM interface | See the level respond to a known sound. Keep output audio separate until input works. |
| Try radar gestures | [DEEPCRAFT Deploy Radar](https://github.com/Infineon/mtb-example-psoc-edge-ml-deepcraft-deploy-radar) | See inference results and verify whether the demo classifies your gesture. The example and the shell use different acquisition paths. |
| Make a display UI | [LVGL graphics demo](https://github.com/Infineon/mtb-example-psoc-edge-gfx-lvgl-demo) | Verify the exact panel, cable and power requirements. Render the stock picture before adding application logic. |
| Run a vision model | [DEEPCRAFT Deploy Vision](https://github.com/Infineon/mtb-example-psoc-edge-ml-deepcraft-deploy-vision) | Identify the USB camera and capture frames first. Confirm a visible or logged inference before tuning the model. |

To find the exact example ID installed today, run `.\.venv\Scripts\python.exe tools/e84.py examples radar` with your keyword. Use `new`, `build` and `flash` as in the first lab. Read the vendor README before you connect accessories or set console options for a different app. Keep the hello-world app intact so you can use it as a baseline.

## Small projects you can build from the labs

- **Motion light:** map tilt to LED color, then add a neutral calibration and a dead zone.
- **Sound meter:** show peak and average microphone level, then detect claps and count false detections.
- **Bluetooth prop:** use the alert service to switch an effect on or off, then give the user a visible connection state.
- **Gesture counter:** count one radar gesture reliably. Measure missed and false triggers with a second person.
- **Desk weather display:** read temperature and humidity first, then add a screen or local CSV logging.

See [what is verified](verification.md) before relying on any particular feature.
