<#
First upload for a board that will not go into upload mode by itself.
Saves the whole 4 MB flash (whatever program was on the board), then writes Pocket Guard.
Both steps wait for you, and carry on after a dropped USB connection.

  1. Build the image: Arduino IDE > Sketch > Export Compiled Binary.
  2. Run:  .\tools\flash-with-backup.ps1 -Port COM5 -Image <path>\pocket_guard.ino.merged.bin -Backup .\old-program.bin
  3. Hold BOOT, press EN once, release BOOT.

The backup can contain passwords saved by the old program: keep it private and never upload it.
Writing a merged image replaces the whole chip, including saved settings.
#>
param(
    [Parameter(Mandatory)] [string] $Port,
    [Parameter(Mandatory)] [string] $Image,
    [Parameter(Mandatory)] [string] $Backup,
    [switch] $SkipBackup,  # only write: use when this board is already backed up
    [double] $Minutes = 55,
    [string] $Esptool = (Get-ChildItem "$env:LOCALAPPDATA\Arduino15\packages\esp32\tools\esptool_py\*\esptool.exe" | Select-Object -Last 1).FullName
)
if (-not $Esptool) { throw 'esptool was not found. Install the esp32 board package in Arduino IDE.' }
if (-not (Test-Path $Image)) { throw "Image not found: $Image" }
if (-not $SkipBackup -and (Test-Path $Backup)) {
    throw "$Backup already exists. Pick another name, or add -SkipBackup to only write."
}
$Backup = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Backup)
$deadline = (Get-Date).AddMinutes($Minutes)
$errFile = Join-Path $env:TEMP 'pocket-guard-esptool.txt'

if (-not $SkipBackup) {
    $size = 256KB
    $parts = "$Backup.parts"  # kept if interrupted, so a second run continues where this one stopped
    New-Item -ItemType Directory -Force $parts | Out-Null
    'Step 1 of 2: saving the old program. Now hold BOOT, press EN once, release BOOT.'
    foreach ($i in 0..15) {
        $piece = Join-Path $parts "part$i.bin"
        $tries = 0
        while (-not ((Test-Path $piece) -and (Get-Item $piece).Length -eq $size)) {
            if ((Get-Date) -gt $deadline) { throw "Timed out at piece $($i + 1). Nothing was written to the board." }
            & $Esptool --port $Port --before no-reset --after no-reset --connect-attempts 10 read-flash ($i * $size) $size $piece 2>$errFile | Out-Null
            if ($LASTEXITCODE -ne 0) {
                if ($tries++ % 20 -eq 0) { "  waiting for the board (piece $($i + 1) of 16)" }
                Start-Sleep -Seconds 2
            }
        }
        "  piece $($i + 1) of 16 saved"
    }
    $out = [System.IO.File]::Create($Backup)
    foreach ($i in 0..15) {
        $bytes = [System.IO.File]::ReadAllBytes((Join-Path $parts "part$i.bin"))
        $out.Write($bytes, 0, $bytes.Length)
    }
    $out.Close()
    if ((Get-Item $Backup).Length -ne 4MB) { throw 'The backup has the wrong size. Nothing was written to the board.' }
    Remove-Item (Join-Path $parts 'part*.bin')
    "Backup saved: $Backup"
}

'Step 2 of 2: writing Pocket Guard'
$tries = 0
while ($true) {
    if ((Get-Date) -gt $deadline) { throw 'The upload did not finish in time. Run again with -SkipBackup.' }
    & $Esptool --port $Port --before no-reset --after hard-reset --connect-attempts 10 write-flash 0x0 $Image 2>$errFile | Out-Null
    if ($LASTEXITCODE -eq 0) { break }
    if ($tries++ % 20 -eq 0) { '  waiting for the board (hold BOOT, press EN once, release BOOT)' }
    Start-Sleep -Seconds 2
}
'Done. The board is restarting.'
