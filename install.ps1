# Install Vow on Windows: puts the `vowc` command on your PATH. Safe to run again.
# Needs Python 3 and MinGW-w64 gcc (MSYS2 UCRT64: pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-sqlite3).
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$bin = Join-Path $here "bin"

if (-not (Get-Command python -ErrorAction SilentlyContinue)) {
    Write-Host "Vow needs Python 3: install it from python.org (tick 'Add to PATH'), then run this again."; exit 1
}
$gcc = Get-Command gcc -ErrorAction SilentlyContinue
if (-not $gcc -and (Test-Path "C:\msys64\ucrt64\bin\gcc.exe")) { $gccDir = "C:\msys64\ucrt64\bin" }
elseif (-not $gcc) {
    Write-Host "Vow needs gcc. Install MSYS2 from msys2.org, then in its UCRT64 shell run:"
    Write-Host "  pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-sqlite3"
    Write-Host "Then run this again."; exit 1
}

$path = [Environment]::GetEnvironmentVariable("Path", "User")
$parts = @($path -split ";" | Where-Object { $_ })
foreach ($d in @($bin, $gccDir)) {
    if ($d -and ($parts -notcontains $d)) { $parts += $d }
}
[Environment]::SetEnvironmentVariable("Path", ($parts -join ";"), "User")
Write-Host "Installed. Open a new terminal and run: vowc new hello"
