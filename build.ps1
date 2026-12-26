# Builds build\f5player.exe and the tests. Visual Studio is found by itself, or: -VsPath <its folder>
param([string]$VsPath, [string]$Config = 'Release')
$ErrorActionPreference = 'Stop'
$installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer'
if (-not $VsPath) {
    $find = Join-Path $installer 'vswhere.exe'
    if (Test-Path $find) {
        $VsPath = & $find -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    }
}
if (-not $VsPath) { throw 'Visual Studio 2022 with "Desktop development with C++" was not found. Install it, or give its folder: -VsPath' }
if (-not (Test-Path "$PSScriptRoot\deps\ffmpeg")) { throw 'The libraries are missing. Run first: python tools/fetch_deps.py' }
$env:PATH = "$installer;$env:PATH"
$ext = Join-Path $VsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake'
$bat = @"
@echo off
call "$VsPath\VC\Auxiliary\Build\vcvars64.bat" >nul
set "PATH=$ext\CMake\bin;$ext\Ninja;%PATH%"
cmake -S "$PSScriptRoot" -B "$PSScriptRoot\build" -G Ninja -DCMAKE_BUILD_TYPE=$Config || exit /b 1
cmake --build "$PSScriptRoot\build"
"@
New-Item -ItemType Directory -Force "$PSScriptRoot\build" | Out-Null
Set-Content "$PSScriptRoot\build\_build.bat" $bat -Encoding ascii
cmd /c "$PSScriptRoot\build\_build.bat"
exit $LASTEXITCODE
