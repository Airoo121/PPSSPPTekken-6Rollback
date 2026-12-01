# Tekken 6 native input-consumer adapter

This profile identifies the ULUS10466 boundary between the native input getter
and the controller-state copy. It is shared by the existing offline correction
experiment and the new read-only consumer inspector. No automatic CPU hook,
online prediction, network wait bypass or live restoration is enabled.

## Verified boundary and ownership

`Core/Tekken6RollbackGame.h` checks the eight original/V5 instructions around
`088AA0FC`, resolving JIT/replacement instructions through its reader. It requires
ULUS10466, 32 MiB memory, native slot 1/2 matching s2, the manager in s1 matching
the global at `08C19CCC`, an enabled manager and the explicitly requested mode.
All inspected code, manager, record-ring and byte-flag ranges must be valid user
RAM. Failure leaves the output descriptor untouched. Call only on the CPU owner.

Offline queues contain 60 records; online queues contain 300. A selected record
must be produced, marked present and returned by the native getter in v0. Online
records already marked consumed are rejected. Producer/consumer distance uses
unsigned 32-bit subtraction. Native ring indexing uses the unsigned sequence
modulo its capacity, including sequence wrap from FFFFFFFF to zero.

The descriptor reports manager, native slot, local slot (online only), remote
role, sequence, producer, record address, capacity and record flags. Slot identity
is not peer/session authentication, a display frame ID or permission to restore
a connected controller. The PDP inbox's route/session checks remain separate.

## Read-only debugger inspection

`replay.tekken6Consumer` requires a stopped headless process, a clean immediate
HLE boundary and hardcore mode disabled. It makes no memory writes, input
applications, network calls or CPU stepping requests. Parameters are `mode`
(`offline` or `online`) and `slot` (1 or 2). Its reply contains the descriptor and
`recordBase64`, an exact 76-byte record including any existing analog fields.

The related `replay.tekken6Input` experiment accepts optional `mode` during
`configure`, defaulting to `offline`. Explicit `online` mode selects the 300-record
layout in an isolated test. Its existing offline-only guards remain: stopped
headless, WLAN off, network libraries uninitialized and no deferred HLE work.
It cannot be used to inject predictions into a real online match. The host keeps
the selected mode across its private snapshot restore and validates it again.

## Reproducible native tests, October 17, 2026

`Tools/rollback/verify_tekken_consumer.ps1` requires an owned ISO, Practice state,
source memstick, identified original executable and headless binary. It copies
the memstick, starts its own hidden process, verifies that process and native
code signatures, and terminates only that process. It restores the original
isolated baseline between cases. It does not connect to an opponent or write an
ISO, source save or running user emulator.

Twenty cases execute the actual getter at its real callsite, then the actual
controller-copy tail and consume function. These cover both player slots, both
local-player roles, 60/300 record layouts, ring wrap and 32-bit sequence wrap.
They compare all six control words, twelve analog words, the selected actor's
auxiliary input, the other actor's unchanged auxiliary field, returned records,
sequence advances and byte flags. Inspection itself preserves PC, ticks and CPU
registers. Missing native input returns zero and remains unconsumed/rejected.
The actor globals used by this disposable fixture are `08C0AF80` and `08C0AF84`,
calculated from the native signed address operands.

Eight additional correction cases cover both slots/roles with first sequences
299 and FFFFFFFF. Each on-time four-input reference is compared with a wrong
neutral prediction, followed by late confirmation, full machine/native ATRAC
restore and four corrected input applications. Wrong prediction changes the
controller data. Corrected endpoints match all 24 MiB user RAM, all reported CPU
register categories, PC, ticks and emulated microseconds without RAM masks.
These tests pre-fill neutral native records so the original getter can return;
they do not bypass the synchronization wait for genuinely absent remote input.

The default offline gameplay correction driver also still passes: eight corrected
real Practice updates and eight further confirmed updates match the on-time run.
This checks actual fighter state, but remains offline, slot 1 and one captured
trace. It is distinct from the constructed online-queue/controller tests above.

