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
    [Parameter(Mandatory)][string]$OriginalExecutable,
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference='Stop'
$exe=(Resolve-Path -LiteralPath $Executable).Path
$iso=(Resolve-Path -LiteralPath $Iso).Path
$initialState=(Resolve-Path -LiteralPath $InitialState).Path
$source=(Resolve-Path -LiteralPath $SourceMemstick).Path
$referencePath=(Resolve-Path -LiteralPath $OriginalExecutable).Path
$repo=(Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).Path
if ((Get-FileHash -LiteralPath $referencePath).Hash -ne 'E0ED418952C51032796EBC54584592A9F6075495229F6D12D5065F3186BCB55F') { throw 'Wrong native executable reference' }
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

function ReadBytes([uint32]$address,[int]$size) { return ,([Convert]::FromBase64String((Request 'memory.read' @{address=$address;size=$size;replacements=$false}).base64)) }
function WriteBytes([uint32]$address,[byte[]]$bytes) {$null=Request 'memory.write' @{address=$address;base64=[Convert]::ToBase64String($bytes)}}
function Put32([byte[]]$bytes,[int]$offset,[uint32]$value) {[BitConverter]::GetBytes($value).CopyTo($bytes,$offset)}
function Reg([string]$name,[uint32]$value) {$null=Request 'cpu.setReg' @{name=$name;value=$value}}
function RunTo([uint32]$address) {
    $null=Request 'cpu.runUntil' @{address=$address};$deadline=[DateTime]::UtcNow.AddSeconds(5)
    do {$s=Request 'cpu.status';if($s.stepping -and $s.pc -eq $address){return $s};if([DateTime]::UtcNow -gt $deadline){throw "Native function did not reach $address"}}while($true)
}
function Reject([string]$mode,[uint32]$slot) {
    try {$null=Request 'replay.tekken6Consumer' @{mode=$mode;slot=$slot}}catch {
        if($_.Exception.Message -match 'Not a verified|Expected offline/online'){return}
        throw
    }
    throw 'Expected consumer inspection rejection'
}
try {
    $deadline=[DateTime]::UtcNow.AddSeconds(25);$port=0
    do {
        if($process.HasExited){throw 'Owned headless exited'}
        $content=Get-Content -LiteralPath $log -Raw -ErrorAction SilentlyContinue
        if($content -and $content.Contains('Loaded State') -and $content -match '[Ll]istening on port (\d+)'){$port=[int]$Matches[1];break}
        Start-Sleep -Milliseconds 50
    }while([DateTime]::UtcNow -lt $deadline)
    if(!$port){throw 'Owned Practice fixture did not load'}
    $null=$ws.ConnectAsync([Uri]"ws://127.0.0.1:$port/debugger",$cts.Token).GetAwaiter().GetResult()
    $version=Request 'version'
    if($version.pid -ne $process.Id -or (Get-Process -Id $process.Id).Path -ne $exe -or $process.ProcessName -ne 'PPSSPPHeadless'){throw 'Not the owned headless process'}
    $null=Request 'client.config.set' @{acknowledgeDeferred=$true}
    $game=Request 'game.status'
    if($game.game.id -ne 'ULUS10466'){throw 'Expected ULUS10466'}
    $null=RunTo 0x0887F814
    $null=Request 'replay.checkpoint' @{action='capture'}
    $original=[IO.File]::ReadAllBytes($referencePath)
    foreach($address in @(0x088AA0F4,0x088AA164,0x088AA1A8,0x089B7F48,0x089B7BE8,0x089B86E0)) {
        $actual=ReadBytes $address 32
        for($i=0;$i -lt 32;$i++){if($actual[$i] -ne $original[$address-0x08803000+$i]){throw 'Native code identity mismatch'}}
    }
    Reject 'online' 1;Reject 'invalid' 1;Reject 'online' 3
    $rows=@();$caseID=0
    foreach($mode in @('offline','online')) {
        $capacity=if($mode -eq 'online'){300}else{60}
        $locals=if($mode -eq 'online'){@(1,2)}else{@(1)}
        $sequences=if($mode -eq 'online'){@([uint32]299,[uint32]300,[uint32]601,[uint32]::MaxValue)}else{@([uint32]59,[uint32]60)}
        foreach($local in $locals){foreach($slot in @(1,2)){foreach($sequence in $sequences){
            $caseID++;$null=Request 'replay.checkpoint' @{action='restore'}
            $manager=[byte[]]::new(112)
            Put32 $manager 8 1;Put32 $manager 16 ([uint32]($mode -eq 'online'));Put32 $manager 20 $local
            foreach($index in @(0,1)) {
                $first=0x09F04000+0x6000*$index;$flags=0x09F18000+0x200*$index
                Put32 $manager (28+16*$index) $first;Put32 $manager (32+16*$index) ($first+$capacity*76)
                Put32 $manager (60+16*$index) $flags
            }
            [uint32]$producer=if($sequence -eq [uint32]::MaxValue){0}else{$sequence+1}
            Put32 $manager (88+4*($slot-1)) $producer;Put32 $manager (96+4*($slot-1)) $sequence
            WriteBytes 0x09F00000 $manager;WriteBytes 0x08C19CCC ([BitConverter]::GetBytes([uint32]0x09F00000))
            $record=[byte[]]::new(76)
            for($i=0;$i -lt 6;$i++){Put32 $record ($i*4) (0x10203040+0x10000*$caseID+$i)}
            if($slot -eq $local){for($i=0;$i -lt 12;$i++){Put32 $record (24+4*$i) (0x3F000000+$i)}}
            Put32 $record 72 ($caseID%2)
            $recordAddress=0x09F04000+0x6000*($slot-1)+76*($sequence%$capacity)
            $flagAddress=0x09F18000+0x200*($slot-1)+($sequence%$capacity)
            WriteBytes $recordAddress $record;WriteBytes $flagAddress ([byte[]]@(1))
            WriteBytes 0x09F20000 ([byte[]]::new(640));WriteBytes 0x09F21000 ([byte[]]::new(800));WriteBytes 0x09F22000 ([byte[]]::new(800))
            WriteBytes 0x08C0AF80 ([BitConverter]::GetBytes([uint32]0x09F21000));WriteBytes 0x08C0AF84 ([BitConverter]::GetBytes([uint32]0x09F22000))
            $stack=[byte[]]::new(32);Put32 $stack 12 0x0887F814;WriteBytes 0x09F02000 $stack
            Reg 's0' 0x09F20000;Reg 's1' 0x09F00000;Reg 's2' $slot;Reg 'a0' 0x09F00000;Reg 'sp' 0x09F02000;Reg 'pc' 0x088AA0F4
            $before=RunTo 0x088AA0FC
            $registersBefore=(Request 'cpu.getAllRegs').categories|ConvertTo-Json -Depth 8 -Compress
            $cut=Request 'replay.tekken6Consumer' @{mode=$mode;slot=$slot}
            $after=Request 'cpu.status';$registersAfter=(Request 'cpu.getAllRegs').categories|ConvertTo-Json -Depth 8 -Compress
            if($before.pc -ne $after.pc -or $before.ticks -ne $after.ticks -or $registersBefore -ne $registersAfter){throw 'Inspection advanced or mutated the CPU'}
            if($cut.sequence -ne $sequence -or $cut.producer -ne $producer -or $cut.record -ne $recordAddress -or $cut.ringCapacity -ne $capacity -or $cut.remote -ne ($mode -eq 'online' -and $slot -ne $local)){throw 'Native consumer identity differs'}
            if($cut.recordBase64 -ne [Convert]::ToBase64String($record) -or $cut.flags -ne 3){throw 'Getter input differs'}
            Reject $(if($mode -eq 'online'){'offline'}else{'online'}) $slot
            Reject $mode $(3-$slot)
            $null=RunTo 0x0887F814
            $controller=ReadBytes 0x09F20000 640
            foreach($i in 0..2){if([BitConverter]::ToUInt32($controller,144+4*$i) -ne [BitConverter]::ToUInt32($record,4*$i)){throw 'Primary words differ'}}
            foreach($i in 0..2){if([BitConverter]::ToUInt32($controller,288+4*$i) -ne [BitConverter]::ToUInt32($record,12+4*$i)){throw 'Secondary words differ'}}
            foreach($i in 0..5){
                if([BitConverter]::ToUInt32($controller,304+4*$i) -ne [BitConverter]::ToUInt32($record,24+4*$i) -or [BitConverter]::ToUInt32($controller,328+4*$i) -ne [BitConverter]::ToUInt32($record,48+4*$i)){throw 'Analog fields differ'}
            }
            if([BitConverter]::ToUInt32((ReadBytes (0x09F21000+0x1000*($slot-1)+616) 4),0) -ne $caseID%2){throw 'Actor auxiliary differs'}
            if([BitConverter]::ToUInt32((ReadBytes (0x09F21000+0x1000*(2-$slot)+616) 4),0) -ne 0){throw 'Other actor was changed'}
            Reg 'a0' 0x09F00000;Reg 'a1' $slot;Reg 'ra' 0x0887F814;Reg 'pc' 0x089B7BE8
            $null=RunTo 0x0887F814
            if((Request 'cpu.getReg' @{name='v0'}).uintValue -ne 1){throw 'Native consume failed'}
            $next=[BitConverter]::ToUInt32((ReadBytes (0x09F00000+96+4*($slot-1)) 4),0)
            $actualFlag=(ReadBytes $flagAddress 1)[0];$expectedFlag=if($mode -eq 'online'){7}else{0}
            if($next -ne $producer -or $actualFlag -ne $expectedFlag){throw 'Sequence/flags differ after consumption'}
            $rows+=@{mode=$mode;slot=$slot;localSlot=$cut.localSlot;remote=$cut.remote;sequence=$sequence;recordMatch=$true;controllerCopyMatch=$true;actorAuxiliaryMatch=$true;inspectionReadOnly=$true;consumeMatch=$true}
        }}}
    }
    function InputRequest([string]$action,[hashtable]$fields=@{}) {$fields.action=$action;Request 'replay.tekken6Input' $fields}
    function Fixture([uint32]$local,[uint32]$slot,[uint32]$firstSequence) {
        $manager=[byte[]]::new(112);Put32 $manager 8 1;Put32 $manager 16 1;Put32 $manager 20 $local
        foreach($index in @(0,1)) {
            $first=0x09F04000+0x6000*$index;$flags=0x09F18000+0x200*$index
            Put32 $manager (28+16*$index) $first;Put32 $manager (32+16*$index) ($first+300*76);Put32 $manager (60+16*$index) $flags
        }
        Put32 $manager (88+4*($slot-1)) ([uint32](([uint64]$firstSequence+4)%4294967296));Put32 $manager (96+4*($slot-1)) $firstSequence
        WriteBytes 0x09F00000 $manager;WriteBytes 0x08C19CCC ([BitConverter]::GetBytes([uint32]0x09F00000))
        foreach($recordIndex in 0..3) {
            [uint32]$sequence=([uint64]$firstSequence+$recordIndex)%4294967296
            WriteBytes (0x09F04000+0x6000*($slot-1)+76*($sequence%300)) ([byte[]]::new(76))
            WriteBytes (0x09F18000+0x200*($slot-1)+($sequence%300)) ([byte[]]@(1))
        }
        WriteBytes 0x09F20000 ([byte[]]::new(640));WriteBytes 0x09F21000 ([byte[]]::new(800));WriteBytes 0x09F22000 ([byte[]]::new(800))
        WriteBytes 0x08C0AF80 ([BitConverter]::GetBytes([uint32]0x09F21000));WriteBytes 0x08C0AF84 ([BitConverter]::GetBytes([uint32]0x09F22000))
        $stack=[byte[]]::new(32);Put32 $stack 12 0x0887F814;WriteBytes 0x09F02000 $stack
        NextConsumer $slot
    }
    function NextConsumer([uint32]$slot) {
        Reg 's0' 0x09F20000;Reg 's1' 0x09F00000;Reg 's2' $slot;Reg 'a0' 0x09F00000;Reg 'sp' 0x09F02000;Reg 'pc' 0x088AA0F4
        $null=RunTo 0x088AA0FC
    }
    function AdvanceInputs([uint32]$slot) {
        foreach($i in 0..3) {
            if($i -gt 0){NextConsumer $slot}
            $null=InputRequest 'apply'
            $null=RunTo 0x0887F814
            Reg 'a0' 0x09F00000;Reg 'a1' $slot;Reg 'ra' 0x0887F814;Reg 'pc' 0x089B7BE8
            $null=RunTo 0x0887F814
        }
    }
    function Fingerprint {
        $cpu=Request 'cpu.status';$sha=[Security.Cryptography.SHA256]::Create();$hashes=@()
        try {foreach($i in 0..23){$data=ReadBytes (0x08800000+$i*0x100000) 0x100000;$hashes+=[Convert]::ToHexString($sha.ComputeHash($data))}}finally{$sha.Dispose()}
        return @{pc=$cpu.pc;ticks=$cpu.ticks;us=$cpu.us;ram=$hashes;registers=((Request 'cpu.getAllRegs').categories|ForEach-Object{$_.uintValues -join ','});controller=[Convert]::ToBase64String((ReadBytes 0x09F20000 640))}
    }
    $null=Request 'replay.checkpoint' @{action='restore'};Fixture 1 2 299
    WriteBytes (0x09F18200+299) ([byte[]]@(0));NextConsumer 2
    Reject 'online' 2
    if((Request 'cpu.getReg' @{name='v0'}).uintValue -ne 0 -or [BitConverter]::ToUInt32((ReadBytes (0x09F00000+100) 4),0) -ne 299){throw 'Missing native input did not remain unconsumed'}
    $corrections=@()
    foreach($firstSequence in @([uint32]299,[uint32]::MaxValue)){foreach($local in @(1,2)){foreach($slot in @(1,2)){
        $null=InputRequest 'clear';$null=Request 'replay.checkpoint' @{action='restore'};Fixture $local $slot $firstSequence
        $body=[byte[]]::new(104);$body[0]=7;$body[1]=4;$body[2]=10;Put32 $body 4 $firstSequence
        foreach($i in 0..3){foreach($w in 0..5){Put32 $body (8+24*$i+4*$w) (0x10203040+0x10000*$slot+0x100*$i+$w)}}
        $encoded=[Convert]::ToBase64String($body)
        $null=InputRequest 'configure' @{mode='online';slot=$slot;tag=7;predictionLimit=4}
        $null=InputRequest 'ingest' @{body=$encoded};AdvanceInputs $slot;$reference=Fingerprint
        $null=InputRequest 'clear';$null=Request 'replay.checkpoint' @{action='restore'};Fixture $local $slot $firstSequence
        $null=InputRequest 'configure' @{mode='online';slot=$slot;tag=7;predictionLimit=4}
        $captured=InputRequest 'capture';AdvanceInputs $slot;$predicted=Fingerprint
        if($reference.controller -eq $predicted.controller -or ($reference.ram -join '') -eq ($predicted.ram -join '')){throw 'Wrong prediction did not change applied controller data'}
        $late=InputRequest 'ingest' @{body=$encoded}
        if($late.correctionFrame -ne $firstSequence){throw 'Late input did not select the earliest correction'}
        $null=InputRequest 'restore';AdvanceInputs $slot;$corrected=Fingerprint
        if($reference.pc -ne $corrected.pc -or $reference.ticks -ne $corrected.ticks -or $reference.us -ne $corrected.us -or ($reference.ram -join '') -ne ($corrected.ram -join '') -or ($reference.registers -join ';') -ne ($corrected.registers -join ';')) {
            @{slot=$slot;localSlot=$local;reference=$reference;corrected=$corrected}|ConvertTo-Json -Depth 8|Set-Content (Join-Path $OutputDirectory 'mismatch.json')
            throw 'Corrected online-queue input application did not match its on-time reference'
        }
        $corrections+=@{slot=$slot;localSlot=$local;firstSequence=$firstSequence;correctedInputs=4;predictionChangedController=$true;userRamBytesMatched=25165824;cpuPcTicksMatched=$true;snapshotBytes=$captured.snapshotBytes}
    }}}

    $readinessRows=@()
    foreach($sequence in @([uint32]299,[uint32]::MaxValue)){foreach($local in @(1,2)){foreach($ready in @(0,1)){foreach($mask in 0..3){
        $null=Request 'replay.checkpoint' @{action='restore'}
        $manager=[byte[]]::new(112);Put32 $manager 8 1;Put32 $manager 12 $ready;Put32 $manager 16 1;Put32 $manager 20 $local
        $records=@()
        foreach($index in @(0,1)) {
            $present=($mask -band (1 -shl $index)) -ne 0
            $first=0x09F04000+0x6000*$index;$flags=0x09F18000+0x200*$index
            Put32 $manager (28+16*$index) $first;Put32 $manager (32+16*$index) ($first+300*76);Put32 $manager (60+16*$index) $flags
            Put32 $manager (96+4*$index) $sequence
            Put32 $manager (88+4*$index) ([uint32](([uint64]$sequence+[int]$present)%4294967296))
            $record=[byte[]]::new(76);foreach($word in 0..18){Put32 $record ($word*4) (0x10203040+0x1000*$index+$word)}
            $records+=,[Convert]::ToBase64String($record)
            WriteBytes ($first+76*($sequence%300)) $record
            $flag=if(!$present){0}elseif($index+1 -eq $local){9}else{1}
            WriteBytes ($flags+$sequence%300) ([byte[]]@($flag))
        }
        WriteBytes 0x09F00000 $manager;WriteBytes 0x08C19CCC ([BitConverter]::GetBytes([uint32]0x09F00000))
        Reg 'a0' 0x09F00000;Reg 'ra' 0x089D7B98;Reg 'pc' 0x089B7984
        $before=RunTo 0x089D7B98
        $regsBefore=(Request 'cpu.getAllRegs').categories|ConvertTo-Json -Depth 8 -Compress
        $cut=Request 'replay.tekken6Readiness'
        $after=Request 'cpu.status';$regsAfter=(Request 'cpu.getAllRegs').categories|ConvertTo-Json -Depth 8 -Compress
        if($before.pc -ne $after.pc -or $before.ticks -ne $after.ticks -or $regsBefore -ne $regsAfter -or [Convert]::ToBase64String((ReadBytes 0x09F00000 112)) -cne [Convert]::ToBase64String($manager)){throw 'Readiness inspector mutated the machine'}
        if($cut.manager -ne 0x09F00000 -or $cut.localSlot -ne $local -or $cut.nativeReady -ne [bool]$ready -or $cut.slots.Count -ne 2){throw 'Native readiness result mismatch'}
        foreach($index in @(0,1)) {
            $present=($mask -band (1 -shl $index)) -ne 0
            $slot=$cut.slots[$index]
            if($slot.sequence -ne $sequence -or $slot.present -ne $present){throw 'Input availability mismatch'}
            if($present){if($slot.recordBase64 -cne $records[$index]){throw 'Available record mismatch'}}elseif($null -ne $slot.recordBase64){throw 'Missing record exposed stale bytes'}
            if($ready) {
                Reg 'a0' 0x09F00000;Reg 'a1' ($index+1);Reg 's1' 0x09F00000;Reg 's2' ($index+1);Reg 'ra' 0x088AA0FC;Reg 'pc' 0x089B7F48
                $null=RunTo 0x088AA0FC
                $actual=(Request 'cpu.getReg' @{name='v0'}).uintValue
                if($present){if($actual -ne $slot.record){throw 'Native getter availability mismatch'};$selected=Request 'replay.tekken6Consumer' @{mode='online';slot=$index+1};if($selected.recordBase64 -cne $records[$index]){throw 'Native getter returned wrong input'}}else{if($actual -ne 0){throw 'Missing native input returned a record'};Reject 'online' ($index+1)}
            }
        }
        foreach($offset in @(88,92,96,100,104,108)){if([BitConverter]::ToUInt32((ReadBytes (0x09F00000+$offset) 4),0) -ne [BitConverter]::ToUInt32($manager,$offset)){throw 'Inspection/getter advanced producer, consumer or ACK state'}}
        $readinessRows+=@{localSlot=$local;sequence=$sequence;nativeReady=[bool]$ready;presentMask=$mask;readinessGetterMatches=$true;inputGetterChecked=[bool]$ready;missingBytesHidden=$true;inspectionReadOnly=$true;queueAndAckCountersUnchanged=$true}
    }}}}
    # Execute the real late-arrival insertion function with simulation already
    # ahead. A prediction must not claim the native presence bit: that causes
    # the actual input to be rejected, regardless of its payload.
    $insertionRows=@()
    foreach($local in @(1,2)){foreach($sequence in @([uint32]299,[uint32]300,[uint32]::MaxValue)){
    foreach($ahead in @(1,8)){foreach($present in @(0,1)){
        $null=Request 'replay.checkpoint' @{action='restore'}
        $slot=3-$local;$index=$slot-1
        [uint32]$next=([uint64]$sequence+1)%4294967296
        [uint32]$consumed=([uint64]$sequence+$ahead)%4294967296
        $manager=[byte[]]::new(112);Put32 $manager 8 1;Put32 $manager 16 1;Put32 $manager 20 $local
        foreach($i in @(0,1)){
            $first=0x09F04000+0x6000*$i;$flags=0x09F18000+0x200*$i
            Put32 $manager (28+16*$i) $first;Put32 $manager (32+16*$i) ($first+300*76)
            Put32 $manager (60+16*$i) $flags;Put32 $manager (96+4*$i) $consumed
            Put32 $manager (104+4*$i) 12345
            WriteBytes $flags ([byte[]]::new(300))
        }
        Put32 $manager (88+4*$index) $sequence
        WriteBytes 0x09F00000 $manager
        $recordAddress=0x09F04000+0x6000*$index+76*($sequence%300)
        $flagAddress=0x09F18000+0x200*$index+($sequence%300)
        # Native next-slot clearing wraps at ring capacity, separately from the
        # 32-bit sequence wrap. At UINT_MAX its successor ring index is 196.
        $nextFlag=0x09F18000+0x200*$index+(($sequence%300+1)%300)
        $stale=[byte[]]::new(76);[Array]::Fill[byte]($stale,0xA5)
        $actual=[byte[]]::new(76);Put32 $actual 0 0x20;Put32 $actual 12 0x40;Put32 $actual 72 1
        WriteBytes $recordAddress $stale;WriteBytes $flagAddress ([byte[]]@($present))
        WriteBytes $nextFlag ([byte[]]@(9));WriteBytes 0x09F28000 $actual
        Reg 'a0' 0x09F00000;Reg 'a1' $slot;Reg 'a2' $sequence;Reg 'a3' 0x09F28000
        Reg 'ra' 0x0887F814;Reg 'pc' 0x089B86E0
        $null=RunTo 0x0887F814
        $result=(Request 'cpu.getReg' @{name='v0'}).uintValue
        $expectedProducer=if(!$present -and $next -gt $sequence){$next}else{$sequence}
        if($result -ne (1-$present) -or (ReadBytes $flagAddress 1)[0] -ne 1){throw 'Late native insertion acceptance differs'}
        $expectedRecord=if($present){$stale}else{$actual}
        if([Convert]::ToBase64String((ReadBytes $recordAddress 76)) -cne [Convert]::ToBase64String($expectedRecord)){throw 'Late native insertion payload differs'}
        if((ReadBytes $nextFlag 1)[0] -ne $(if($present){9}else{0})){throw 'Native next-slot clearing differs'}
        $updated=ReadBytes 0x09F00000 112
        Put32 $manager (88+4*$index) $expectedProducer
        if([Convert]::ToBase64String($updated) -cne [Convert]::ToBase64String($manager)){throw 'Late insertion changed consumption, transmission or other manager state'}
        $insertionRows+=@{localSlot=$local;remoteSlot=$slot;sequence=$sequence;simulationAhead=$ahead;preexistingPresence=[bool]$present;accepted=[bool]$result;payloadMatched=$true;consumerAndTransmitCountersPreserved=$true;nativeNextSlotClearingChecked=$true;producer=$expectedProducer}
    }}}}
    $null=InputRequest 'clear';$null=Request 'replay.checkpoint' @{action='restore'}
    @{passed=$true;cases=$rows.Count;results=$rows;correctionCases=$corrections;readinessCases=$readinessRows;lateInsertionCases=$insertionRows;missingInputRejected=$true;scope='Offline constructed managers run real native getter/copy/consume with online queues; full-state late-input correction matches controller application; native insertion is tested with consumption ahead, not live fighting/network replay';isoSha256=(Get-FileHash -LiteralPath $iso).Hash}|ConvertTo-Json -Depth 8|Set-Content -LiteralPath (Join-Path $OutputDirectory 'result.json')
    Write-Output "Native consumer verification passed: $($rows.Count) cases."
}finally {
    $ws.Dispose();$cts.Dispose()
    if(!$process.HasExited){$process.Kill();$process.WaitForExit()}
}
