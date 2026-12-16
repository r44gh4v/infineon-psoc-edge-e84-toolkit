#!/bin/sh
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
venv_python="$root/.venv/bin/python"

if [ ! -x "$venv_python" ]; then
    if ! python3 -c 'import sys; sys.exit(sys.version_info < (3, 11))' 2>/dev/null; then
        printf '%s\n' 'Install Python 3.11 or newer and run dashboard.sh again.' >&2
        exit 1
    fi
    python3 -m venv "$root/.venv"
fi

if ! "$venv_python" -c 'import serial.tools.list_ports' 2>/dev/null; then
    "$venv_python" -m pip install -r "$root/tools/requirements.txt"
fi
exec "$venv_python" "$root/tools/e84.py" dashboard "$@"
