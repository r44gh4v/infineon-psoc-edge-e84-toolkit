# Back up a KIT_PSE84_AI board's internal RRAM (user area) + full 64 MB external QSPI flash.
# Run this on EACH new kit BEFORE flashing your own firmware (OOB demo is not published by Infineon).
param(
  [Parameter(Mandatory)][ValidatePattern('^[0-9A-Fa-f]{16}$')][string]$Serial,
  [string]$ProgrammingTools = "C:\Infineon\Tools\ModusToolboxProgtools-2.0"
)
$ErrorActionPreference = "Stop"
$o = Join-Path $ProgrammingTools "openocd"
if (!(Test-Path -LiteralPath "$o\bin\openocd.exe" -PathType Leaf)) { throw "OpenOCD missing under $o" }
$d = "$PSScriptRoot\oob-$Serial"
if (Test-Path -LiteralPath $d) { throw "Backup already exists at $d. Refusing to overwrite." }
New-Item -ItemType Directory -Path $d | Out-Null
$df = $d -replace '\\','/'
& "$o\bin\openocd.exe" -s "$o\scripts" `
  -c "set SMIF_BANKS { 0 {addr 0x60000000 size 0x4000000} }" `
  -c "adapter serial $Serial" -f interface/kitprog3.cfg -f target/infineon/pse84xgxs2.cfg `
  -c "init; reset init" `
  -c "flash read_bank 0 {$df/rram_main_0x22011000.bin}" `
  -c "flash read_bank 2 {$df/qspi_0x60000000_64MB.bin}" `
  -c "reset run; shutdown"
if ($LASTEXITCODE -ne 0) { throw "Incomplete dump ($LASTEXITCODE). Do not flash." }
if ((Get-Item "$d\rram_main_0x22011000.bin").Length -ne 364544 -or
    (Get-Item "$d\qspi_0x60000000_64MB.bin").Length -ne 67108864) { throw "Wrong dump size" }
Get-FileHash "$d\*.bin" -Algorithm SHA256 | ForEach-Object { "{0}  {1}" -f $_.Hash, (Split-Path $_.Path -Leaf) } | Set-Content "$d\SHA256SUMS.txt"
"Backup saved to $d"
