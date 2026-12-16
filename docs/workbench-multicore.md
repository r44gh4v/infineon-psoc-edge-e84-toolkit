# Workbench multicore integration experiment

This local build tests one specific integration. Workbench runs on the non-secure CM33 while the vendor's local ML regression runs on CM55. Only CM33 owns the KitProg3 UART. A small noncached shared memory mailbox carries the request, state, error and regression counts. The CM33 linker checks that its shared allocations do not extend into the mailbox.

Build the standard Workbench app first using the [dashboard guide](dashboard.md). Then create the stock ML Profiler app and assemble the experiment. The profiler example supplies the local model and test data. These assets and built images stay in the local workspace.

```powershell
.\.venv\Scripts\python.exe tools/e84.py new mtb-example-psoc-edge-ml-profiler 22-ml-profiler
.\.venv\Scripts\python.exe tools/build_workbench_ml.py
```

Skip the first command if the stock example is already present. The experimental image appears under `workspace/e84-workbench-ml/build/`. Use `--rebuild` to rebuild that existing experimental app.

The command below checks the kit's saved factory backup, programs the experiment, verifies every image byte in ranges up to 64 KiB, runs two regression passes with motion and radar active, then restores standard Workbench. Use the full serial of the test kit and close any serial client first.

```powershell
.\.venv\Scripts\python.exe tools/check_workbench_ml.py -k YOUR_FULL_PROBE_SERIAL --flash-test
```

OpenOCD's ordinary full-image verification failed for this combined HEX on the bench. Verifying it in smaller ranges succeeded. CM55 startup also faulted when profiling output reached an uninitialized UART. The experimental build discards CM55 standard output at link time. Results reach the host as structured data through CM33.

On COM9 both runs passed all 100 supplied samples. CM33 still served motion data and its radar frame count advanced. This exercises the test model only. It does not validate camera, the gesture model, or multiple models sharing the NPU.

## Remaining integration

- **Radar gestures.** The stock model programs a different chirp profile and owns the same radar controller as Workbench. Add an explicit switch that stops acquisition, reconfigures the sensor, resumes with the new profile, and clears old frame history. Verify inference and ranging again after switching both ways.
- **USB camera and Face ID.** Keep the camera's USB host and vision task on CM55. Route its byte stream through the UART owner or implement an explicit UART handoff at a known baud. Exercise return to the sensor shell after closing the viewer. Schedule the camera model and other inference on the accelerator.
- **Dashboard.** The experiment uses `ml run` and `ml status` in the CLI. The regular dashboard catalog continues to use the verified stock profiles.
