# ScaleBridge32 – development environment setup (Windows, PowerShell 5+/7)
# Run in an elevated or normal PowerShell:  powershell -ExecutionPolicy Bypass -File scripts\setup-dev.ps1 [-Verify]
param([switch]$Verify)
$ErrorActionPreference = "Stop"
function Say($m) { Write-Host "==> $m" -ForegroundColor Cyan }

if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
  throw "winget not found. Install 'App Installer' from the Microsoft Store first."
}

Say "Installing Python, Git and GitHub CLI via winget"
winget install -e --id Python.Python.3.12 --accept-source-agreements --accept-package-agreements --silent
winget install -e --id Git.Git --silent
winget install -e --id GitHub.cli --silent
$env:Path = [Environment]::GetEnvironmentVariable("Path","Machine") + ";" + [Environment]::GetEnvironmentVariable("Path","User")

Say "Installing pipx and PlatformIO Core"
python -m pip install --user --upgrade pipx
python -m pipx ensurepath
python -m pipx install platformio 2>$null; if ($LASTEXITCODE -ne 0) { python -m pipx upgrade platformio }
$env:Path += ";$env:USERPROFILE\.local\bin"
pio --version

Write-Host ""
Write-Host "USB drivers: ESP32 classic dev boards use CP210x or CH340 USB-UART chips." -ForegroundColor Yellow
Write-Host "  CP210x: https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers"
Write-Host "  CH340 : https://www.wch-ic.com/downloads/CH341SER_EXE.html"
Write-Host "ESP32-C3/S3 boards using native USB (USB-Serial/JTAG) need no driver."

if ($Verify) {
  $tmp = Join-Path $env:TEMP ("sb32-smoke-" + [guid]::NewGuid())
  New-Item -ItemType Directory -Path "$tmp\src" | Out-Null
@"
[env]
platform = https://github.com/pioarduino/platform-espressif32/releases/download/stable/platform-espressif32.zip
framework = arduino
[env:esp32]
board = esp32dev
[env:esp32c3]
board = esp32-c3-devkitm-1
[env:esp32s3]
board = esp32-s3-devkitc-1
"@ | Set-Content "$tmp\platformio.ini"
  '#include <Arduino.h>
void setup(){Serial.begin(115200);}
void loop(){Serial.println("hello");delay(1000);}' | Set-Content "$tmp\src\main.cpp"
  Say "Building smoke-test project for all targets"
  pio run -d $tmp
  Remove-Item -Recurse -Force $tmp
}

Say "Connected devices:"
pio device list
