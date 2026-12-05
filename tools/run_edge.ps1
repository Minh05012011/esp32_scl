# Khoi dong Edge headless voi CDP de test trang player truoc khi dung tren dien thoai.
#   powershell -File tools/run_edge.ps1
$edge = "C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
$prof = "$env:TEMP\scprobe-profile"
New-Item -ItemType Directory -Force -Path $prof | Out-Null
Get-Process msedge -ErrorAction SilentlyContinue |
  Where-Object { $_.MainWindowTitle -eq "" -and $_.Path -eq $edge } |
  ForEach-Object { }
Start-Process -FilePath $edge -ArgumentList @(
  '--headless=new', '--remote-debugging-port=9222', "--user-data-dir=$prof",
  '--no-first-run', '--no-default-browser-check', '--disable-gpu',
  '--autoplay-policy=no-user-gesture-required', 'about:blank'
) -WindowStyle Hidden
Start-Sleep -Seconds 3
try {
  (Invoke-WebRequest "http://127.0.0.1:9222/json/version" -UseBasicParsing -TimeoutSec 5).Content | Select-String Browser
} catch { "CDP khong len: $($_.Exception.Message)" }
