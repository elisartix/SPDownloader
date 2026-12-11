#Requires -Version 5.1
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $root 'build'

Write-Host "Configuring..." -ForegroundColor Cyan
cmake -S $root -B $build -G "Visual Studio 17 2022" -A x64
if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }

Write-Host "Building..." -ForegroundColor Cyan
cmake --build $build --config Release -- /m
if ($LASTEXITCODE -ne 0) { throw "cmake build failed" }

$exe = Join-Path $build 'Release\SPDownloader.exe'
Write-Host "Built: $exe" -ForegroundColor Green
