# Copyright (c) 2012- PPSSPP Project. GPL-2.0-or-later.
# Requires PowerShell 7. All network traffic is owned loopback traffic.
# The 90-second bound covers 288 full-machine checkpoint captures and replay.
param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$Iso,
    [Parameter(Mandatory)][string]$InitialState,
    [Parameter(Mandatory)][string]$SourceMemstick,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [switch]$ActiveControl,
    [switch]$DeferredFrames
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../..')).Path
$exe = (Resolve-Path -LiteralPath $Executable).Path
$iso = (Resolve-Path -LiteralPath $Iso).Path
$initialState = (Resolve-Path -LiteralPath $InitialState).Path
$source = (Resolve-Path -LiteralPath $SourceMemstick).Path
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Output directory must be new' }
$null = New-Item -ItemType Directory -Path $OutputDirectory
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
$memstick = Join-Path $OutputDirectory 'memstick'
Copy-Item -LiteralPath $source -Destination $memstick -Recurse
$config = Join-Path $OutputDirectory 'test.ini'
@'
[Network]
EnableWlan = True
EnableUPnP = False
[SystemParam]
PSPModel = 0
[CPU]
SeparateSASThread = False
[General]
EnableCheats = False
'@ | Set-Content -LiteralPath $config
$log = Join-Path $OutputDirectory 'headless.log'
$stdout = Join-Path $OutputDirectory 'stdout.log'
$arguments = @('--debugger=0', '--graphics=vulkan', '--timeout-wall=90', '--log', '--loglevel=3',
    "--memstick=`"$memstick`"", "--appendconfig=`"$config`"", "--state=`"$initialState`"", "`"$iso`"")
$process = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $repo -WindowStyle Hidden -PassThru -RedirectStandardError $log -RedirectStandardOutput $stdout
$ws = [Net.WebSockets.ClientWebSocket]::new()
$ws.Options.AddSubProtocol('debugger.ppsspp.org')
$cts = [Threading.CancellationTokenSource]::new(95000)
$script:ticket = 0
function Request([string]$event, [hashtable]$fields = @{}) {
    $script:ticket++
    $key = "pdp-machine-$script:ticket"
    $fields.event = $event
    $fields.ticket = $key
    $bytes = [Text.Encoding]::UTF8.GetBytes(($fields | ConvertTo-Json -Compress))
    $null = $ws.SendAsync([ArraySegment[byte]]::new($bytes), [Net.WebSockets.WebSocketMessageType]::Text, $true, $cts.Token).GetAwaiter().GetResult()
    do {
        $stream = [IO.MemoryStream]::new()
        $buffer = [byte[]]::new(65536)
        try {
            do {
                $received = $ws.ReceiveAsync([ArraySegment[byte]]::new($buffer), $cts.Token).GetAwaiter().GetResult()
                if ($received.MessageType -eq [Net.WebSockets.WebSocketMessageType]::Close) { throw 'Debugger closed' }
                $stream.Write($buffer, 0, $received.Count)
            } while (!$received.EndOfMessage)
            $reply = [Text.Encoding]::UTF8.GetString($stream.ToArray()) | ConvertFrom-Json
        } finally { $stream.Dispose() }
    } while ($reply.ticket -ne $key)
    if ($reply.event -eq 'error') { throw $reply.message }
    return $reply
}
try {
    $deadline = [DateTime]::UtcNow.AddSeconds(23)
    $port = 0
    do {
        if ($process.HasExited) { throw "Headless exited: $($process.ExitCode)" }
        $content = Get-Content -LiteralPath $log -Raw -ErrorAction SilentlyContinue
        if ($content -and $content.Contains('Loaded State') -and $content -match '[Ll]istening on port (\d+)') {
            $port = [int]$Matches[1]
            break
        }
        Start-Sleep -Milliseconds 50
    } while ([DateTime]::UtcNow -lt $deadline)
    if (!$port) { throw 'Owned headless failed to load the Practice state' }
    $null = $ws.ConnectAsync([Uri]"ws://127.0.0.1:$port/debugger", $cts.Token).GetAwaiter().GetResult()
    $version = Request 'version'
    if ($version.pid -ne $process.Id) { throw 'Not the owned headless process' }
    $null = Request 'client.config.set' @{acknowledgeDeferred=$true}
    $game = Request 'game.status'
    $status = Request 'cpu.status'
    if (!$status.stepping) {
        $null = Request 'cpu.stepping'
        $pauseDeadline = [DateTime]::UtcNow.AddSeconds(3)
        do {
            $status = Request 'cpu.status'
            if ($status.stepping) { break }
            if ([DateTime]::UtcNow -gt $pauseDeadline) { throw 'Owned headless did not stop' }
        } while ($true)
    }
    $null = Request 'cpu.runUntil' @{address=0x0887F814}
    $battleDeadline = [DateTime]::UtcNow.AddSeconds(5)
    do {
        $status = Request 'cpu.status'
        if ($status.stepping -and $status.pc -eq 0x0887F814) { break }
        if ([DateTime]::UtcNow -gt $battleDeadline) { throw 'No Practice update boundary' }
    } while ($true)
    @{game=$game; cpu=$status} | ConvertTo-Json -Depth 7 | Set-Content -LiteralPath (Join-Path $OutputDirectory 'before-test.json')
    $result = Request 'replay.pdpMachineTest' @{activeControl=[bool]$ActiveControl;deferredFrames=[bool]$DeferredFrames}
    if (!$result.passed -or !$result.noDuplicateSend -or !$result.futurePacketPreserved -or !$result.gprPcTicksMatched -or
        !$result.receiveOutputSemantics -or !$result.pendingWaitRestored -or !$result.scheduledCallbacksReplayed -or
        $result.ggpoPdpCorrections -ne 36 -or $result.ggpoPdpReplayedFrames -ne 144 -or
        $result.ggpoPdpLivePackets -ne 144 -or $result.recoveredPdpHeads -ne $(if ($ActiveControl) {3} else {2}) -or !$result.ggpoPdpHistoryReleased) {
        throw 'Incomplete positive test result'
    }
    if ($ActiveControl -and (!$result.peerInfoQueryReplayed -or !$result.activeControl -or !$result.controlSocketRetained -or !$result.controlMessageDeferred)) { throw 'Missing active-controller proof' }
    if ($DeferredFrames -and !$result.deferredFrames) { throw 'Missing deferred-frame execution proof' }
    $scope = if ($ActiveControl) {'Owned loopback PDP and real Adhocctl login/group connection with a synthetic guest-memory model; not a Tekken fight, matching, relay or Android runtime test'} else {'Owned loopback PDP with GGPO and a synthetic guest-memory model; not an online fight, active controller, relay or Android runtime test'}
    if ($DeferredFrames) { $scope += '; frame execution uses prepare/commit without an advance callback' }
    $result | Add-Member -NotePropertyName scope -NotePropertyValue $scope
    $result | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $OutputDirectory 'result.json')
    $result | ConvertTo-Json -Depth 5
} catch {
    @{passed=$false; error=$_.Exception.Message} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $OutputDirectory 'result.json')
    throw
} finally {
    $ws.Dispose()
    $cts.Dispose()
    if (!$process.HasExited) { Stop-Process -Id $process.Id; $process.WaitForExit() }
}