Evidence is in the parent workspace at `work/tekken-consumer-verified-20261017`,
`work/tekken-consumer-game-correction` and the `rollback-consumer-profile-*.log`
files. No game assets, saves or captured player data are included in the source.

## Live read-only validation, October 17, 2026

A non-pausing logpoint at the identified consumer return captured 232 atomic
snapshots in an actual PC/Android private fight on V5 TEST 37: 116 for each native
slot, sequences 1566 through 1681. Every snapshot included the global manager
pointer, all 112 manager bytes, the selected flag and all 76 input-record bytes.
Both players were idle. All cuts matched the profile, with local slot 1, native
local flags 0B, remote flags 03 and produced distances from one to six records.
This verifies selection of idle online records, not movement or live prediction.
The temporary logpoint and log-channel settings were removed/restored afterward.

Ten cuts sampled across both players were replayed in a separate, stopped offline
headless process through the compiled `replay.tekken6Consumer` inspector. All
returned fields and record bytes matched the captured values. PC, ticks, CPU
registers and inspected memory stayed unchanged. Wrong mode/slot and records
marked consumed were rejected. This test did not restore or inject into either
connected device. Evidence: `work/tekken-consumer-live-confirmed-20261017` and
`work/tekken-consumer-live-replay-20261017` in the parent workspace.

Windows Debug tests/headless and Release application/headless builds pass. All
71 C++ tests and 446 PSP regression tests pass. Android ARM64 normal debug builds
and APK v1/v2 signature verification pass (version 1200411,
`rollback-online-consumer-research-20261017`). The new APK has not been tested on
an Android device. Both platforms compile the shared adapter; no live rollback
coordinator is enabled by this build.

## Match-loop readiness inspection

`InspectReadiness` validates the paired input queues at `089D7B98`, immediately
before the match loop branches on the native readiness result. It verifies the
eight instructions around the caller and the six instructions in the getter at
`089B7984`. The getter preserves a0 (manager) and returns manager+12 in online
mode. Both this result and the manager's enabled/online state are checked against
the current CPU state and global manager pointer.

This inspection requires ULUS10466, 32 MiB memory, local slot 1/2, valid aligned
300-record rings, matching player consumer sequences and bounded unsigned queue
distances. It describes each slot as present or missing. A missing entry returns
no record bytes, even if stale bytes remain in its ring position. Consumed,
unknown/inconsistent flags, an available record without a produced sequence,
invalid code/ranges and mismatched sequences are rejected. Out-of-order holes
remain missing. Native readiness and input presence are separate results:
`nativeReady` alone never authorizes prediction or advancing the game.

`replay.tekken6Readiness` exposes this read-only descriptor in a stopped headless
process with no deferred HLE work. It has no parameters. Slots are returned in
native P1/P2 order, with sequence, producer, record address, flags, presence and
`recordBase64` (null when missing). It does not write the native ready flag,
record bytes, producer/consumer counters or ACK flags/counters. It installs no
hook or live synchronization bypass. The existing consumer inspector still
requires the native getter to have selected an available record.

`PrepareInputs<Capacity>` combines the readiness descriptor with the remote host
input history. It requires a present local input and copies its complete 76-byte
record, preserving analog and auxiliary fields. Only the remote slot may use the
bounded hold-last predictor. Missing native remote bytes are never read. If a
native remote record is present, an already-routed host confirmation must match
all 76 normalized bytes; matching a prediction by chance is insufficient.

Preparation returns both records, the monotonic host frame, local slot, native
readiness, whether the chosen remote record was actually predicted, and a
candidate advanced history. It changes neither the source history nor guest
memory. Failed validation, absent local input, sequence mismatch, an unresolved
correction, exhausted prediction budget or inconsistent confirmation leaves its
output untouched. The caller must authenticate/session-bind confirmations before
ingestion, restore the corresponding machine state before rewinding and publish
the candidate history only after successful application. A prepared pair does
not authorize bypassing native synchronization, applying records or restoring a
connected controller. No production caller applies these plans yet.

`TakeNext` in the generic and Tekken input histories now accepts an optional
`predicted` output. It reports whether that exact selected record lacked an
actual confirmation, including out-of-order confirmed entries. Failed selection
leaves this output untouched. The default call behavior is unchanged.

