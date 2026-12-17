# Real browsers under WonderWall for Windows, on the CI desktop session.
#  1. Edge and Chrome, each with its own --user-data-dir, in two cells:
#     every window must land in its own cell; stop and crash restart work.
#  2. Two Edge cells sharing one profile: documents the single-instance trap
#     and checks that WonderWall warns about it.
# Browsers that are not installed are skipped, not failed.
param(
    [Parameter(Mandatory)] [string] $Spike,
    [Parameter(Mandatory)] [string] $Probe
)
$ErrorActionPreference = 'Stop'
$base = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { $env:TEMP }
$work = Join-Path $base ("wwb-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $work | Out-Null
$script:failures = 0
function Pass($what) { Write-Host "PASS: $what" }
function Fail($what) { Write-Host "::error title=Windows browsers::FAIL: $what"; $script:failures++ }
function Skip($what) { Write-Host "SKIP: $what" }
function Wait-For([string] $what, [scriptblock] $condition, [int] $seconds = 30) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        try { if (& $condition) { return $true } } catch { }
        Start-Sleep -Milliseconds 250
    }
    Write-Host "timeout waiting for: $what"
    return $false
}
function Probe { & $Probe @args }
function Rect($title) { (Probe rect $title) -join '' }

$wa = (Probe workarea) -split ' ' | ForEach-Object { [int]$_ }
$w = $wa[2] - $wa[0]; $h = $wa[3] - $wa[1]
function Edge([double] $f, [int] $origin, [int] $size) { $origin + [int][math]::Round($f * $size, [MidpointRounding]::AwayFromZero) }
$cell1 = "{0} {1} {2} {3}" -f $wa[0], $wa[1], (Edge 0.5 $wa[0] $w), $wa[3]
$cell2 = "{0} {1} {2} {3}" -f (Edge 0.5 $wa[0] $w), $wa[1], $wa[2], (Edge 0.5 $wa[1] $h)

function Expect-InCell($title, $expected, $what) {
    $actual = Rect $title
    if ($actual -eq $expected) { Pass $what } else { Fail "$what (expected '$expected', got '$actual')" }
}

