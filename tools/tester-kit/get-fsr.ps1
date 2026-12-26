# Fetches AMD's signed FSR files from AMD's own repository, at a fixed version, and checks them.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$player = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) 'player'
$from = '@URL@'
$files = @{
@FILES@
}
Write-Host 'This downloads two files from AMD''s GitHub page (GPUOpen-LibrariesAndSDKs/FidelityFX-SDK).'
Write-Host 'AMD''s licence is shown there in docs/license.md.'
if ((Read-Host 'Download them? (Y/N)') -notmatch '^[yY]') { exit }
try {
    foreach ($name in $files.Keys) {
        $temp = Join-Path $player ($name + '.part')
        Invoke-WebRequest -UseBasicParsing ($from + 'signedbin/' + $name) -OutFile $temp
        if ((Get-FileHash $temp -Algorithm SHA256).Hash -ne $files[$name]) {
            Remove-Item $temp
            throw "$name is not the file we expected; nothing was kept"
        }
        Move-Item -Force $temp (Join-Path $player $name)
    }
    Write-Host 'Done: FSR is ready.'
}
catch { Write-Host ('That did not work: ' + $_.Exception.Message) }
