# Local ModusToolbox workspace

From the kit folder, create the reference app with `.\.venv\Scripts\python.exe tools/e84.py new mtb-example-psoc-edge-hello-world 01-hello-world`. Follow the [first lab](../docs/first-hour.md) for the build and serial-targeted programming steps.

The vendor applications, local BSPs, generated IDE files and `mtb_shared/` are populated locally. Run `tools/build_workbench.py` with the project Python environment to build the workshop firmware into `e84-workbench/`. The tracked build inputs are in [firmware/workbench](../firmware/workbench). The [dashboard guide](../docs/dashboard.md) covers setup, bench checks and the stock apps.
