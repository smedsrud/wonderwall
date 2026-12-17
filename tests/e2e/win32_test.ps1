# End-to-end test of WonderWall for Windows on a desktop session (CI runner or VM).
# Uses only notepad.exe, cmd.exe and the win32_probe helper. Failures are
# reported as GitHub annotations (::error::) so they are visible without logs.
param(
    [Parameter(Mandatory)] [string] $Spike,
    [Parameter(Mandatory)] [string] $Probe
)
$ErrorActionPreference = 'Stop'
$work = Join-Path $env:RUNNER_TEMP ("ww-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
if (-not $env:RUNNER_TEMP) { $work = Join-Path $env:TEMP ("ww-" + [guid]::NewGuid().ToString('N').Substring(0, 8)) }
New-Item -ItemType Directory -Path $work | Out-Null
$status = Join-Path $work 'status.txt'
$script:failures = 0

function Pass($what) { Write-Host "PASS: $what" }
function Fail($what) { Write-Host "::error title=Windows e2e::FAIL: $what"; $script:failures++ }

function Wait-For([string] $what, [scriptblock] $condition, [int] $seconds = 15) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        try { if (& $condition) { return $true } } catch { }
        Start-Sleep -Milliseconds 200
    }
    Write-Host "timeout waiting for: $what"
    return $false
}

function Probe { & $Probe @args }
function Rect($title) { (Probe rect $title) -join '' }
function Send($command) { & $Spike --send $command | Out-Null }
function StatusLine($id) { (Get-Content $status -ErrorAction SilentlyContinue) | Where-Object { $_ -like "cell $id *" } }

# Same rounding as the spike: fractions of the primary work area.
$wa = (Probe workarea) -split ' ' | ForEach-Object { [int]$_ }
$w = $wa[2] - $wa[0]; $h = $wa[3] - $wa[1]
function Edge([double] $f, [int] $origin, [int] $size) { $origin + [int][math]::Floor($f * $size + 0.5) }
function CellRect([double] $x, [double] $y, [double] $cw, [double] $ch) {
    "{0} {1} {2} {3}" -f (Edge $x $wa[0] $w), (Edge $y $wa[1] $h), (Edge ($x + $cw) $wa[0] $w), (Edge ($y + $ch) $wa[1] $h)
}
$expected = @{ 1 = (CellRect 0 0 0.5 1); 2 = (CellRect 0.5 0 0.5 0.5); 3 = (CellRect 0.5 0.5 0.5 0.5) }
Write-Host "work area: $($wa -join ' ')"

function Expect-Rect($title, $cell, $what) {
    $actual = Rect $title
    if ($actual -eq $expected[$cell]) { Pass $what } else { Fail "$what (expected '$($expected[$cell])', got '$actual')" }
}

foreach ($name in 'cell1', 'cell2', 'cell3', 'cell3b') { Set-Content -Path (Join-Path $work "$name.txt") -Value $name }
# Launcher-style cell: cmd starts two notepads and exits immediately.
$launcher = Join-Path $work 'launch3.cmd'
Set-Content -Path $launcher -Encoding ascii -Value @(
    '@echo off',
    "start `"`" notepad.exe `"$work\cell3.txt`"",
    'ping -n 2 127.0.0.1 >nul',
    "start `"`" notepad.exe `"$work\cell3b.txt`""
)

function New-Profile([string] $path, [object[]] $apps) {
    $layout = [ordered]@{
        version = 1; rowWeights = @(1, 1); columnWeights = @(1, 1)
        cells = @(
            [ordered]@{ id = 1; row = 0; column = 0; rowSpan = 2; columnSpan = 1 },
            [ordered]@{ id = 2; row = 0; column = 1; rowSpan = 1; columnSpan = 1 },
            [ordered]@{ id = 3; row = 1; column = 1; rowSpan = 1; columnSpan = 1 })
    }
    $profileObject = [ordered]@{ version = 1; restart = $true; layout = $layout; apps = $apps }
    # ConvertTo-Json escapes the backslashes in Windows paths correctly.
    [IO.File]::WriteAllText($path, ($profileObject | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))
}

$profilePath = Join-Path $work 'profile.json'
New-Profile $profilePath @(
    [ordered]@{ cell = 1; name = 'Notepad 1'; command = @('notepad.exe', "$work\cell1.txt") },
    [ordered]@{ cell = 2; name = 'Notepad 2'; command = @('notepad.exe', "$work\cell2.txt") },
    [ordered]@{ cell = 3; name = 'Launcher'; command = @('cmd.exe', '/c', $launcher) }
)

