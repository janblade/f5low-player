# Run once after cloning:  powershell -ExecutionPolicy Bypass -File setup.ps1
# Turns on the checks before each commit and push, hides your e-mail address in commits, and says what is missing.
# It changes the settings of this folder's git only and installs nothing.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$missing = 0
function Need($name, $found, $how) {
    if ($found) { Write-Host "  ok       $name" } else { Write-Host "  MISSING  $name : $how"; $script:missing++ }
}
function Has($program) { [bool](Get-Command $program -ErrorAction SilentlyContinue) }

Need 'Git' (Has git) 'https://git-scm.com'
Need 'GitHub CLI' (Has gh) 'https://cli.github.com'
Need 'Python 3' ((Has python) -and ((cmd /c "python --version 2>&1") -like 'Python 3*')) 'https://python.org (tick "Add python.exe to PATH")'
$find = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = if (Test-Path $find) { & $find -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
Need 'Visual Studio with C++' ([bool]$vs) 'Visual Studio 2022 Community, tick "Desktop development with C++"'
Need 'vcpkg (VCPKG_ROOT)' ($env:VCPKG_ROOT -and (Test-Path "$env:VCPKG_ROOT\vcpkg.exe")) 'see CONTRIBUTING.md, "Once"'
if (-not (Has git)) { exit 1 }

git config core.hooksPath .githooks
Write-Host '  ok       checks before each commit and push are on'
$signedIn = $false
if (Has gh) {
    cmd /c "gh auth status >nul 2>&1"
    $signedIn = $LASTEXITCODE -eq 0
}
if ($signedIn) {
    $me = gh api user | ConvertFrom-Json
    git config user.name $me.login
    git config user.email "$($me.id)+$($me.login)@users.noreply.github.com"
    Write-Host "  ok       commits here are signed $($me.login), with GitHub's private address"
} else {
    Need 'GitHub sign-in' $false 'run: gh auth login   then run setup.ps1 again'
}
if ($missing) { Write-Host "`n$missing thing(s) to do, then run setup.ps1 again."; exit 1 }
Write-Host "`nReady. Next:  python tools/fetch_deps.py   then   .\build.ps1"
