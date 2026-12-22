# Admin View on Windows, driven like an operator: real clicks and keys
# (SendInput) on the CI desktop session.
param(
    [Parameter(Mandatory)] [string] $Spike,
    [Parameter(Mandatory)] [string] $Probe
)
$ErrorActionPreference = 'Stop'
$base = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { $env:TEMP }
$work = Join-Path $base ("wwa-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $work | Out-Null
$status = Join-Path $work 'status.txt'
$script:failures = 0
function Pass($what) { Write-Host "PASS: $what" }
function Fail($what) { Write-Host "::error title=Windows Admin View::FAIL: $what"; $script:failures++ }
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
function Lines { Get-Content $status -ErrorAction SilentlyContinue }
function Has($pattern) { [bool]((Lines) -match $pattern) }
function Centre($kind, $id) {
    foreach ($line in Lines) {
        $f = $line -split ' '
        if ($f.Count -ge 6 -and $f[0] -eq $kind -and $f[1] -eq $id) {
            return @(([int]$f[2] + [int]([int]$f[4] / 2)), ([int]$f[3] + [int]([int]$f[5] / 2)))
        }
    }
    return $null
}
function Click($kind, $id) {
    $c = Centre $kind $id
    if (-not $c) { Fail "Admin View shows $kind '$id'"; return }
    Probe click $c[0] $c[1] | Out-Null
    Start-Sleep -Milliseconds 400
}
function CellRect($id) {
    foreach ($line in Lines) { $f = $line -split ' '; if ($f[0] -eq 'cellrect' -and $f[1] -eq "$id") { return @([int]$f[2], [int]$f[3], [int]$f[4], [int]$f[5]) } }
    return $null
}
function Rect($title) { (Probe rect $title) -join '' }

foreach ($n in 'one', 'two') { Set-Content -Path (Join-Path $work "pad-$n.txt") -Value $n }
$settings = [ordered]@{ version = 1; allowCustomCommands = $false; adminPin = $false; apps = @(
    [ordered]@{ id = 'pad1'; name = 'Notepad one'; command = @('notepad.exe', "$work\pad-one.txt") },
    [ordered]@{ id = 'pad2'; name = 'Notepad two'; command = @('notepad.exe', "$work\pad-two.txt") }) }
# More apps than the panel has room for: the list must scroll.
$settings.apps += 1..40 | ForEach-Object { [ordered]@{ id = "filler-$_"; name = "Filler $_"; command = @('notepad.exe') } }
[IO.File]::WriteAllText((Join-Path $work 'settings.json'), ($settings | ConvertTo-Json -Depth 6), [Text.UTF8Encoding]::new($false))
$layout = [ordered]@{ version = 1; rowWeights = @(1, 1); columnWeights = @(1, 1)
    cells = @(
        [ordered]@{ id = 1; row = 0; column = 0; rowSpan = 2; columnSpan = 1 },
        [ordered]@{ id = 2; row = 0; column = 1; rowSpan = 1; columnSpan = 1 },
        [ordered]@{ id = 3; row = 1; column = 1; rowSpan = 1; columnSpan = 1 }) }
$profilePath = Join-Path $work 'profile.json'
[IO.File]::WriteAllText($profilePath, ([ordered]@{ version = 1; restart = $true; layout = $layout; apps = @([ordered]@{ cell = 1; app = 'pad1' }) } | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))

$log = Join-Path $work 'ww.log'
$proc = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError $log -ArgumentList @('--profile', "`"$profilePath`"", '--status', "`"$status`"")
try {
    Wait-For 'pad one' { (Rect 'pad-one') -ne 'none' } | Out-Null

    Write-Host '--- F10 opens Admin View'
    Probe key F10 | Out-Null
    if (Wait-For 'admin open' { Has '^admin open' }) { Pass 'F10 opens Admin View' } else { Fail 'F10 opens Admin View' }
    Start-Sleep -Milliseconds 500
    if ((Probe top) -eq 'WonderWall Admin View') { Pass 'Admin View is on top of the applications' } else { Fail "Admin View is on top (top: $(Probe top))" }

    Write-Host '--- the mouse wheel scrolls a long app list'
    $listAt = Centre button 'app:pad1'
    function Wheel([int] $notches) { Probe wheel $listAt[0] $listAt[1] $notches | Out-Null; Start-Sleep -Milliseconds 400 }
    if ((Has '^button app:pad1 ') -and -not (Has '^button app:filler-40 ')) { Pass 'a long app list shows its top' } else { Fail 'a long app list shows its top' }
    Wheel 3
    if (-not (Has '^button app: ') -and -not (Has '^button app:pad1 ') -and (Has '^button app:filler-1 ')) { Pass 'the wheel scrolls the list down' } else { Fail "the wheel scrolls the list down ($(((Lines) -match '^button app:').Count) app rows)" }
    Wheel 60
    if (Has '^button app:filler-40 ') { Pass 'the last app can be scrolled to' } else { Fail 'the last app can be scrolled to' }
    Wheel -60
    if (Has '^button app: ') { Pass 'the wheel scrolls back to the top' } else { Fail 'the wheel scrolls back to the top' }

    Write-Host '--- choose an app for cell 2 and save'
    Click cellrect 2
    Click button 'app:pad2'
    if (Has '^message Cell 2 will run Notepad two') { Pass 'clicking a catalog app assigns it to the selected cell' } else { Fail "clicking a catalog app assigns it ($((Lines) -match '^message'))" }
    Click button save
    if (Wait-For 'pad two' { (Rect 'pad-two') -ne 'none' } 30) {
        Start-Sleep -Seconds 1
        Pass 'after Save the new app runs (WonderWall restarted with the new layout)'
    } else { Fail "after Save the new app runs ($(Get-Content $log -Tail 5))" }
    $saved = Get-Content $profilePath -Raw
    if ($saved -match '"app": "pad2"') { Pass 'the profile on disk refers to the catalog app' } else { Fail 'the profile on disk refers to the catalog app' }
    if (Wait-For 'admin closed' { Has '^admin closed' }) { Pass 'Admin View is closed after the restart' } else { Fail 'Admin View is closed after the restart' }

    Write-Host '--- drag the grid line'
    Probe key F10 | Out-Null
    Wait-For 'admin open' { Has '^admin open' } | Out-Null
    $r1 = CellRect 1
    $lineX = $r1[0] + $r1[2]; $lineY = $r1[1] + [int]($r1[3] / 2)
    Probe drag $lineX $lineY ($lineX + 120) $lineY | Out-Null
    Start-Sleep -Milliseconds 500
    $r1b = CellRect 1
    if ($r1b[2] -gt $r1[2] + 100) { Pass "dragging the grid line widens cell 1 in the preview ($($r1[2]) -> $($r1b[2]))" } else { Fail "dragging the grid line widens cell 1 ($($r1[2]) -> $($r1b[2]))" }

    Write-Host '--- unsaved changes are not lost by accident'
    Probe key Escape | Out-Null
    Start-Sleep -Milliseconds 400
    if ((Has '^admin open') -and (Has '^message Unsaved changes')) { Pass 'Esc with unsaved changes asks first' } else { Fail "Esc with unsaved changes asks first ($((Lines) -match '^message|^admin'))" }
    Probe key Escape | Out-Null
    if (Wait-For 'closed' { Has '^admin closed' } 5) { Pass 'a second Esc closes without saving' } else { Fail 'a second Esc closes without saving' }
    if ((Get-Content $profilePath -Raw) -eq $saved) { Pass 'the discarded change did not touch the profile' } else { Fail 'the discarded change did not touch the profile' }

    Write-Host '--- Admin View while scrambled'
    Probe key F9 | Out-Null
    Wait-For 'scrambled' { Has '^scramble on' } 5 | Out-Null
    Probe key F10 | Out-Null
    Wait-For 'admin open' { Has '^admin open' } 5 | Out-Null
    Probe key Escape | Out-Null
    if ((Wait-For 'closed' { Has '^admin closed' } 5) -and (Has '^scramble on')) { Pass 'Admin View opened while scrambled asks first; Esc keeps it scrambled' }
    else { Fail "Esc keeps it scrambled ($((Lines) -match '^admin|^scramble '))" }
    Probe key F10 | Out-Null
    Wait-For 'admin open' { Has '^admin open' } 5 | Out-Null
    Probe key Return | Out-Null
    Start-Sleep -Milliseconds 400
    if (Has '^scramble off') { Pass 'Enter opens Admin View, unscrambled while it is open' } else { Fail 'Enter opens Admin View unscrambled' }
    Probe key Escape | Out-Null
    Wait-For 'closed' { Has '^admin closed' } 5 | Out-Null
    if (Has '^scramble on') { Pass 'closing Admin View scrambles again' } else { Fail "closing Admin View scrambles again ($((Lines) -match '^scramble '))" }
    Probe key F9 | Out-Null
    Wait-For 'unscrambled' { Has '^scramble off' } 5 | Out-Null

    & $Spike --send quit | Out-Null
    Start-Sleep -Seconds 2

    Write-Host '--- a broken profile opens Admin View by itself'
    $brokenDir = Join-Path $work 'broken'
    New-Item -ItemType Directory -Path $brokenDir | Out-Null
    Copy-Item (Join-Path $work 'settings.json') (Join-Path $brokenDir 'settings.json')
    $brokenProfile = Join-Path $brokenDir 'profile.json'
    [IO.File]::WriteAllText($brokenProfile, '{"version": 1, "layout": ')
    Remove-Item $status -ErrorAction SilentlyContinue
    $proc = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $work 'broken.log') -ArgumentList @('--profile', "`"$brokenProfile`"", '--status', "`"$status`"")
    if (Wait-For 'admin open' { Has '^admin open' }) { Pass 'Admin View opens automatically for a broken profile' } else { Fail 'Admin View opens automatically for a broken profile' }
    Click button 'app:pad1'
    Click button save
    if (Wait-For 'repaired' { (Rect 'pad-one') -ne 'none' } 30) { Pass 'the operator repairs the profile from Admin View' } else { Fail 'the operator repairs the profile from Admin View' }
    if ((Get-Content $brokenProfile -Raw) -match '"app": "pad1"') { Pass 'the repaired profile is saved' } else { Fail 'the repaired profile is saved' }
    & $Spike --send quit | Out-Null
    Start-Sleep -Seconds 2
}
finally {
    Get-Process notepad -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Get-Process wonderwall -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    foreach ($f in Get-ChildItem $work -Filter *.log) { Write-Host "--- $($f.Name)"; Get-Content $f.FullName -Tail 15 }
}
if ($script:failures -gt 0) { Write-Host "::error title=Windows Admin View::$($script:failures) check(s) failed"; exit 1 }
Write-Host '::notice title=Windows Admin View::all Admin View checks passed'