Write-Host '--- invalid profile: safe default, never a black screen'
$bad = Join-Path $work 'bad.json'
[IO.File]::WriteAllText($bad, '{"version":1,"layout":{"version":1,"rowWeights":[1],"columnWeights":[1],"cells":[{"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1}]},"apps":[{"cell":7,"command":["notepad.exe"]}]}')
$badStatus = Join-Path $work 'bad-status.txt'
$badProc = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $work 'bad.log') -ArgumentList @('--profile', "`"$bad`"", '--status', "`"$badStatus`"")
if (Wait-For 'default profile' { (Get-Content $badStatus -ErrorAction SilentlyContinue) -match '^profile default error=.*does not exist' }) {
    Pass 'invalid profile falls back to the safe default and says why'
} else { Fail "invalid profile falls back to the safe default ($(Get-Content $badStatus -Raw -ErrorAction SilentlyContinue))" }
Start-Sleep -Milliseconds 500
if (-not (Get-Process notepad -ErrorAction SilentlyContinue)) { Pass 'safe default starts no applications' } else { Fail 'safe default starts no applications' }
if (-not $badProc.HasExited) { Pass 'WonderWall keeps running with a broken profile' } else { Fail 'WonderWall keeps running with a broken profile' }
& $Spike --send quit | Out-Null
Wait-For 'bad exit' { $badProc.HasExited } | Out-Null
if (-not (Test-Path "$bad.last-good")) { Pass 'a broken profile is never stored as last-good' } else { Fail 'a broken profile is never stored as last-good' }

$log = Join-Path $work 'spike.log'
$proc = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError $log -ArgumentList @(
    '--profile', "`"$profilePath`"", '--status', "`"$status`"")

try {
    $ok = Wait-For 'all windows' { (Rect 'cell1') -ne 'none' -and (Rect 'cell2') -ne 'none' -and (Rect 'cell3 ') -ne 'none' -and (Rect 'cell3b') -ne 'none' }
    if (-not $ok) { Fail 'all four notepad windows appear' }
    Start-Sleep -Milliseconds 800

    Write-Host '--- placement'
    Expect-Rect 'cell1' 1 'cell 1 fills the left half'
    Expect-Rect 'cell2' 2 'cell 2 fills the top right'
    Expect-Rect 'cell3 ' 3 'cell 3 window from a launcher (cmd /c start) lands in cell 3'
    $r = (Rect 'cell3b') -split ' ' | ForEach-Object { [int]$_ }
    $c = $expected[3] -split ' ' | ForEach-Object { [int]$_ }
    if ($r[0] -ge $c[0] -and $r[1] -ge $c[1] -and $r[2] -le $c[2] -and $r[3] -le $c[3]) { Pass 'second window of cell 3 floats inside cell 3' }
    else { Fail "second window of cell 3 floats inside cell 3 (got $($r -join ' '), cell $($c -join ' '))" }
    if ((StatusLine 3) -like '*running*') { Pass 'cell 3 stays running after its launcher exited' } else { Fail "cell 3 stays running after its launcher exited ($(StatusLine 3))" }

    Write-Host '--- containment'
    Probe move 'cell2' 10 10 900 700 | Out-Null
    Start-Sleep -Milliseconds 600
    Expect-Rect 'cell2' 2 'application move/resize is overridden'
    Probe maximize 'cell1' | Out-Null
    Start-Sleep -Milliseconds 600
    Expect-Rect 'cell1' 1 'maximize stays inside the cell'
    Probe minimize 'cell1' | Out-Null
    Start-Sleep -Milliseconds 600
    Expect-Rect 'cell1' 1 'minimize is undone'

    Write-Host '--- STOY and F10'
    # Give cell 2 keyboard focus, so the typing check below is meaningful.
    $c2 = (Rect 'cell2') -split ' ' | ForEach-Object { [int]$_ }
    Probe click ([int](($c2[0] + $c2[2]) / 2)) ([int](($c2[1] + $c2[3]) / 2)) | Out-Null
    Start-Sleep -Milliseconds 300
    Send 'stoy on'
    if (Wait-For 'STOY on top' { (Probe top) -eq 'WonderWall scramble' }) { Pass 'STOY is topmost' } else { Fail "STOY is topmost (top: $(Probe top))" }
    Probe topmost 'cell2' | Out-Null
    Start-Sleep -Milliseconds 800
    if ((Probe top) -eq 'WonderWall scramble') { Pass 'STOY stays on top when an app makes itself topmost' } else { Fail "STOY stays on top when an app makes itself topmost (top: $(Probe top))" }
    Write-Host '--- STOY hardening'
    $popup = Start-Process -FilePath $Probe -ArgumentList @('popup', '3') -PassThru
    Start-Sleep -Milliseconds 1500
    $tops = @(1..5 | ForEach-Object { Start-Sleep -Milliseconds 230; Probe top })
    if (@($tops | Where-Object { $_ -ne 'WonderWall scramble' }).Count -eq 0) { Pass 'STOY stays above a topmost popup that raises itself again (5 samples)' } else { Fail "STOY stays above a topmost popup (tops: $($tops -join ', '))" }
    $popup.WaitForExit(5000) | Out-Null
    $before = (Probe count '*cell2')
    Probe type 'secret' | Out-Null
    Start-Sleep -Milliseconds 500
    if ([int](Probe count '*cell2') -eq [int]$before -and [int](Probe count '*cell') -eq 0) { Pass 'typing while STOY is on never reaches the hidden apps' } else { Fail 'typing while STOY is on never reaches the hidden apps' }
    Probe key 4 | Out-Null
    if (Wait-For 'scramble v4' { (Get-Content $status) -contains 'scramble on v4' }) { Pass 'the key 4 shows the text crawl while scrambled' } else { Fail "the key 4 shows the text crawl while scrambled (status: $((Get-Content $status) -match '^scramble'))" }
    if ((Probe top) -eq 'WonderWall scramble') { Pass 'the crawl stays on top' } else { Fail "the crawl stays on top (top: $(Probe top))" }
    Probe key 7 | Out-Null
    Probe key 0 | Out-Null
    if (Wait-For 'scramble static' { (Get-Content $status) -contains 'scramble on static' }) { Pass 'the key 0 is TV static again; 7 does nothing' } else { Fail 'the key 0 is TV static again' }
    Probe key F10 | Out-Null
    if (Wait-For 'STOY hidden' { (Probe top) -ne 'WonderWall scramble' -and (Get-Content $status) -contains 'scramble off' }) { Pass 'F10 removes STOY (recovery path)' } else { Fail 'F10 removes STOY (recovery path)' }
    if (Wait-For 'admin open' { (Get-Content $status) -contains 'admin open' }) { Pass 'F10 opens Admin View' } else { Fail 'F10 opens Admin View' }
    Probe key Escape | Out-Null
    Wait-For 'admin closed' { (Get-Content $status) -contains 'admin closed' } | Out-Null

    Write-Host '--- stop / start'
    $pid2 = [int](Probe pid 'cell2')
    Send 'stop 2'
    if (Wait-For 'cell 2 stopped' { (StatusLine 2) -like '*stopped*' }) { Pass 'stop marks cell 2 stopped' } else { Fail "stop marks cell 2 stopped ($(StatusLine 2))" }
    if (-not (Get-Process -Id $pid2 -ErrorAction SilentlyContinue)) { Pass 'cell 2 process is gone' } else { Fail 'cell 2 process is gone' }
    Send 'start 2'
    if (Wait-For 'cell 2 back' { (Rect 'cell2') -ne 'none' }) { Start-Sleep -Milliseconds 600; Expect-Rect 'cell2' 2 'restarted cell 2 returns to its cell' } else { Fail 'cell 2 starts again' }

    Write-Host '--- restart command'
    $pidBefore = [int](Probe pid 'cell2')
    Send 'restart 2'
    if (Wait-For 'cell 2 new process' { (StatusLine 2) -like '*running*' -and (Rect 'cell2') -ne 'none' -and [int](Probe pid 'cell2') -ne $pidBefore }) {
        Start-Sleep -Milliseconds 600
        Pass 'restart replaces the process of cell 2'
        Expect-Rect 'cell2' 2 'restarted cell 2 is back in its cell'
    } else { Fail "restart replaces the process of cell 2 ($(StatusLine 2))" }

    Write-Host '--- crash restart'
    Stop-Process -Id ([int](Probe pid 'cell1')) -Force
    if (Wait-For 'cell 1 restarted' { (StatusLine 1) -like '*running*restarts=1' -and (Rect 'cell1') -ne 'none' }) {
        Start-Sleep -Milliseconds 600
        Pass 'crashed cell 1 restarts automatically'
        Expect-Rect 'cell1' 1 'restarted cell 1 returns to its cell'
    } else { Fail "crashed cell 1 restarts automatically ($(StatusLine 1))" }

    Write-Host '--- process tree stop'
    $before = [int](Probe count 'cell3')
    Send 'stop 3'
    if (Wait-For 'cell 3 tree gone' { (StatusLine 3) -like '*stopped*' -and [int](Probe count 'cell3') -eq 0 }) { Pass "stopping cell 3 closes every window of its tree ($before)" }
    else { Fail "stopping cell 3 closes every window of its tree (before $before, after $(Probe count 'cell3'))" }

    Write-Host '--- shutdown'
    Send 'quit'
    if (Wait-For 'spike exit' { $proc.HasExited }) { Pass 'spike exits on quit' } else { Fail 'spike exits on quit' }
    if ([int](Probe count 'cell') -eq 0) { Pass 'shutdown stops all applications' } else { Fail "shutdown stops all applications ($(Probe count 'cell') left)" }

    Write-Host '--- watchdog: killing WonderWall kills its applications'
    $profile2 = Join-Path $work 'profile2.json'
    New-Profile $profile2 @([ordered]@{ cell = 1; command = @('notepad.exe', "$work\cell1.txt") })
    $proc2 = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $work 'spike2.log') -ArgumentList @(
        '--profile', "`"$profile2`"")
    if (Wait-For 'cell1 again' { (Rect 'cell1') -ne 'none' }) {
        Stop-Process -Id $proc2.Id -Force
        if (Wait-For 'apps gone' { [int](Probe count 'cell1') -eq 0 }) { Pass 'KILL_ON_JOB_CLOSE: apps die with WonderWall' } else { Fail 'KILL_ON_JOB_CLOSE: apps die with WonderWall' }
    } else { Fail 'second spike instance starts' }

    Write-Host '--- broken profile falls back to last-good'
    if ((Get-Content $profilePath -Raw) -eq (Get-Content "$profilePath.last-good" -Raw)) { Pass 'a profile that loads is kept as last-good' } else { Fail 'a profile that loads is kept as last-good' }
    [IO.File]::WriteAllText($profilePath, '{"version": 1, "layout": {')
    $lgStatus = Join-Path $work 'lg-status.txt'
    $lgProc = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $work 'lg.log') -ArgumentList @('--profile', "`"$profilePath`"", '--status', "`"$lgStatus`"")
    if (Wait-For 'last-good' { (Get-Content $lgStatus -ErrorAction SilentlyContinue) -match '^profile last-good error=.*JSON error' }) { Pass 'broken profile falls back to last-good and says why' }
    else { Fail "broken profile falls back to last-good ($(Get-Content $lgStatus -Raw -ErrorAction SilentlyContinue))" }
    if (Wait-For 'cell1 from last-good' { (Rect 'cell1') -ne 'none' }) { Start-Sleep -Milliseconds 600; Expect-Rect 'cell1' 1 'last-good layout and apps are restored' } else { Fail 'last-good layout and apps are restored' }
    & $Spike --send quit | Out-Null
    Wait-For 'lg exit' { $lgProc.HasExited } | Out-Null
    if ((Get-Content $profilePath -Raw) -eq '{"version": 1, "layout": {') { Pass 'the broken file is left for the operator' } else { Fail 'the broken file is left for the operator' }

    Write-Host '--- app catalog and allowlist'
    $catDir = Join-Path $work 'catalog'
    New-Item -ItemType Directory -Path $catDir | Out-Null
    Set-Content -Path (Join-Path $catDir 'catalog1.txt') -Value 'catalog1'
    Set-Content -Path (Join-Path $catDir 'sneaky.txt') -Value 'sneaky'
    $settingsObject = [ordered]@{ version = 1; allowCustomCommands = $false
        apps = @([ordered]@{ id = 'pad'; name = 'Notepad'; command = @('notepad.exe', "$catDir\catalog1.txt") }) }
    [IO.File]::WriteAllText((Join-Path $catDir 'settings.json'), ($settingsObject | ConvertTo-Json -Depth 6), [Text.UTF8Encoding]::new($false))
    $catProfile = Join-Path $catDir 'profile.json'
    New-Profile $catProfile @(
        [ordered]@{ cell = 1; app = 'pad' },
        [ordered]@{ cell = 2; command = @('notepad.exe', "$catDir\sneaky.txt") },
        [ordered]@{ cell = 3; app = 'ghost' })
    $catStatus = Join-Path $catDir 'status.txt'
    $catProc = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $catDir 'log.txt') -ArgumentList @('--profile', "`"$catProfile`"", '--status', "`"$catStatus`"")
    if (Wait-For 'catalog app' { (Rect 'catalog1') -ne 'none' }) { Start-Sleep -Milliseconds 600; Expect-Rect 'catalog1' 1 'catalog app (settings.json next to the profile) starts in its cell' } else { Fail 'catalog app starts' }
    $lines = Get-Content $catStatus
    if ($lines -match '^settings ok apps=1 custom=denied') { Pass 'settings are reported in the status' } else { Fail "settings are reported in the status ($($lines -join ' | '))" }
    if ($lines -match '^cell 2 failed.*not allowed') { Pass 'custom command is refused under the allowlist' } else { Fail "custom command is refused ($($lines -join ' | '))" }
    if ((Rect 'sneaky') -eq 'none') { Pass 'the refused program never starts' } else { Fail 'the refused program never starts' }
    if ($lines -match '^cell 3 failed.*not in the catalog') { Pass 'unknown catalog id is reported' } else { Fail "unknown catalog id is reported ($($lines -join ' | '))" }
    & $Spike --send quit | Out-Null
    Wait-For 'catalog exit' { $catProc.HasExited } | Out-Null

    [IO.File]::WriteAllText((Join-Path $catDir 'settings.json'), '{"version": 1, "apps": [')
    Remove-Item $catStatus -ErrorAction SilentlyContinue
    $catProc = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $catDir 'log2.txt') -ArgumentList @('--profile', "`"$catProfile`"", '--status', "`"$catStatus`"")
    Wait-For 'broken settings' { (Get-Content $catStatus -ErrorAction SilentlyContinue) -match '^settings broken' } | Out-Null
    Start-Sleep -Milliseconds 800
    if (((Get-Content $catStatus) -match '^settings broken') -and -not (Get-Process notepad -ErrorAction SilentlyContinue)) { Pass 'broken settings fail closed: nothing starts' }
    else { Fail "broken settings fail closed ($(Get-Content $catStatus -Raw))" }
    & $Spike --send quit | Out-Null
    Wait-For 'catalog exit 2' { $catProc.HasExited } | Out-Null

    Write-Host '--- missing program'
    $profile3 = Join-Path $work 'missing.json'
    New-Profile $profile3 @([ordered]@{ cell = 1; command = @('C:\does-not-exist\app.exe') })
    $status3 = Join-Path $work 'status3.txt'
    $proc3 = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $work 'spike3.log') -ArgumentList @(
        '--profile', "`"$profile3`"", '--status', "`"$status3`"")
    if (Wait-For 'error in status' { (Get-Content $status3 -Raw) -match 'error=.*\(2\)' }) {
        Pass "a missing program is reported in the status ($((Get-Content $status3) -match '^cell 1'))"
    } else { Fail "a missing program is reported in the status ($(Get-Content $status3 -Raw))" }
    if (Wait-For 'failed state' { (Get-Content $status3) -match '^cell 1 failed' } 30) { Pass 'a program that never starts ends as failed (crash-loop guard)' }
    else { Fail "a program that never starts ends as failed ($(Get-Content $status3 -Raw))" }
    Send 'quit'
    Wait-For 'spike 3 exit' { $proc3.HasExited } | Out-Null

    Write-Host '--- the clock is drawn on the wall, which is above the desktop'
    $clockDir = Join-Path $work 'clock'
    New-Item -ItemType Directory -Path $clockDir | Out-Null
    $clockProfile = Join-Path $clockDir 'profile.json'
    New-Profile $clockProfile @([ordered]@{ cell = 2; command = @('wonderwall:clock') })
    $clockStatus = Join-Path $clockDir 'status.txt'
    $clockProc = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $clockDir 'log.txt') -ArgumentList @('--profile', "`"$clockProfile`"", '--status', "`"$clockStatus`"")
    Wait-For 'clock running' { (Get-Content $clockStatus -ErrorAction SilentlyContinue) -match '^cell 2 running' } | Out-Null
    Start-Sleep -Seconds 1
    $c2 = $expected[2] -split ' ' | ForEach-Object { [int]$_ }
    $seen = Probe at ([int](($c2[0] + $c2[2]) / 2)) ([int](($c2[1] + $c2[3]) / 2))
    if ($seen -eq 'WonderWall wall') { Pass 'a clock cell shows the wall (not the desktop under it)' } else { Fail "a clock cell shows the wall (seen: '$seen')" }
    & $Spike --send quit | Out-Null
    Wait-For 'clock exit' { $clockProc.HasExited } | Out-Null

    Write-Host '--- remote configuration: wonderwall config and the command inbox (as over SSH)'
    $rdir = Join-Path $work 'remote'
    New-Item -ItemType Directory -Path $rdir | Out-Null
    foreach ($name in 'remoteA', 'remoteB') { Set-Content -Path (Join-Path $work "$name.txt") -Value $name }
    [ordered]@{ version = 1; allowCustomCommands = $false; apps = @(
        [ordered]@{ id = 'note-a'; name = 'A'; command = @('notepad.exe', "$work\remoteA.txt") },
        [ordered]@{ id = 'note-b'; name = 'B'; command = @('notepad.exe', "$work\remoteB.txt") }) } |
        ConvertTo-Json -Depth 6 | Set-Content -Path (Join-Path $rdir 'settings.json') -Encoding utf8NoBOM
    $rp = Join-Path $rdir 'profile.json'
    [ordered]@{ version = 1; restart = $true
        layout = [ordered]@{ version = 1; rowWeights = @(1); columnWeights = @(1)
            cells = @([ordered]@{ id = 1; row = 0; column = 0; rowSpan = 1; columnSpan = 1 }) }
        apps = @([ordered]@{ cell = 1; app = 'note-a' }) } |
        ConvertTo-Json -Depth 6 | Set-Content -Path $rp -Encoding utf8NoBOM
    $rstatus = Join-Path $rdir 'status.txt'
    $proc4 = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $rdir 'spike.log') -ArgumentList @(
        '--profile', "`"$rp`"", '--status', "`"$rstatus`"")
    if (Wait-For 'remote A' { (Rect 'remoteA') -ne 'none' }) { Pass 'the remote test profile starts' } else { Fail 'the remote test profile starts' }
    $show = (& $Spike --profile $rp config show) -join "`n"
    if ($LASTEXITCODE -eq 0 -and $show -like '*A (note-a)*') { Pass 'config show describes the layout' } else { Fail "config show describes the layout ($show)" }
    & $Spike --profile $rp config split 1 side-by-side | Out-Null
    $splitOk = $LASTEXITCODE -eq 0
    & $Spike --profile $rp config set-app 2 note-b | Out-Null
    if ($splitOk -and $LASTEXITCODE -eq 0) { Pass 'config split and set-app succeed' } else { Fail 'config split and set-app succeed' }
    if (Wait-For 'remote B' { (Rect 'remoteB') -ne 'none' -and (Get-Content $rstatus) -match '^cell 2 running' } 30) {
        Pass 'the running WonderWall applies the new profile (cell 2 runs the new app)'
    } else { Fail "the running WonderWall applies the new profile ($(Get-Content $rstatus -Raw))" }
    $before = Get-Content $rp -Raw
    & $Spike --profile $rp config set-app 2 nope 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0 -and (Get-Content $rp -Raw) -eq $before) { Pass 'an unknown app is refused and nothing is written' }
    else { Fail 'an unknown app is refused and nothing is written' }
    # A cell scrambled in the profile is covered all the time, with its own look.
    & $Spike --profile $rp config scramble 2 v4 | Out-Null
    if (Wait-For 'cell 2 scrambled' { (Get-Content $rstatus) -contains 'scrambled cells 2:v4' -and (Rect 'WonderWall scramble cell') -ne 'none' } 30) {
        Pass 'config scramble 2 v4 covers cell 2 with the text crawl'
    } else { Fail "config scramble 2 v4 covers cell 2 ($((Get-Content $rstatus) -match '^scramble'))" }
    & $Spike --profile $rp config scramble 2 off | Out-Null
    if (Wait-For 'cell 2 shown' { (Get-Content $rstatus) -contains 'scrambled cells none' -and (Rect 'WonderWall scramble cell') -eq 'none' -and (Get-Content $rstatus) -match '^cell 2 running' } 30) {
        Pass 'config scramble 2 off shows cell 2 again'
    } else { Fail 'config scramble 2 off shows cell 2 again' }
    # The inbox: what --send falls back to from another session (SSH).
    Add-Content -Path "$rp.commands" -Value 'stop 2'
    if (Wait-For 'cell 2 stopped by inbox' { (Get-Content $rstatus) -match '^cell 2 stopped' }) {
        Pass 'a command left in PROFILE.commands is run and removed'
    } else { Fail "a command left in PROFILE.commands is run ($(Get-Content $rstatus -Raw))" }
    if (-not (Test-Path "$rp.commands")) { Pass 'the inbox is emptied' } else { Fail 'the inbox is emptied' }
    Send 'quit'
    Wait-For 'remote exit' { -not (Get-Process -Name wonderwall -ErrorAction SilentlyContinue) } | Out-Null

    Write-Host '--- the wall: the clock app and logo.png in empty cells; --log'
    $wdir = Join-Path $work 'wall'
    New-Item -ItemType Directory -Path $wdir | Out-Null
    Copy-Item (Join-Path $PSScriptRoot '..\..\package\common\logo.png') (Join-Path $wdir 'logo.png')
    [ordered]@{ version = 1; allowCustomCommands = $false; apps = @(
        [ordered]@{ id = 'clock'; name = 'Clock'; command = @('wonderwall:clock') }) } |
        ConvertTo-Json -Depth 6 | Set-Content -Path (Join-Path $wdir 'settings.json') -Encoding utf8NoBOM
    $wp = Join-Path $wdir 'profile.json'
    [ordered]@{ version = 1; restart = $false
        layout = [ordered]@{ version = 1; rowWeights = @(1); columnWeights = @(1, 1)
            cells = @([ordered]@{ id = 1; row = 0; column = 0; rowSpan = 1; columnSpan = 1 },
                      [ordered]@{ id = 2; row = 0; column = 1; rowSpan = 1; columnSpan = 1 }) }
        apps = @([ordered]@{ cell = 1; app = 'clock' }) } |
        ConvertTo-Json -Depth 6 | Set-Content -Path $wp -Encoding utf8NoBOM
    $wstatus = Join-Path $wdir 'status.txt'
    $wlog = Join-Path $wdir 'ww.log'
    $proc5 = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $wdir 'spike.log') -ArgumentList @(
        '--profile', "`"$wp`"", '--status', "`"$wstatus`"", '--log', "`"$wlog`"")
    if (Wait-For 'clock running' { (Get-Content $wstatus -ErrorAction SilentlyContinue) -match '^cell 1 running' }) {
        Pass 'the clock cell runs without a process'
    } else { Fail "the clock cell runs without a process ($(Get-Content $wstatus -Raw))" }
    # The wall lies under every ordinary window: clear the desktop like Win+M does.
    (New-Object -ComObject Shell.Application).MinimizeAll()
    Start-Sleep -Seconds 2
    $mid = $wa[0] + [int](($wa[2] - $wa[0]) / 2)
    $white = [long](Probe near $wa[0] $wa[1] $mid $wa[3] 230 232 236 30)
    if ($white -gt 300) { Pass "the clock is drawn in its cell ($white white pixels)" } else { Fail "the clock is drawn in its cell ($white; on top: $(Probe at ($wa[0] + 50) ($wa[1] + 50)))" }
    $logo = [long](Probe far $mid $wa[1] $wa[2] $wa[3] 24 26 30 60)
    if ($logo -gt 2000) { Pass "the empty cell shows logo.png ($logo pixels)" } else { Fail "the empty cell shows logo.png ($logo)" }
    $edge = [long](Probe far $mid $wa[1] $wa[2] ($wa[1] + 100) 24 26 30 60)
    if ($edge -lt 50) { Pass 'the logo is centred, the cell edge is plain' } else { Fail "the logo is centred ($edge pixels at the edge; on top: $(Probe at ($mid + 50) ($wa[1] + 50)))" }
    Send 'stoy on'
    Start-Sleep -Milliseconds 500
    $noise = Probe noise $wa[0] $wa[1] $wa[2] $wa[3]
    if ($LASTEXITCODE -eq 0) { Pass "STOY shows moving TV static, not a black screen ($noise)" } else { Fail "STOY shows moving TV static ($noise)" }
    Send 'stoy off'
    Send 'stop 1'
    if (Wait-For 'clock stopped' { (Get-Content $wstatus) -match '^cell 1 stopped' }) { Pass 'stop turns the clock off' } else { Fail 'stop turns the clock off' }
    if ((Get-Content $wlog -ErrorAction SilentlyContinue) -match '^\d{4}-\d\d-\d\dT[\d:]{8}Z cell 1: showing the clock') {
        Pass '--log writes time-stamped lines to the file'
    } else { Fail "--log writes time-stamped lines to the file ($(Get-Content $wlog -Raw -ErrorAction SilentlyContinue))" }
    Send 'quit'
    Wait-For 'wall exit' { $proc5.HasExited } | Out-Null

    Write-Host '--- the news app: a ticker in a low cell, a carousel in a big one (file:// feed; WinHTTP for http)'
    $ndir = Join-Path $work 'news'
    New-Item -ItemType Directory -Path $ndir | Out-Null
    $feed = Join-Path $ndir 'feed.rss'
    @'
