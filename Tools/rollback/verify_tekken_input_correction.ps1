# Copyright (c) 2012- PPSSPP Project.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, version 2.0 or later versions.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License 2.0 for more details.
#
# Requires PowerShell 7. Uses only the owned headless process and copied memstick.
param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$Iso,
    [Parameter(Mandatory)][string]$InitialState,
    [Parameter(Mandatory)][string]$SourceMemstick,
    [Parameter(Mandatory)][string]$InputRecords,
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference='Stop'
$exe=(Resolve-Path -LiteralPath $Executable).Path
$iso=(Resolve-Path -LiteralPath $Iso).Path
$initialState=(Resolve-Path -LiteralPath $InitialState).Path
$source=(Resolve-Path -LiteralPath $SourceMemstick).Path
$InputRecords=(Resolve-Path -LiteralPath $InputRecords).Path
$repo=Split-Path $exe -Parent
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Output directory must be new' }
$null=New-Item -ItemType Directory -Path $OutputDirectory
$OutputDirectory=(Resolve-Path -LiteralPath $OutputDirectory).Path
$memstick=Join-Path $OutputDirectory 'memstick'
Copy-Item -LiteralPath $source -Destination $memstick -Recurse
$config=Join-Path $OutputDirectory 'test.ini'
@'
[Network]
EnableWlan = False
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
$arguments = @('--debugger=0', '--graphics=vulkan', '--timeout-wall=180', '--log', '--loglevel=3',
    "--memstick=`"$memstick`"", "--appendconfig=`"$config`"", "--state=`"$initialState`"", "`"$iso`"")
$process = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $repo -WindowStyle Hidden -PassThru -RedirectStandardError $log -RedirectStandardOutput $stdout
$ws = [Net.WebSockets.ClientWebSocket]::new()
$ws.Options.AddSubProtocol('debugger.ppsspp.org')
$cts = [Threading.CancellationTokenSource]::new(185000)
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

    function Input-Request([string]$action, [hashtable]$fields=@{}) {
        $fields.action=$action
        Request 'replay.tekken6Input' $fields
    }
    function Reject([string]$action, [hashtable]$fields, [string]$expected) {
        try { $null=Input-Request $action $fields } catch {
            if ($_.Exception.Message.Contains($expected)) { return }
            throw
        }
        throw "Expected rejection: $action"
    }
    function Next-Cut {
        $previous=(Request 'cpu.status').ticks
        $null=Request 'cpu.resume'
        $deadline=[DateTime]::UtcNow.AddSeconds(5)
        do {
            $status=Request 'cpu.status'
            if ($status.stepping -and $status.pc -eq 0x088AA0FC -and $status.ticks -gt $previous) { return $status }
            if ([DateTime]::UtcNow -gt $deadline) { throw 'No next player input boundary' }
        } while ($true)
    }
    function Fingerprint {
        $status=Request 'cpu.status'
        if (!$status.stepping -or $status.pc -ne 0x088AA0FC) { throw 'Not at input boundary' }
        $hashes=@()
        $sha=[Security.Cryptography.SHA256]::Create()
        try {
            foreach ($chunk in 0..23) {
                $data=[Convert]::FromBase64String((Request 'memory.read' @{address=(0x08800000+$chunk*0x100000);size=0x100000;replacements=$false}).base64)
                if ($data.Length -ne 0x100000) { throw 'Short RAM read' }
                $hashes += [BitConverter]::ToString($sha.ComputeHash($data))
            }
            # These fighter records are used by the V5 frame-data helper. Their
            # first 512 bytes exclude the auxiliary input field at offset 616.
            $fighters=@()
            foreach ($address in @(0x08C07860,0x08C08190)) {
                $data=[Convert]::FromBase64String((Request 'memory.read' @{address=$address;size=512;replacements=$false}).base64)
                $fighters += [BitConverter]::ToString($sha.ComputeHash($data))
            }
        } finally { $sha.Dispose() }
        $regs=(Request 'cpu.getAllRegs').categories | ForEach-Object { $_.uintValues -join ',' }
        return @{ticks=$status.ticks;pc=$status.pc;us=$status.us;ram=$hashes;registers=@($regs);fighters=$fighters}
    }
    function Same($a,$b,[string]$phase) {
        if ($a.ticks -ne $b.ticks -or $a.pc -ne $b.pc -or $a.us -ne $b.us -or
            ($a.ram -join '') -ne ($b.ram -join '') -or ($a.registers -join ';') -ne ($b.registers -join ';')) {
            @{phase=$phase;expected=$a;actual=$b} | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $OutputDirectory 'mismatch.json')
            throw "State mismatch: $phase"
        }
    }
    function Feed([uint32]$first, [bool]$packet=$false) {
        $bodies=@()
        $fixture=[IO.File]::ReadAllBytes($InputRecords)
        foreach ($batch in 0..1) {
            $body=[byte[]]::new(200)
            $body[0]=0; $body[1]=8
            [BitConverter]::GetBytes([uint32]($first+$batch*8)).CopyTo($body,4)
            foreach ($i in 0..7) {
                $source=(220+$batch*8+$i)*28
                if ([BitConverter]::ToUInt32($fixture,$source+24) -ne 0) { throw 'Fixture needs auxiliary bit' }
                [Array]::Copy($fixture,$source,$body,(8+$i*24),24)
            }
            $bodies += ,$body
        }
        if ($packet) {
            # One regular datagram with two type-5 messages and native delimiters.
            $wire=[byte[]]::new(438)
            [BitConverter]::GetBytes([uint32]438).CopyTo($wire,0)
            [BitConverter]::GetBytes([uint16]0x100).CopyTo($wire,4)
            [BitConverter]::GetBytes([uint16]2).CopyTo($wire,10)
            foreach ($batch in 0..1) {
                $offset=12+$batch*212
                [BitConverter]::GetBytes([uint16]212).CopyTo($wire,$offset)
                [BitConverter]::GetBytes([uint16](100+$batch)).CopyTo($wire,($offset+2))
                [BitConverter]::GetBytes([uint16]5).CopyTo($wire,($offset+4))
                $bodies[$batch].CopyTo($wire,($offset+10))
                [BitConverter]::GetBytes([uint16]0xBEAF).CopyTo($wire,($offset+210))
            }
            [BitConverter]::GetBytes([uint16]0xDEAD).CopyTo($wire,436)
            $null=Input-Request 'ingest' @{packet=[Convert]::ToBase64String($wire)}
        } else {
            foreach ($body in $bodies) {
                $null=Input-Request 'ingest' @{body=[Convert]::ToBase64String($body)}
            }
        }
    }
    Reject 'configure' @{slot=2;tag=0} 'verified player input'
    Reject 'apply' @{} 'Configure the input'
    $null=Request 'cpu.breakpoint.add' @{address=0x088AA0FC;condition='s2 == 1';enabled=$true;log=$false}
    $status=Next-Cut
    $configured=Input-Request 'configure' @{slot=1;tag=0;predictionLimit=8}
    $first=[uint32]$configured.nextFrame
    Reject 'restore' @{} 'No input-consumer checkpoint'
    Reject 'ingest' @{body='AA=='} 'Input rejected'
    $null=Input-Request 'capture'
    Reject 'capture' @{} 'immutable baseline'
    $null=Request 'replay.checkpointHistory' @{action='configure';maxSnapshots=2;pageBudgetMiB=64}
    $null=Request 'replay.checkpointHistory' @{action='capture';frame=0}
    $reference=@{}
    $reference[0]=Fingerprint
    Feed $first $true
    foreach ($frame in 1..16) {
        $null=Input-Request 'apply'
        if ($frame -eq 1) { Reject 'apply' @{} 'Expected the next verified' }
        $status=Next-Cut
        if ($frame -eq 8 -or $frame -eq 16) { $reference[$frame]=Fingerprint }
    }
    $null=Input-Request 'clear'
    $null=Request 'replay.checkpointHistory' @{action='restore';frame=0}
    Same $reference[0] (Fingerprint) 'baseline'
    $null=Input-Request 'configure' @{slot=1;tag=0;predictionLimit=8}
    $null=Input-Request 'capture'
    foreach ($frame in 1..8) {
        $null=Input-Request 'apply'
        $status=Next-Cut
    }
    Reject 'apply' @{} 'prediction budget exhausted'
    $wrong=Fingerprint
    if (($wrong.ram -join '') -eq ($reference[8].ram -join '')) { throw 'Wrong prediction did not change RAM' }
    if (($wrong.fighters -join '') -eq ($reference[8].fighters -join '')) { throw 'Wrong prediction did not change fighter records' }
    Feed $first
    $late=Input-Request 'status'
    if ($late.correctionFrame -ne $first) { throw 'Wrong earliest correction frame' }
    Reject 'apply' @{} 'confirmation/correction required'
    $timer=[Diagnostics.Stopwatch]::StartNew()
    $restored=Input-Request 'restore'
    $restoreMs=$timer.Elapsed.TotalMilliseconds
    Same $reference[0] (Fingerprint) 'correction baseline'
    foreach ($frame in 1..16) {
        $null=Input-Request 'apply'
        $status=Next-Cut
        if ($frame -eq 8 -or $frame -eq 16) { Same $reference[$frame] (Fingerprint) "corrected-$frame" }
    }
    $final=Input-Request 'status'
    $null=Input-Request 'clear'
    @{passed=$true;version=$version;firstFrame=$first;wrongPredictionUpdates=8;confirmedUpdates=16;late=$late;restored=$restored;restoreRequestMs=$restoreMs;final=$final;reference=@($reference.GetEnumerator() | Sort-Object Key | ForEach-Object { @{frame=$_.Key;state=$_.Value} });wrong=$wrong;scope='Offline stopped headless, actual game input consumption and replay; no online session'} |
        ConvertTo-Json -Depth 12 | Set-Content (Join-Path $OutputDirectory 'result.json')
    @{passed=$true;firstFrame=$first;correctedUpdates=8;confirmedUpdates=16;restoreRequestMs=$restoreMs} | ConvertTo-Json

} catch {
    @{passed=$false; error=$_.Exception.Message} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $OutputDirectory 'result.json')
    throw
} finally {
    $ws.Dispose()
    $cts.Dispose()
    if (!$process.HasExited) { Stop-Process -Id $process.Id; $process.WaitForExit() }
}
