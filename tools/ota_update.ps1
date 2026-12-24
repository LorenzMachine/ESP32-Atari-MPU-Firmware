# Builds the S3 MPU firmware and installs it over Wi-Fi (no USB cable).
#
#   .\ota_update.ps1 -Board lmw-mpu-ab12.local      (or the board's IP address)
#   .\ota_update.ps1 -Board 192.168.1.50 -NoBuild    (send the last build again)
#   .\ota_update.ps1 -Board lmw-mpu-ab12.local -Game Hercules    (default: Superman)
#
# The board must be on your home Wi-Fi (Settings > Home Wi-Fi on the phone
# page), or this PC must be joined to the board's own LMW-MPU-XXXX hotspot
# (then use -Board 192.168.4.1). The machine must be in attract mode: the
# board refuses an update during a game. Coils are switched off during the
# update and the board restarts when it is done.
param(
    [Parameter(Mandatory = $true)][string]$Board,
    [ValidateSet('Superman', 'Hercules')][string]$Game = 'Superman',
    [switch]$NoBuild
)
$ErrorActionPreference = 'Stop'

# arduino-cli comes with Arduino IDE 2: the first of these folders that has it
# is used. If yours is installed somewhere else, add its folder here.
$cli = @('D:\software\Arduino IDE 2', 'C:\Program Files\Arduino IDE', (Join-Path $env:LOCALAPPDATA 'Programs\Arduino IDE')) |
    ForEach-Object { $_ + '\resources\app\lib\backend\resources\arduino-cli.exe' } |
    Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $cli -and -not $NoBuild) { throw 'arduino-cli.exe not found: add your Arduino IDE folder to the list in this script' }

$sketch = Join-Path $PSScriptRoot '..\Superman_S3MPU' | Resolve-Path
$gameId = @{ Superman = 1; Hercules = 2 }[$Game]     # GAME in src/game/Game.h
$out    = Join-Path $PSScriptRoot $(if ($gameId -eq 1) { '..\build' } else { "..\build\$($Game.ToLower())" })
$fqbn   = 'esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CDCOnBoot=cdc,USBMode=hwcdc'
$neo    = Join-Path $env:USERPROFILE 'Documents\Arduino\libraries\Adafruit_NeoPixel'
$bin    = Join-Path $out 'Superman_S3MPU.ino.bin'

if (-not $NoBuild) {
    Write-Host "Building $Game..."
    & $cli compile --fqbn $fqbn --library $neo --build-property "compiler.cpp.extra_flags=-DGAME=$gameId" --output-dir $out $sketch
    if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
}
if (-not (Test-Path $bin)) { throw "No firmware file at $bin (build first)" }

Write-Host "Checking $Board..."
try {
    $info = Invoke-RestMethod -Uri "http://$Board/api/info" -TimeoutSec 8
    Write-Host "Board answers: $($info.ssid), firmware $($info.version)"
} catch {
    throw "No answer from http://$Board ($($_.Exception.Message)). Is the board on the same network?"
}

Write-Host ("Uploading {0:N0} KB..." -f ((Get-Item $bin).Length / 1KB))
$reply = & curl.exe -s -S --max-time 180 -F "fw=@$bin;type=application/octet-stream" "http://$Board/update"
Write-Host $reply
if ($reply -notmatch '"ok":true') { throw 'Update failed' }

Write-Host 'Waiting for the restart...'
Start-Sleep -Seconds 10
for ($i = 0; $i -lt 20; $i++) {
    try {
        $info = Invoke-RestMethod -Uri "http://$Board/api/info" -TimeoutSec 3
        Write-Host "Back up: firmware $($info.version)"
        exit 0
    } catch { Start-Sleep -Seconds 2 }
}
Write-Host 'The board has not answered yet; it may still be joining Wi-Fi. Check it on the phone page.'
