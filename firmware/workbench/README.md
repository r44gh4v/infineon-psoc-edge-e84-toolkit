# Workbench firmware build inputs

The workshop C sources, pinned dependency manifests and local source edits live here. Run `tools/build_workbench.py` using the project Python environment after the ModusToolbox setup. It creates a new build app under `workspace/`.

The build obtains board support, stock example code and sensor drivers separately. The edit manifest contains line edits against the normalized source hashes. It leaves the upstream files and their notices in the generated local application. Installed binaries and fetched source trees stay outside Git.

See [the dashboard guide](../../docs/dashboard.md) for setup, programming and bench checks.
