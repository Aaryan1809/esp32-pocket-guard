<#
Builds the firmware and sends it to a running Pocket Guard over Wi-Fi, without the cable.

    .\tools\update-over-wifi.ps1 -Ip 192.168.0.50

It asks for the board's password (type "login" in the Serial Monitor to see it).
Needs Arduino IDE 2 with the esp32 board package: it uses the compiler that comes with the IDE.
#>
param(
    [Parameter(Mandatory)] [string] $Ip,
    [string] $Cli = "$env:ProgramFiles\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
)
$sketch = Join-Path $PSScriptRoot '..\firmware\pocket_guard'
$build = Join-Path $env:TEMP 'pocket-guard-build'

& $Cli compile --fqbn 'esp32:esp32:esp32:PartitionScheme=min_spiffs' --output-dir $build $sketch
if ($LASTEXITCODE -ne 0) { throw 'Compile failed. The board was not touched.' }

$secure = Read-Host 'Board password' -AsSecureString
$key = (New-Object System.Net.NetworkCredential('', $secure)).Password
curl.exe -sS --max-time 180 -H "X-Key: $key" -F "image=@$build\pocket_guard.ino.bin" "http://$Ip/update"
if ($LASTEXITCODE -ne 0) { throw 'The upload did not get through. Run the script again.' }