The native driver additionally constructs 32 paired-queue cases spanning both
local-player roles, native ready/wait results, all four input-presence masks,
ring boundary and sequence FFFFFFFF. It executes the real readiness getter and,
when ready, the real input getter for each player. Missing records return zero;
available records match the selected native input. Inspection preserves the
machine and all queue/ACK counters remain unchanged. These are isolated native
function tests, not a completed connected-match prediction test.

## Match-loop live validation and prepared-input tests, October 17, 2026

The active private-fight readiness call is `089D7B98`. A non-pausing PC/Android
recording captured 2,805 atomic manager/flag snapshots at this point: 2,057 ready
queries and 748 wait queries across 187 distinct input sequences (2754..2940).
All cuts had aligned player sequences and matched the descriptor's queue/flag
invariants. Every wait query had a missing remote entry. The local flag was 09;
the remote flag was 01 when ready and zero when waiting. Local slot 1 was observed
live; both local roles are covered by constructed native tests.

The same sequence is queried repeatedly. A readiness call is therefore not a
simulation frame, input application, acknowledgment or completed correction.
No prediction/history advancement is hooked to the number of calls. The caller
and getter instruction bytes were also checked against the running V5 executable.
All temporary logpoints were removed and the previous log-channel settings
restored.

Sixteen sampled live manager/flag states (eight ready, eight waiting) passed the
compiled inspector in a separate stopped offline process. All descriptor fields
matched and inspection preserved PC, ticks, registers, manager and flags. Wrong
ready-register values were rejected. These replays use separate zero/poison
input-record fixtures because the live readiness recording contains no record
payload bytes; missing records correctly return null rather than stale bytes.
Evidence is in the parent workspace at `work/tekken-readiness-sites-live-20261017`,
`work/tekken-readiness-live-code-20261017` and
`work/tekken-readiness-live-replay-20261017`.

Prepared-input unit coverage checks both local roles, preservation of every local
record byte, hold-last prediction with missing poisoned native records, sequence
wrap, unadvanced source history/guest memory, absent local input, zero prediction
budget, unresolved late correction, corrected confirmation selection and native
remote/host confirmation disagreement. This verifies preparation only. It does
not apply inputs, advance a connected game or complete an online correction.

Final readiness/preparation builds pass on Windows (Debug tests/headless and
Release application/headless) and Android ARM64. All 72 C++ and 446 PSP tests pass;
the Release native driver passes 20 consumer cases, eight isolated corrections
and 32 readiness cases. APK v1/v2 signature verification passes for version
1200412 (`rollback-readiness-research-20261017`); Android runtime remains untested.
Evidence: `work/tekken-readiness-match-native-release-20261017`, the
`work/rollback-readiness-match-*.log` files and
`work/rollback-readiness-match-audit.json` in the parent workspace.

The latest Windows application is `PPSSPPWindows64-ReadinessResearch.exe` beside
the repository's existing assets. It was built to a separate output to preserve
the user's running `PPSSPPWindows64.exe`; that running process was not relinked,
paused or restarted. No ISO content, serialized state layout, HLE table order,
packet relay path or native network restore restriction changes.

## Risks and remaining integration

The shared validator runs only when explicitly invoked by the debugger experiment
or inspector. A wrong profile or unsafe caller could still corrupt input, CPU,
HLE/timing, audio or gameplay state if future code writes or restores at an
incorrect cut. Current online-queue experiments retain every offline isolation
guard. Native network-controller restoration restrictions, strict PDP journal
divergence checks and real metrics publication remain unchanged.

No HLE table/order, serialized field/version, game move data, hitboxes, damage,
frame timing or V5 ISO contents change. Dark Resurrection remains rejected until
its own input profile is verified. Still needed for playable online rollback:
application of prepared inputs at a verified simulation boundary, active-controller
and continuous snapshot handling, local input history, compatible-peer
negotiation, corrected outgoing effects, presentation/audio handling and real
Windows/Android match correction and desync tests.
