# Windows PowerShell 5.1+. Never build or stop an existing game/server.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$stage = Join-Path $root 'build\test4'
$larp = Join-Path $env:LOCALAPPDATA 'Programs\CNF-Larp-rx7700xt-perf-test'
$log = Join-Path $larp 'mods\vimp-selftest.log'
$server = $play = $game = $null
$code = 1

function Read-TourResult([string[]]$Lines) {
    $passed = @($Lines -match '\] selftest: PASS ').Count
    $failed = @($Lines -match '\] selftest: FAIL ').Count
    $done = @($Lines -match '\] selftest: done ')
    if ($done.Count -ne 1 -or $done[0] -notmatch '\] selftest: done (\d+) pass (\d+) fail$') { return $false }
    return $passed -eq 29 -and $passed -eq [int]$Matches[1] -and $failed -eq 0 -and
        [int]$Matches[2] -eq 0 -and !($Lines -match 'script error')
}

try {
    $socket = [Net.Sockets.UdpClient]::new()
    try {
        $socket.ExclusiveAddressUse = $true
        $socket.Client.Bind([Net.IPEndPoint]::new([Net.IPAddress]::Loopback,7799))
    } catch { throw 'Cannot bind UDP 127.0.0.1:7799. Leave the existing server alone.' }
    finally { $socket.Dispose() }

    $tcp = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,7799)
    try {
        $tcp.ExclusiveAddressUse = $true
        $tcp.Start()
    } catch { throw 'Cannot bind TCP 127.0.0.1:7799 for server info.' }
    finally { $tcp.Stop() }

    if (!(Test-Path $larp)) { throw "Missing layer at $larp" }
    $run = Join-Path $stage ([guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $run -Force | Out-Null
    foreach ($file in 'target\release\vimp.exe','target\release\vimp-server.exe',
        'build\client\Release\vimp.asi','build\vicehook\Release\ViceHook.dll','client\vimp.ini.example') {
        Copy-Item -LiteralPath (Join-Path $root $file) -Destination $stage -Force
    }
    # The database is relative to server.cfg. Keep each purchase in its own world.
    Copy-Item -LiteralPath "$root\testdata\phase-test\server.cfg" -Destination $run
    $server = Start-Process "$stage\vimp-server.exe" -WorkingDirectory $run -PassThru -WindowStyle Hidden -ArgumentList @(
        '--cfg','server.cfg','--bind','127.0.0.1:7799','--resources',('"'+$root+'\server\builtin"')
    ) -RedirectStandardOutput "$run\server.log" -RedirectStandardError "$run\server.err"
    $ready = $false
    for ($i=0; $i -lt 30 -and !$server.HasExited; $i++) {
        if (Get-NetUDPEndpoint -LocalPort 7799 -OwningProcess $server.Id -ErrorAction SilentlyContinue) {
            $ready = $true
            break
        }
        Start-Sleep -Milliseconds 300
    }
    if (!$ready) { throw "Test server did not bind. See $run\server.err" }
    if (Get-CimInstance Win32_Process -Filter "Name='larp.exe'" | Where-Object { $_.ExecutablePath -like "$larp\*" }) {
        throw 'This layer is already running. Refusing to replace active mods.'
    }
    $start = Get-Date
    $play = Start-Process "$stage\vimp.exe" -WorkingDirectory $stage -PassThru -WindowStyle Hidden -ArgumentList @(
        'play','127.0.0.1:7799','--name','selftest','--save','--vimp','dev=1','--vimp','selftest=1',
        '--vimp','selftest_quit=1','--vimp','freeroam_spawn=-461.5,1188.3,3.1,0',
        '--vimp','log=vimp-selftest.log','--larp',('"'+$larp+'"'),'--wait'
    ) -RedirectStandardOutput "$run\play.log" -RedirectStandardError "$run\play.err"
    $lines = @()
    $printed = 0
    while ((Get-Date) -lt $start.AddMinutes(10)) {
        Start-Sleep -Milliseconds 500
        if (!$game -and !$play.HasExited) {
            # --wait keeps the launcher alive for the lifetime of its direct child.
            $child = Get-CimInstance Win32_Process -Filter "ParentProcessId=$($play.Id)" |
                Where-Object { $_.CreationDate -ge $start -and $_.ExecutablePath -like "$larp\*" } |
                Select-Object -First 1
            if ($child) {
                $candidate = Get-Process -Id $child.ProcessId -ErrorAction SilentlyContinue
                if ($candidate -and $candidate.StartTime -ge $start -and $candidate.Path -eq $child.ExecutablePath) {
                    $game = $candidate
                }
            }
        }
        if (Test-Path -LiteralPath $log) {
            if ((Get-Item -LiteralPath $log).LastWriteTime -ge $start) {
                $lines = @(Get-Content -LiteralPath $log)
                $report = @($lines -match '\] selftest: (PASS |FAIL |done |in world|checking )|script error')
                while ($printed -lt $report.Count) { Write-Output $report[$printed]; $printed++ }
                if ($lines -match '\] selftest: done ') {
                    if (Read-TourResult $lines) { $code = 0 }
                    break
                }
            }
        }
        if ($server.HasExited -or $play.HasExited) { throw "Process exited before completion. See $run and $log" }
    }
    if (!($lines -match '\] selftest: done ')) { throw "Selftest timed out. See $log" }
} finally {
    if ($game -and !$game.HasExited -and !$game.WaitForExit(2000)) { Stop-Process -InputObject $game -Force -ErrorAction SilentlyContinue }
    if ($play -and !$play.HasExited -and !$play.WaitForExit(5000)) { Stop-Process -InputObject $play -Force -ErrorAction SilentlyContinue }
    if ($server -and !$server.HasExited) { Stop-Process -InputObject $server -Force -ErrorAction SilentlyContinue }
}
exit $code
