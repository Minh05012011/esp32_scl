#requires -Version 5.1
<#
  build.ps1 - compile / upload / monitor the SoundCloud ESP32 firmware
  usage:
    .\build.ps1 compile
    .\build.ps1 upload
    .\build.ps1 all
    .\build.ps1 monitor
#>
param(
  [ValidateSet('compile','upload','all','monitor','info')]
  [string]$Action = 'compile',
  [string]$Port = 'COM15'
)

$ErrorActionPreference = 'Stop'

$CLI = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
if (-not (Test-Path $CLI)) { throw "arduino-cli not found at $CLI" }

# esp32s3 = S3FH4R2 4MB flash + 2MB QSPI PSRAM, native USB CDC
$FQBN = 'esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,FlashSize=4M,FlashMode=qio,PartitionScheme=huge_app,PSRAM=enabled,CPUFreq=240,UploadSpeed=921600,UploadMode=default,JTAGAdapter=default,DebugLevel=none'

$Root   = Split-Path -Parent $MyInvocation.MyCommand.Path
$Sketch = Join-Path $Root 'firmware/SCPlayer'
$Build  = Join-Path $Root '.build'

if ($Action -eq 'info') {
  & $CLI board details -b $FQBN | Select-String -Pattern 'FQBN|Option|PSRAM|FlashSize|Partition'
  exit 0
}

if ($Action -eq 'compile' -or $Action -eq 'all') {
  Write-Host "== compile $Sketch" -ForegroundColor Cyan
  & $CLI compile --fqbn $FQBN --build-path $Build --warnings default $Sketch
  if ($LASTEXITCODE -ne 0) { throw "compile failed ($LASTEXITCODE)" }
}

if ($Action -eq 'upload' -or $Action -eq 'all') {
  Write-Host "== upload -> $Port" -ForegroundColor Cyan
  & $CLI compile --fqbn $FQBN --build-path $Build --upload -p $Port $Sketch
  if ($LASTEXITCODE -ne 0) { throw "upload failed ($LASTEXITCODE)" }
  # esptool leaves the chip in ROM download mode after the RTS reset, so boot the
  # app explicitly with a watchdog reset (that one does not touch IO0/DTR).
  $ET = "$env:LOCALAPPDATA\Arduino15\packages\esp32\tools\esptool_py\5.3.1\esptool.exe"
  if (Test-Path $ET) {
    Write-Host "== boot app (watchdog reset)" -ForegroundColor Cyan
    & $ET -p $Port --before no-reset --after watchdog-reset chip-id 2>&1 | Out-Null
  }
}

if ($Action -eq 'monitor') {
  & $CLI monitor -p $Port -c "baudrate=115200"
}

Write-Host "ok: $Action" -ForegroundColor Green
