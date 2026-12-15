# Restore the factory Out-Of-Box (OOB) demo onto a KIT_PSE84_AI board from a backup
# taken with backup-oob.ps1. Infineon does not publish the OOB firmware, so keep these files.
#
# Only the 256 KB blocks of QSPI flash that contain data are rewritten (~5 MB, ~5 min),
# instead of the full 64 MB (~1 h). Blocks are written whole, so any leftovers from
# your own firmware inside those blocks are overwritten with the original contents.
#
# Use e84 restore -k COMx. -CheckOnly verifies files without writing to the board.
param(
  [Parameter(Mandatory)][ValidatePattern('^[0-9A-Fa-f]{16}$')][string]$Serial,
  [string]$BackupDir = "$PSScriptRoot\oob-$Serial",
  [string]$ProgrammingTools = "C:\Infineon\Tools\ModusToolboxProgtools-2.0",
  [string]$PythonExe = "python",
  [switch]$CheckOnly,
  [switch]$EraseAll
)
$ErrorActionPreference = "Stop"
$o = Join-Path $ProgrammingTools "openocd"
$bd = (Resolve-Path -LiteralPath $BackupDir).Path
if ($bd -ne "$PSScriptRoot\oob-$Serial" -or (Get-Item -LiteralPath $bd).LinkType) {
  throw "Use the selected kit's original backup folder under backups."
}
$sums = @(Get-Content -LiteralPath "$bd\SHA256SUMS.txt")
foreach ($entry in @{'rram_main_0x22011000.bin'=364544; 'qspi_0x60000000_64MB.bin'=67108864}.GetEnumerator()) {
  $file = Get-Item -LiteralPath (Join-Path $bd $entry.Key)
  if ($file.Length -ne $entry.Value -or $file.LinkType) { throw "Invalid file $file" }
  $digest = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
  if ($sums -notcontains "$digest  $($entry.Key)") { throw "Checksum mismatch for $file" }
}
"Verified backup for $Serial"
if ($CheckOnly) { return }
if (!(Test-Path -LiteralPath "$o\bin\openocd.exe" -PathType Leaf)) { throw "OpenOCD missing under $o" }
$seg = Join-Path $bd ("restore-segments-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $seg | Out-Null

# Split the 64 MB dump into used 256 KB-aligned segments.
$py = @'
import sys, os
src, out = sys.argv[1], sys.argv[2]
b = open(src, 'rb').read(); B = 0x40000
used = [i for i in range(0, len(b), B) if b[i:i+B].strip(b'\xff')]
runs = []
for i in used:
    if runs and runs[-1][1] == i: runs[-1][1] = i + B
    else: runs.append([i, i + B])
for s, e in runs:
    p = os.path.join(out, 'seg_%08x.bin' % (0x60000000 + s))
    open(p, 'wb').write(b[s:e])
    print('%08x %s' % (0x60000000 + s, p.replace('\\', '/')))
'@
$pyFile = Join-Path $seg "split.py"
Set-Content $pyFile $py
$lines = & $PythonExe -I $pyFile "$bd\qspi_0x60000000_64MB.bin" $seg

if ($LASTEXITCODE -ne 0 -or !$lines) { throw "Cannot prepare QSPI segments" }
$cmds = @("init", "reset init")
if ($EraseAll) { $cmds += "flash erase_sector 2 0 last" }
$rram = ("$bd\rram_main_0x22011000.bin") -replace '\\','/'
$cmds += "flash write_image erase {$rram} 0x22011000 bin"
$cmds += "verify_image {$rram} 0x22011000 bin"
foreach ($l in $lines) {
  $addr, $file = $l -split ' ', 2
  $cmds += "flash write_image erase {$file} 0x$addr bin"
  $cmds += "verify_image {$file} 0x$addr bin"
}
$cmds += "reset run", "shutdown"

& "$o\bin\openocd.exe" -s "$o\scripts" `
  -c "set SMIF_BANKS { 0 {addr 0x60000000 size 0x4000000} }" `
  -c "adapter serial $Serial" -f interface/kitprog3.cfg -f target/infineon/pse84xgxs2.cfg `
  -c ($cmds -join "; ")
if ($LASTEXITCODE -ne 0) { throw "Restore failed ($LASTEXITCODE)" }
Remove-Item -LiteralPath $pyFile
foreach ($l in $lines) { Remove-Item -LiteralPath ($l -split ' ', 2)[1] }
Remove-Item -LiteralPath $seg