$edge = @("${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe", "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
$chrome = @("$env:ProgramFiles\Google\Chrome\Application\chrome.exe", "${env:ProgramFiles(x86)}\Google\Chrome\Application\chrome.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
Write-Host "edge: $edge"; Write-Host "chrome: $chrome"

function Page($title) { "data:text/html,<title>$title</title><h1>$title</h1>" }
function Browser($exe, $title, $profileDir) {
    @($exe, '--no-first-run', '--no-default-browser-check', '--disable-features=msEdgeWelcomePage,msImplicitSignin',
      "--user-data-dir=$profileDir", "--app=$(Page $title)")
}
function Write-Profile($path, $apps, [bool] $restart = $true) {
    $layout = [ordered]@{ version = 1; rowWeights = @(1, 1); columnWeights = @(1, 1)
        cells = @(
            [ordered]@{ id = 1; row = 0; column = 0; rowSpan = 2; columnSpan = 1 },
            [ordered]@{ id = 2; row = 0; column = 1; rowSpan = 1; columnSpan = 1 },
            [ordered]@{ id = 3; row = 1; column = 1; rowSpan = 1; columnSpan = 1 }) }
    $p = [ordered]@{ version = 1; restart = $restart; layout = $layout; apps = $apps }
    [IO.File]::WriteAllText($path, ($p | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))
}
function Start-WW($profilePath, $name) {
    $status = Join-Path $work "$name-status.txt"
    $proc = Start-Process -FilePath $Spike -PassThru -NoNewWindow -RedirectStandardError (Join-Path $work "$name.log") -ArgumentList @('--profile', "`"$profilePath`"", '--status', "`"$status`"")
    return @{ Proc = $proc; Status = $status; Log = (Join-Path $work "$name.log") }
}
function Stop-WW($ww) {
    & $Spike --send quit | Out-Null
    Wait-For 'WonderWall exit' { $ww.Proc.HasExited } 20 | Out-Null
}
function StatusLine($ww, $id) { (Get-Content $ww.Status -ErrorAction SilentlyContinue) | Where-Object { $_ -like "cell $id *" } }

try {
    # Chrome by its bare name, found through App Paths like the package catalog does
    $second = if ($chrome) { 'chrome.exe' } else { $edge }
    if (-not $edge -or -not $second) {
        Skip 'Edge is not installed'
    } else {
        Write-Host '--- separate browser profiles: each window in its own cell'
        $sep = Join-Path $work 'separate.json'
        Write-Profile $sep @(
            [ordered]@{ cell = 1; command = (Browser $edge 'wwEdgeA' "$work\edge-a") },
            [ordered]@{ cell = 2; command = (Browser $second 'wwSecondB' "$work\second-b") })
        $ww = Start-WW $sep 'separate'
        if ((Wait-For 'edge A' { (Rect 'wwEdgeA') -ne 'none' } 60) -and (Wait-For 'second B' { (Rect 'wwSecondB') -ne 'none' } 60)) {
            Start-Sleep -Seconds 3
            Expect-InCell 'wwEdgeA' $cell1 'Edge (own profile) is placed in cell 1'
            Expect-InCell 'wwSecondB' $cell2 "$(Split-Path $second -Leaf) (own profile) is placed in cell 2"
        } else { Fail "browser windows appear ($(Get-Content $ww.Log -Tail 5))" }
        if ($chrome) {
            if ((Get-Content $ww.Log -Raw) -match 'chrome\.exe is ') { Pass 'a bare chrome.exe is found in App Paths' } else { Pass 'a bare chrome.exe is found on PATH' }
        }
        # Frames: the pixels across each edge of cell 2 (a white page). Inside the
        # cell they must be the page, not a line drawn by the browser or Windows.
        $c = $cell2 -split ' ' | ForEach-Object { [int]$_ }
        $mx = [int](($c[0] + $c[2]) / 2); $my = [int](($c[1] + $c[3]) / 2)
        $edges = [ordered]@{
            left   = (Probe pixels ($c[0] - 2) $my ($c[0] + 3) ($my + 1))
            right  = (Probe pixels ($c[2] - 3) $my ($c[2] + 2) ($my + 1))
            top    = (Probe pixels $mx ($c[1]) ($mx + 1) ($c[1] + 3))
            bottom = (Probe pixels $mx ($c[3] - 3) ($mx + 1) ($c[3] + 2)) }
        $edges.GetEnumerator() | ForEach-Object { Write-Host "edge $($_.Key): $($_.Value)" }
        $inner = @(($edges.left -split ' ')[2..4]) + @(($edges.right -split ' ')[0..2]) + @(($edges.top -split ' ')[0..2]) + @(($edges.bottom -split ' ')[0..2])
        $dark = @($inner | Where-Object { $_ -and ([Convert]::ToInt32($_, 16) -band 0xFF) -lt 200 })
        if ($dark.Count -eq 0) { Pass 'no frame inside the edges of a browser cell' } else { Fail "no frame inside the edges of a browser cell ($($dark -join ' '))" }
        if ((Get-Content $ww.Log -Raw) -match 'cutting off the frame drawn by the app: top (\d+)') { Pass "the browser's own caption is cut off ($($Matches[1]) px)" } else { Fail 'the browser caption is cut off' }
        if ((Get-Content $ww.Log -Raw) -match 'warning:') { Fail 'no isolation warning for separate profiles' } else { Pass 'no isolation warning for separate profiles' }

        Write-Host '--- crash restart with a real browser'
        $pidA = [int]((StatusLine $ww 1) -replace '^cell 1 running pid=(\d+).*', '$1')
        Stop-Process -Id $pidA -Force
        if ((Wait-For 'edge restarted' { (StatusLine $ww 1) -like '*running*restarts=1*' } 60) -and (Wait-For 'edge A window' { (Rect 'wwEdgeA') -ne 'none' } 60)) {
            Start-Sleep -Seconds 3
            Expect-InCell 'wwEdgeA' $cell1 'crashed Edge restarts in cell 1'
        } else { Fail "crashed Edge restarts ($(StatusLine $ww 1))" }

        Write-Host '--- stop a real browser'
        & $Spike --send 'stop 2' | Out-Null
        if ((Wait-For 'cell 2 stopped' { (StatusLine $ww 2) -like '*stopped*' } 20) -and (Wait-For 'B gone' { (Rect 'wwSecondB') -eq 'none' } 20)) {
            Pass 'stopping cell 2 closes its browser'
        } else { Fail "stopping cell 2 closes its browser ($(StatusLine $ww 2))" }
        Stop-WW $ww
        Start-Sleep -Seconds 2
        $left = @(Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -like "*$work*" }).Count
        if ($left -eq 0) { Pass 'shutdown leaves no browser processes' } else { Fail "shutdown leaves no browser processes ($left)" }

        Write-Host "--- fullscreen (a video's fullscreen button) fills the cell, not the screen"
        # A click asks for fullscreen; the title says whether the page is fullscreen.
        $fsPage = "data:text/html,<title>wwFsNo</title><body style='margin:0;height:100vh' onclick='document.documentElement.requestFullscreen()'><script>document.onfullscreenchange=()=>{document.title=document.fullscreenElement?'wwFsYes':'wwFsNo'}</script>"
        $fs = Join-Path $work 'fullscreen.json'
        Write-Profile $fs @([ordered]@{ cell = 2; command = @($edge, '--no-first-run', '--no-default-browser-check',
            '--disable-features=msEdgeWelcomePage,msImplicitSignin', "--user-data-dir=$work\edge-fs", "--app=$fsPage") }) $false
        $ww = Start-WW $fs 'fullscreen'
        if (Wait-For 'edge fs' { (Rect 'wwFsNo') -ne 'none' } 60) {
            Start-Sleep -Seconds 3
            $c = $cell2 -split ' ' | ForEach-Object { [int]$_ }
            Probe click ([int](($c[0] + $c[2]) / 2)) ([int](($c[1] + $c[3]) / 2)) | Out-Null
            if (Wait-For 'page fullscreen' { (Rect 'wwFsYes') -ne 'none' } 10) {
                Start-Sleep -Seconds 3 # a browser that is held back may drop out of fullscreen again
                if ((Rect 'wwFsYes') -eq $cell2) { Pass 'a page in fullscreen stays fullscreen and fills its cell' }
                elseif ((Rect 'wwFsNo') -eq $cell2 -and (Get-Content $ww.Log -Raw) -match 'sending Esc') {
                    Pass 'a browser that insists on the whole screen is sent out of fullscreen and stays in its cell'
                } else { Fail "fullscreen stays in the cell (fs: $(Rect 'wwFsYes'), not fs: $(Rect 'wwFsNo'))" }
            } else { Fail "a page can go fullscreen (cell 2: $(Rect 'wwFs'))" }
            Probe key Escape | Out-Null
            if (Wait-For 'page back' { (Rect 'wwFsNo') -ne 'none' } 10) { Expect-InCell 'wwFsNo' $cell2 'Esc leaves fullscreen, still in the cell' }
            else { Fail 'Esc leaves fullscreen' }
        } else { Fail "Edge window appears ($(Get-Content $ww.Log -Tail 5))" }
        Stop-WW $ww

        Write-Host '--- shared browser profile: the single-instance trap'
        $shared = Join-Path $work 'shared.json'
        Write-Profile $shared @(
            [ordered]@{ cell = 1; command = (Browser $edge 'wwSharedA' "$work\edge-shared") },
            [ordered]@{ cell = 2; command = (Browser $edge 'wwSharedB' "$work\edge-shared") }) $false
        $ww = Start-WW $shared 'shared'
        Start-Sleep -Seconds 1
        if ((Get-Content $ww.Log -Raw) -match 'warning: cells 1, 2 run edge') { Pass 'WonderWall warns that cells 1 and 2 share a browser profile' }
        else { Fail "WonderWall warns about the shared browser profile ($(Get-Content $ww.Log -Raw))" }
        if ((Wait-For 'shared A' { (Rect 'wwSharedA') -ne 'none' } 60) -and (Wait-For 'shared B' { (Rect 'wwSharedB') -ne 'none' } 60)) {
            Start-Sleep -Seconds 3
            $b = Rect 'wwSharedB'
            if ($b -ne $cell2) { Pass "confirmed: with a shared profile the second window does not land in cell 2 (got '$b')" }
            else { Write-Host 'NOTE: the shared-profile window landed in cell 2 this time; the trap did not trigger' }
        } else { Fail 'shared-profile windows appear' }
        Stop-WW $ww
    }
}
finally {
    Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -like "*$work*" } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    foreach ($f in Get-ChildItem $work -Filter *.log) { Write-Host "--- $($f.Name)"; Get-Content $f.FullName -Tail 20 }
}
if ($script:failures -gt 0) {
    Write-Host "::error title=Windows browsers::$($script:failures) check(s) failed"
    exit 1
}
Write-Host '::notice title=Windows browsers::all browser checks passed'
