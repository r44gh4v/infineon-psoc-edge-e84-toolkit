# Local ModusToolbox workspace

From the kit folder, create the reference app with `.\.venv\Scripts\python.exe tools/e84.py new mtb-example-psoc-edge-hello-world 01-hello-world`. Follow the [first lab](../docs/first-hour.md) for the build and serial-targeted programming steps.

The vendor applications, local BSPs, generated IDE files and `mtb_shared/` are populated locally. `e84-shell` is the lab baseline and `e84-dashboard` is the dedicated lab sensor image. Its source and build outputs stay local. The [dashboard guide](../docs/dashboard.md) explains how to use that image or create the stock Wi-Fi and BLE apps from a new checkout.
