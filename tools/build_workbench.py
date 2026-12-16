"""Assemble the Workbench firmware from workshop sources and local vendor examples."""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import shlex
import shutil
import urllib.request
from pathlib import Path

from e84 import KIT_DIR, PROJECT_CREATOR, WORKSPACE, cyg, mtb_bash, mtb_environment, run

SOURCE = KIT_DIR / "firmware" / "workbench"
EXAMPLES = {
    "hello": ("mtb-example-psoc-edge-hello-world", "01-hello-world"),
    "wifi": ("mtb-example-psoc-edge-wifi-scan", "20-wifi-scan"),
    "ble": ("mtb-example-psoc-edge-btstack-findme", "21-ble-findme"),
    "radar": ("mtb-example-psoc-edge-ml-deepcraft-deploy-radar", "10-radar-example"),
}
BOSCH = {
    "bmi270": ("BMI270_SensorAPI", "v2.86.1"),
    "bmm350": ("BMM350_SensorAPI", "v1.4.0"),
}


def vendor_example(key: str) -> Path:
    example, name = EXAMPLES[key]
    app = WORKSPACE / name
    if not app.exists():
        code = run([PROJECT_CREATOR, "--board-id", "KIT_PSE84_AI", "--app-id", example,
                    "--user-app-name", app.name, "--target-dir", WORKSPACE],
                   env=mtb_environment())
        if code:
            raise RuntimeError(f"Project Creator failed for {example} (exit {code}).")
    if not (app / "Makefile").is_file():
        raise RuntimeError(f"Incomplete example at {app}.")
    return app


def read_pinned(path: Path, expected: str) -> str:
    source = path.read_text(encoding="utf-8-sig")
    if hashlib.sha256(source.encode()).hexdigest() != expected:
        raise RuntimeError(f"Source revision differs from the bench version: {path}")
    return source


def download_bosch(key: str) -> Path:
    repo, tag = BOSCH[key]
    root = KIT_DIR / "downloads" / f"workbench-{repo}-{tag}"
    root.mkdir(parents=True, exist_ok=True)
    checksums = json.loads((SOURCE / f"{key}-checksums.json").read_text())
    for name, expected in checksums.items():
        path = root / name
        if not path.exists():
            url = f"https://raw.githubusercontent.com/boschsensortec/{repo}/{tag}/{name}"
            with urllib.request.urlopen(url, timeout=45) as response:
                path.write_bytes(response.read())
        read_pinned(path, expected)
    return root


def install_edits(project: Path, inputs: dict[str, Path]) -> None:
    manifest = json.loads((SOURCE / "source-edits.json").read_text())
    for name, spec in manifest.items():
        path = inputs[spec["source"]] / spec["path"]
        lines = read_pinned(path, spec["sha256"]).splitlines()
        for start, end, replacement in reversed(spec["edits"]):
            lines[start:end] = replacement
        target = project / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text("\n".join(lines) + "\n", encoding="utf-8")


def make_radar_header(example: Path, dest: Path) -> None:
    text = (example / "proj_cm55/radar_settings.h").read_text(encoding="utf-8")
    prefix = "P2_XENSIV_BGT60TRXX_CONF_"
    definitions = re.findall(rf"^#define {prefix}[^\n]+", text, re.M)
    register_array = re.search(r"uint32_t register_list_p2\[\] = \{[^}]+\};", text)
    if len(definitions) != 11 or not register_array or "(38)" not in definitions[-1]:
        raise RuntimeError("The radar example does not contain the tested P2 preset.")
    if len(re.findall(r"0x[\da-fA-F]+UL", register_array[0])) != 38:
        raise RuntimeError("The radar example P2 register count has changed.")
    header = ["/* Generated locally from Infineon's radar example, preset P2. */",
              "#pragma once", "#include <stdint.h>", '#include "xensiv_bgt60trxx.h"', ""]
    header += [line.replace("P2_XENSIV_", "RADAR_PRESENCE_") for line in definitions]
    header += ["", "static const " + register_array[0].replace("register_list_p2", "radar_presence_regs")]
    dest.write_text("\n".join(header) + "\n", encoding="utf-8")


def build(name: str) -> None:
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]*", name):
        raise RuntimeError("Use a simple application name with letters, digits, hyphens or underscores.")
    if any(ch.isspace() for ch in str(WORKSPACE)):
        raise RuntimeError(f"Move the checkout to a path without spaces before building: {WORKSPACE}")
    app = WORKSPACE / name
    if app.exists():
        if (app / ".workbench-generated").is_file():
            compile_app(app)
            return
        raise RuntimeError("The destination already exists. Choose a new --name to preserve it.")
    WORKSPACE.mkdir(exist_ok=True)
    inputs = {key: vendor_example(key) for key in EXAMPLES}
    inputs.update({key: download_bosch(key) for key in BOSCH})
    shutil.copytree(inputs["hello"], app, ignore=shutil.ignore_patterns(
        "build", "libs", ".git", ".vscode", "*.code-workspace", ".ninja_log", ".mtbqueryapi"
    ))
    project = app / "proj_cm33_ns"
    for folder in ("bmi270", "bmm350"):
        shutil.copytree(inputs[folder], project / folder)
    install_edits(project, inputs)
    for name in ("main.c", "mag.c", "mag.h"):
        shutil.copyfile(SOURCE / name, project / name)
    for item in SOURCE.glob("*.mtb"):
        shutil.copyfile(item, project / "deps" / item.name)
    ble = inputs["ble"] / "proj_cm33_ns"
    for item in (ble / "source/app_bt").glob("app_bt_utils.*"):
        shutil.copyfile(item, project / "ble" / item.name)
    for item in (ble / "GeneratedSource").glob("cycfg_*.[ch]"):
        shutil.copyfile(item, project / "ble" / item.name)
    make_radar_header(inputs["radar"], project / "radar_presence.h")
    (app / ".workbench-generated").write_text("Workbench assembly complete.\n", encoding="utf-8")
    compile_app(app)


def compile_app(app: Path) -> None:
    path = shlex.quote(cyg(app))
    if mtb_bash(f"cd {path} && make getlibs && make build -j8 TOOLCHAIN=GCC_ARM"):
        raise RuntimeError(f"Workbench build failed in {app}. See the build output.")
    image = app / "build/app_combined.hex"
    if not image.is_file():
        raise RuntimeError(f"Build did not produce {image}.")
    print(f"Workbench image: {image}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--name", default="e84-workbench")
    args = parser.parse_args()
    try:
        build(args.name)
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")
