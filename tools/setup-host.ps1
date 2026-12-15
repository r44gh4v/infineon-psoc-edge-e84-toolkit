$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$venv = Join-Path $root '.venv'
$env:PYTHONDONTWRITEBYTECODE = '1'
$scratch = (New-Item -ItemType Directory -Force -Path (Join-Path $root 'logs\build-temp')).FullName
$env:TEMP = $scratch
$env:TMP = $scratch

function Confirm-HostSetupExitCode([string]$Step) {
    if ($LASTEXITCODE -ne 0) { throw "$Step failed with exit code $LASTEXITCODE" }
}

python -m venv $venv
Confirm-HostSetupExitCode 'Python environment creation'
$python = Join-Path $venv 'Scripts\python.exe'
& $python -m pip --disable-pip-version-check install --no-cache-dir -r (Join-Path $PSScriptRoot 'requirements.txt')
Confirm-HostSetupExitCode 'Python dependency install'
& $python (Join-Path $PSScriptRoot 'e84.py') doctor
Confirm-HostSetupExitCode 'Host check'
