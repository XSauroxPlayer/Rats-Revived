# Builds the playable release: the game files from the original installer plus our winmm.dll, settings, help
# pages and readme.
# Usage: powershell -ExecutionPolicy Bypass -File tools/make_dist.ps1 [-Setup "path\to\Rats! 3.0 Setup FULL PC-game.exe"]
# Writes dist\Rats\ and dist\Rats-Revived.zip. Needs 7-Zip, Python 3, innoextract and Visual Studio 2022 (C++).
param([string]$Setup = "")
$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root "dist"
$game = Join-Path $dist "Rats"
$zip = Join-Path $dist "Rats-Revived.zip"
$sevenZip = "$env:ProgramFiles\7-Zip\7z.exe"
if (-not (Test-Path $sevenZip)) { throw "7-Zip not found: $sevenZip" }
if (-not $Setup) { $Setup = Join-Path $root "Rats! 3.0 Setup FULL PC-game.exe" }

& (Join-Path $root "build.bat")
if ($LASTEXITCODE) { throw "build failed" }

Remove-Item $dist -Recurse -Force -ErrorAction SilentlyContinue
python -I (Join-Path $root "tools\build.py") --setup $Setup --out $game
if ($LASTEXITCODE) { throw "building the game folder failed" }

& $sevenZip a -tzip -mx=9 $zip $game | Out-Null
if ($LASTEXITCODE) { throw "zip failed" }
$hash = (Get-FileHash $zip -Algorithm SHA256).Hash
Write-Output "$zip ($([math]::Round((Get-Item $zip).Length / 1KB)) KB), SHA-256 $hash"