<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0"><channel><title>Test news</title>
<item><title>First headline on the wall</title><description>A summary of the first story.</description></item>
<item><title>Second headline</title><description>And the second one.</description></item>
</channel></rss>
'@ | Set-Content -Path $feed -Encoding utf8NoBOM
    $feedUrl = 'file:///' + ($feed -replace '\\', '/')
    [ordered]@{ version = 1; allowCustomCommands = $false; apps = @(
        [ordered]@{ id = 'ticker'; name = 'Ticker'; command = @('wonderwall:rss', $feedUrl) },
        [ordered]@{ id = 'news'; name = 'News'; command = @('wonderwall:rss', $feedUrl, 'http://127.0.0.1:9/feed') }) } |
        ConvertTo-Json -Depth 6 | Set-Content -Path (Join-Path $ndir 'settings.json') -Encoding utf8NoBOM
    $np = Join-Path $ndir 'profile.json'
    [ordered]@{ version = 1; restart = $false
        layout = [ordered]@{ version = 1; rowWeights = @(1, 7); columnWeights = @(1)
            cells = @([ordered]@{ id = 1; row = 0; column = 0; rowSpan = 1; columnSpan = 1 },
                      [ordered]@{ id = 2; row = 1; column = 0; rowSpan = 1; columnSpan = 1 }) }
        apps = @([ordered]@{ cell = 1; app = 'ticker' }, [ordered]@{ cell = 2; app = 'news' }) } |
        ConvertTo-Json -Depth 6 | Set-Content -Path $np -Encoding utf8NoBOM
    $nstatus = Join-Path $ndir 'status.txt'
    $nlog = Join-Path $ndir 'ww.log'
    $proc6 = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $ndir 'spike.log') -ArgumentList @(
        '--profile', "`"$np`"", '--status', "`"$nstatus`"", '--log', "`"$nlog`"")
    if (Wait-For 'ticker items' { (Get-Content $nstatus -ErrorAction SilentlyContinue) -match '^ticker 1 items=2' }) {
        Pass 'the ticker cell reads its feed'
    } else { Fail "the ticker cell reads its feed ($((Get-Content $nstatus -ErrorAction SilentlyContinue) -match '^ticker'))" }
    if (Wait-For 'carousel items' { (Get-Content $nstatus -ErrorAction SilentlyContinue) -match '^ticker 2 items=2' }) {
        Pass 'the carousel cell reads its feed'
    } else { Fail "the carousel cell reads its feed ($((Get-Content $nstatus -ErrorAction SilentlyContinue) -match '^ticker'))" }
    (New-Object -ComObject Shell.Application).MinimizeAll()
    Start-Sleep -Seconds 1
    $split = $wa[1] + [int](($wa[3] - $wa[1]) / 8)
    $strip = [long](Probe far $wa[0] $wa[1] $wa[2] $split 24 26 30 60)
    if ($strip -gt 100) { Pass "the ticker shows headlines ($strip pixels)" } else { Fail "the ticker shows headlines ($strip; on top: $(Probe at ($wa[0] + 50) ($wa[1] + 20)))" }
    $big = [long](Probe far $wa[0] ($split + 2) $wa[2] $wa[3] 24 26 30 60)
    if ($big -gt 500) { Pass "the carousel shows a story ($big pixels)" } else { Fail "the carousel shows a story ($big)" }
    if (Wait-For 'http answer' { (Get-Content $nlog -ErrorAction SilentlyContinue) -match 'feed http://127.0.0.1:9/feed: ' }) {
        Pass 'an http feed is fetched by WinHTTP and a failure is logged'
    } else { Fail 'an http feed is fetched by WinHTTP and a failure is logged' }
    Send 'stop 1'
    if (Wait-For 'ticker stopped' { $s = Get-Content $nstatus; ($s -match '^cell 1 stopped') -and -not ($s -match '^ticker 1') }) {
        Pass 'stop turns the ticker off'
    } else { Fail 'stop turns the ticker off' }
    Send 'quit'
    Wait-For 'news exit' { $proc6.HasExited } | Out-Null
}
finally {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
    Get-Process notepad -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Write-Host '--- spike log'
    Get-Content $log -ErrorAction SilentlyContinue
}

if ($script:failures -gt 0) {
    Write-Host "::error title=Windows e2e::$($script:failures) check(s) failed"
    exit 1
}
Write-Host '::notice title=Windows e2e::all checks passed'
