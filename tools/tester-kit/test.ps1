# Measures the frame generators on this computer and writes result.txt. Each measurement is a program of its own with a
# time limit: one that crashes or hangs costs only its own line.
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$program = Join-Path $here 'player'
$bench = Join-Path $program 'f5bench.exe'
$result = Join-Path $here 'result.txt'
$out = Join-Path $here 'out.tmp'
$err = Join-Path $here 'err.tmp'

# Nobody's name or folder goes into the result
function Hide-Private([string]$text) {
    foreach ($pair in @(@($here, '<kit>'), @($env:USERPROFILE, '<user folder>'), @($env:COMPUTERNAME, '<computer>'), @($env:USERNAME, '<user>'))) {
        if ($pair[0] -and $pair[0].Length -gt 2) { $text = $text -replace [regex]::Escape($pair[0]), $pair[1] }
    }
    $text
}
function Write-Result([string]$text) {
    [IO.File]::AppendAllText($result, (Hide-Private $text) + "`r`n", (New-Object Text.UTF8Encoding $false))
}
function Invoke-Bench([string]$arguments, [int]$seconds) {
    $p = Start-Process -FilePath $bench -ArgumentList $arguments -WorkingDirectory $program -NoNewWindow -PassThru `
        -RedirectStandardOutput $out -RedirectStandardError $err
    $null = $p.Handle # else the exit code is lost
    $ended = $p.WaitForExit($seconds * 1000)
    if (-not $ended) { $p.Kill(); $null = $p.WaitForExit(5000) }
    $text = ((@(Get-Content $out) + @(Get-Content $err)) -join "`r`n").Trim()
    $how = if (-not $ended) { "TIMED OUT after $seconds s" } elseif ($p.ExitCode -ne 0) { 'FAILED, code 0x{0:X8}' -f $p.ExitCode } else { '' }
    [pscustomobject]@{ Text = $text; How = $how }
}

if (-not (Test-Path $bench)) {
    Write-Host 'Please unpack the whole zip first, then start test.cmd from the unpacked folder.'
    exit 1
}
Set-Content $result $null
Write-Result "F5Low Player tester kit, result format 1"
Write-Host 'Looking at this computer...'
$info = Invoke-Bench 'info' 60
Write-Result ($info.Text + "`r`n" + $info.How)

$tests = @()
foreach ($maker in 'tensor', 'intel') {
    foreach ($count in 1, 5) { $tests += "square $maker $count" }
    foreach ($size in '1280 720', '1920 1080', '2560 1440') {
        foreach ($count in 1, 3, 5) { $tests += "speed $maker $count $size 25 3" }
    }
}
if (Test-Path (Join-Path $program 'amd_fidelityfx_loader_dx12.dll')) {
    $tests += 'square fsr 1'
    foreach ($size in '1280 720', '1920 1080', '2560 1440') { $tests += "speed fsr 1 $size 25 3" }
}
$n = 0
foreach ($test in $tests) {
    $n++
    Write-Host ("Test {0} of {1}: {2}" -f $n, $tests.Count, $test)
    $r = Invoke-Bench $test 40
    Write-Result "== $test"
    # a square a little off its place is a measurement, not a failure
    if ($r.How -and $r.Text -notmatch 'made frames measured') {
        # once more with the generator's own log
        $log = Join-Path $program 'f5low\f5low.log'
        if (Test-Path $log) { Remove-Item $log }
        $env:XEFG_CUDA_LOG = '1'
        $again = Invoke-Bench $test 40
        Remove-Item Env:XEFG_CUDA_LOG
        Write-Result ("{0}`r`n{1}`r`nagain: {2} {3}" -f $r.How, $r.Text, $again.How, $again.Text)
        if (Test-Path $log) {
            Write-Result ("log:`r`n" + ((Get-Content $log -Tail 40) -join "`r`n"))
            Remove-Item $log
        }
    }
    else { Write-Result ($r.Text -replace '(?m)^FAIL: ', 'off by more than 1 px: ') }
}
Remove-Item $out, $err -ErrorAction SilentlyContinue
Write-Result '== end'
Write-Host ''
Write-Host 'Done. Please send back the file result.txt from this folder.'
