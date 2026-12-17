# GGPO integration status

Opt-in automatic relay startup is implemented for the verified Tekken 6 profile
(ULUS10466, 32 MiB PSP memory). An owned PC pair activated with the normal saved
network setting, without rollback research launch options, through the production
relay client and an owned local aemu_postoffice server. Android ARM64 builds use
the same admission code. The separate Android test package is installed and opens
on the connected device; PC/Android rollback activation remains unqualified.

**This is an automatic-startup milestone, not completed playable online rollback.**
The native round-transition fence still stops the game. Full-round handover,
rematch/disconnect recovery, Android runtime and public/WAN relay corrections
remain unqualified. No ISO or character data is edited.

## Automatic relay admission

`Enable Tekken 6 rollback netcode (experimental)` is saved per game, defaults OFF
and cannot change while a game is initialized. Both peers need compatible builds
and the setting enabled. The normal CPU-owner poll creates the coordinator for
an active relay connection; signature checks remain mandatory before native input
or checkpoint hooks can be installed. The older command-line localhost research
path remains available independently.

A native route binds the peer MAC, input tag, socket and port. T6GP private-room
tokens/epochs are retained when present. Unwrapped native inputs instead use a
host control routing scope derived from both canonical MACs and the input tag;
this does not wrap or otherwise change the native game datagram. Fresh nonces
on both offers distinguish attempts even when the game reuses a tag or epoch.

Immutable offers carry the real executable-signature digest and each peer's
current sequence. Nearby bases (within 600) select the same newer base plus 180
updates, including a nearby uint32 wrap. Native gameplay continues until that
future origin. At the held cut, both present and preceding consumed records
must have the verified neutral normalized input prefix required by the 1F seed.
A receiving peer cannot remotely hold the local simulation. HELLO/ACCEPT can be
published only after that local hold; a queued local ACCEPT and a matching peer
ACCEPT are both required before GGPO configuration is admitted. Backpressure
never counts as a successful send, and ACKs continue to retransmit after startup.

No peer offer means no held cut or prediction. Startup is bounded by a 30-second
host deadline. An unsupported profile, disabled/stock peer or failed pre-commit
attempt retires the observer and continues native play. If a held attempt is
declined before acceptance, its saved native readiness decision is restored.
Once acceptance has been published, ambiguous failure cannot silently return
to native 0F play; the test stops rather than guessing a shared handover.

## Dedicated relay control connection

`RelayControlChannel` uses a separate aemu_postoffice PDP connection with logical
port 0xF606 (62982), scoped by MAC. It rejects a conflicting local native port.
Tekken receives on native port 2 while sending from port 1, so a host destination
cannot be inferred from the observed native sender port. Both host endpoints
use the fixed control port, independently of the PSP's native port offsets.

T6RC framing binds each control to the route scope and epoch. Receives validate
sender/port and drop wrong-room, malformed and oversized controls with bounded
work. A full-library-size receive drains oversized packets instead of wedging
the queue. No guest socket ID, guest memory, HLE syscall or replay-journal entry
carries a control. The native input inbox no longer treats message type 7 as a
host control. The host connection closes on inbox retirement, ordinary savestate
load and shutdown, while retained rollback rewinds keep it outside guest state.

The room token is transmitted and its HMAC checks consistency, not authenticity
against an observer. MAC/route binding to the existing relay is still required.
No new peer-authentication or secure-relay guarantee is claimed.

## 2026-10-25 automatic-startup evidence

Owned v200 exposed a startup-order bug: admission reached the old localhost path
before route discovery. Automatic mode now waits for the actual relay route.
Owned v201 exposed asymmetric native ports: the derived control destination was
32769, while the bound receiver was 32770. The fixed host endpoint resolves this.

Owned v202 passed automatic activation with both settings ON. Both selected
native origin 301, configured one added input-delay frame and completed the
60-update qualification. The idle match later reached 3588 / 3585 updates before
both encountered the existing round-transition fence. Idle traffic caused zero
corrections, so this is activation/continued-update evidence, not new correction
or packet-fault qualification. Evidence is retained in
`work/relay-auto-v202-evidence.json` and `work/relay-auto-v202-result.json` in the
workspace parent. The tested Windows SHA-256 is
`78b5cef474c9739cb9f75b71091b701cc4bdaf54c6a2bd8edaf4f71b9e6025fa`.

Owned v203 passed the mixed ON/OFF case. The enabled peer received no offers,
never held an origin and published no readiness ACK. It retired its observer at
the startup deadline; the disabled peer never created a coordinator. Both stayed
connected and their native input sequences advanced from 1872 / 1874 to
2047 / 2048 during the three-second postcheck. Evidence is retained in
`work/relay-auto-v203-result.json` in the workspace parent.

The final review additionally preserves the exact cached readiness decision
when a pre-commit held attempt is declined, and the UI explicitly describes the
round-transition safeguard. The successful activation path is unchanged.

88 C++ tests and 446 PSP regression tests pass. Tests cover immutable offers,
common origins, timing skew, sequence wrap, stale/wrong scope/profile/slot/nonces,
neutral-checkpoint rejection, held-cut admission, unpublished ACKs, cancellation,
OFF/stock peers and real relay-client transport through a local wire fixture.
Windows Release and Android ARM64 builds succeed. Core/HLE risks remain at native
input boundaries, connection retirement and checkpoint replay; these changes do
not alter the serialized savestate format.

## 2026-10-25: Require a shared completion acknowledgement before bounded stop

The owned 1F channel now has a separate completion packet. It carries the
authenticated startup session, round epoch, common first sequence, local slot
and completed frame. A bounded peer publishes that packet repeatedly and keeps
its native inbox alive until the other peer reports the same target. Malformed,
wrong-slot, wrong-session, wrong-epoch and stale-target packets are rejected.

Owned v199 passed this handover under 80ms one-way delay, +/-20ms jitter, every
seventeenth packet dropped and a measured 10-second gameplay-packet outage.
Both Windows peers completed exactly 600 added-1F updates and confirmed frame
599. They produced 34 and 22 corrections, independent literal references and
live returns; every check matched RAM, registers, emulated ticks and scheduler
runtime. The slower peer waited 338 bounded drain polls for the peer completion
acknowledgement. The old v198 teardown race did not recur. This remains an
owned localhost bounded experiment; the overall result stays false and it does
not activate production multiplayer, full rounds, rematch or Android.

The completion packet is an experimental control message, separate from native
Tekken traffic. It does not authorize a new round or reuse a transport epoch.
Shared authenticated round handover, native queue retirement, rematch/lobby
return, replay-pause performance and Android/WAN/relay qualification remain
gated. Ordinary native networking and savestates are unchanged.

## 2026-10-25: Both owned 1F peers complete the 600-frame drain

Owned v197 ran c9515a1 with 80ms one-way packet delay, +/-20ms jitter,
every seventeenth packet dropped and a measured 6.109-second complete gameplay
packet outage. Both peers completed exactly 600 added-1F updates from native
sequence 600, with confirmed frame 599. Peer1 completed 35 corrections, literal
references and live returns; peer2 completed 31 of each (155/130 replayed frames).
RAM, registers, emulated ticks and the new scheduler-runtime fingerprint matched.
Peer2 polled the final confirmation drain 481 times without advancing the head;
peer1 was already confirmed at its target. Both released their checkpoints and
stopped in one-frame-window-complete. No native-0F continuation is implied.

This is a bounded Windows-loopback result. The canonical overall passed remains
false because the fixture intentionally stops before full-session checks. The
fault proxy recorded 534 delayed and 56 dropped packets, no overflow or errors.
At the last retained live sample (frame570), correction average/max times were
227.5/501.0ms and 224.3/618.4ms; independent reference average/max times were
185.1/484.0ms and 181.3/415.2ms. These diagnostic replay pauses remain too large
for a playable claim. Capture averaged about 11.6ms on each peer in this run.

Evidence is parent work/tekken-owned-netlab-v197-20261021/packet-delay-result.json,
the per-node bounded-runtime-original-result.json files and exact source/runner/
executable hashes in work/one-frame-live-v197-evidence-v2.json. Both owned PIDs
were stopped after preservation using their saved executable identity. All87
C++ checks and all446 PSP regressions passed; Windows GUI/headless release and
Android ARM64 debug builds passed before this run. Android is still compile-only
for these changes; the delivered APK was not replaced and does not expose 1F.

The follow-up v198 increases the exact target to 900 frames and outage to ten
seconds with the same fault policy. It is not yet qualification evidence.
Full rounds, shared epoch handover, rematches, recovery, performance and actual
Android/WAN/relay play remain unfinished and gated.

## 2026-10-25: Drain the exact bounded input head before retirement

The continuous experiment now stops requesting new local frames once its configured
frame target is reached. It continues the native network tasks and runs pending
corrections until the completed tail is truly confirmed. Previously it kept adding
speculation while testing CanRetire, which could run the bounded experiment into
the native round-reset fence. Missing final input is never fabricated; a 30-second
host deadline rejects an incomplete tail. Coverage still needs three corrections.
A delayed window still stops after cleanup rather than falling back to native 0F.

GGPORollbackDeferred now checks out-of-order final native samples for both player
roles with 1F delay and 32-bit sequence wrap, including a missing confirmation gap.
Correction-only preparation drains that gap, preserves the four-frame head and
matches the delayed local/remote inputs without consuming a fifth local sample.
The owned fixture waits for both bounded peers to finish and retains the latest
runtime-verified live reports for timing evidence before resources are released.
This changes only the explicit bounded coordinator. Full match/reset/epoch handover
and cross-device qualification are still required; no capacities are increased.

## 2026-10-25: Retain the unbilled scheduler runtime slice

The scheduler bills nt.runForClocks at context switches. Its
lastContextSwitchUs is absent from ordinary savestates and rebased on load.
A new regression within AdhocPdpCheckpoint proves that an ordinary restore
loses the running thread's nonzero unbilled prefix. The CPU time, thread state
and subsequent work are identical; restoring a rollback-only runtime sidecar
makes two repeated restores produce the original full runtime instead.
Invalid thread, tick, time and future last-switch values reject without writing.

In-memory PDP snapshots, rolling captures, replay restart and recovery-head
restoration now retain that sidecar. Restore requires the same current thread,
exact emulated ticks and exact microsecond cut before setting the original
last-switch timestamp. The continuous literal-reference fingerprint separately
checks the runtime clock and reports both sides; a hidden scheduler difference
now fails immediately even before a game copies it to RAM. This is a demonstrated
checkpoint omission; the rare v191 float mismatch is not yet conclusively tied
to it. The game writer is 08861C7C (swc1 f20,0x2C(v0)), observed without changing
its value. Follow-up live qualification must still pass full RAM/CPU/time checks.

Regression risks are restoring the clock under the wrong thread/cut or omitting
it from a recovery path. All four full restore paths check identity/time and fail
closed. Existing serialized sections, syscall arrays and ordinary savestate
loading are unchanged. Only explicit in-process rollback checkpoints use this
sidecar; game code, hitboxes, damage and frame timing are not patched.

The earlier 1F automatic abort rearm candidate (5eba76f) was withdrawn in cb90de6:
the startup routine currently reuses its launch attempt and roundEpoch=1. Fresh
negotiation and stale-message rejection must precede any automatic delayed-session
rearm. A new C++ object alone does not establish a fresh shared epoch. The 1F stop
barrier remains in place while that protocol is unfinished.

## 2026-10-25: Correction report overhead and transport epoch evidence

Commit 9599d4a caches the two bounded fighter-block hex strings when a peer audit
sample is recorded. Repeated report writes reuse those strings, preserving the
JSON fields and raw fighter bytes while removing repeated 32 * 2 * 0x930-byte
formatting from the report path. A follow-up change also avoids writing a full
diagnostic report inside every continuous correction handoff; the existing
30-frame cadence and failure reports remain. This is host diagnostic work only.

The rebuilt v195 owned pair reached roughly frame 923/931 with 43/58 verified
corrections and 204/268 replayed frames. No RAM mismatch occurred in that run;
RAM, registers and emulated ticks matched at the available checks. It then stopped
for the existing transport lifetime fence: one peer reported a native reset before
queue clearing and the other reported a PDP transport epoch change. The immutable
v196 terminal-probe result instead contains continuous phases at 750/740 frames
and 40/39 completed literal references, then a debugger timeout. Later native
reports contain an epoch error after fixture shutdown. Those cleanup errors
are not evidence of an in-test transport failure. Neither run verifies shared
reset/reconnect handover; strict replay and transport checks remain in place.

Host timing in v195 was still dominated by correction/reference replay work; report
writes averaged about 12--16 ms and were not the main multi-hundred-millisecond
source. The next implementation step is an authenticated shared epoch handover
that rebinds both peers after a confirmed disconnect, then re-establishes a fresh
rollback window before rematch or round continuation.

## Imported implementation

`ext/ggpo` contains the official GGPO `Sync`, `InputQueue` and `GameInput` core,
pinned to commit `7ddadef8546a7d99ff0b3530c6056bc8ee4b9c0a` of
https://github.com/pond3r/ggpo. The MIT license, upstream hashes and local
modifications are recorded there. `assets/ggpo-LICENSE.txt` carries the license
into Android packages; Windows redistributions must include that notice too.

GGPO's standalone UDP handshake/backend is deliberately excluded. It cannot
replace Tekken's existing PDP/relay/session binding automatically. Flycast's
integration was studied as an emulator callback reference; no Flycast sources
were copied.

`Core/GGPORollback.{h,cpp}` adapts the imported core to the verified 76-byte
Tekken 6 input format. It has:

- Save, load, advance and release callbacks, including actual GGPO replay.
- Fixed local input delay from 0 to 8 frames, with retained local input history.
- A bounded prediction window from 0 to 8 missing remote frames.
- Out-of-order confirmation handling, retransmission deduplication and conflicting
  confirmation rejection. Native 32-bit sequence wrap maps to relative frames.
- Experimental hold-last prediction with transient button flags cleared.
- Correction counts recorded only after successful restoration and replay.
- Session-local callback ownership and failure handling. One thread owns the
  session; this API is not safe for concurrent calls. A failed session cannot
  advance again. A failed state restore requires verified provider recovery or
  discarding the isolated emulator process.

The caller must bind the authenticated peer, private session and match epoch
before supplying input. It must negotiate compatible game/profile/delay settings,
transmit delayed local inputs and initial padding, and preserve future packets
across correction. The adapter itself performs no network I/O.

Only ULUS10466 is accepted by this input adapter. Tekken 5 Dark Resurrection
UCES00356 remains within the project's intended game scope, but its native input
profile has not been verified and is rejected by this adapter. This does not
claim that all regional releases or arbitrary ISO modifications are supported.

## Validation

The `GGPORollback` C++ test compares delayed/corrected execution against an
on-time reference for both player slots, input delays 0/1/2/8, sequence wrap and
600-frame queue rotation. It also tests prediction barriers 0/1/6/8, prolonged
confirmed-only execution, preserved local analog data, transient flags, invalid
and conflicting inputs, and save/load/update failures. Snapshot storage tests
verify individual retirement without invalidating snapshots sharing pages.

Native sample delivery also has a deferred 600-update regression for both slots
and delays 0/1/2/8. Initial ring seeds overlap later packet confirmations; reversed
delivery, duplicates, sequence wrap and future-window limits are checked against
an on-time reference. Neutral padding cannot be overwritten by pre-origin data.
The unchanged application-frame receive API remains available to callers that
already transmit delayed frame numbers.

A paired 1F model runs both player roles together for 600 updates. It checks
both players' selected inputs and state against an on-time reference after
reversed four-frame deliveries and duplicate retransmissions, including native
sequence wrap. Frame zero is agreed neutral padding; sample N belongs to
application frame N+1 on both peers. This verifies the adapter contract, not
native transport negotiation, game execution, or Android runtime behavior.

The requested live policy is 1F added delay. The native experiment defaults to
zero; an owned launch-only 1F qualification path is described below. Native ring seeds and incoming packets now use
`ReceiveNativeSample` and `ReceiveNativeSamplePacket`: both map sample N to
application frame N + configured delay, including native sequence wrap.
Pre-origin samples are rejected before shifting so old packets cannot replace
startup padding. `SeedNativeDelay` installs the negotiated neutral prefix only
on a fresh adapter; delayed native delivery requires this explicit priming.
Its caller must establish agreement before using it. The initial ring-prefix
limit subtracts delay from the future-input window. Enabling only GGPO's local
delay would violate the paired contract. Live activation requires a shared application-sequence origin,
agreement on delay and initial inputs before either peer switches, consistent
mapping of both initial ring entries and subsequent packets, and a safe round
transition/drain path. Automatic-start peers can begin at different native
sequences; inserting padding independently there is unsafe.

The launch-only localhost option `--tekken6-rollback-core-start=600` selects a
planned common native origin (allowed range 240..1200, no audit mode). The
coordinator preserves that readiness cut while its bound receiver and checkpoint
provider become ready, with a 30-second startup limit. Missing the origin fails
the experiment. Omitting the option preserves automatic startup. Reports include
`plannedFirstSequence`, actual `firstSequence` and `addedInputDelayFrames`.
Selecting the same origin is only one startup prerequisite; this option neither
negotiates readiness nor authorizes 1F activation. Admission, replay and strict
peer-comparison checks remain unchanged.

`DelayStartAgreement` implements a host-only startup gate for that policy. It
requires a fresh session ID, round epoch, common starting sequence, profile and
checkpoint digests, and exactly 1F delay. The caller must hold locally at the
exact sequence and publish readiness before consuming a matching opposite-slot
readiness message to obtain a single-use GGPO configuration. Duplicate matching
messages are allowed; mismatches, cancellation, clock reversal and timeout
invalidate the attempt. The gate is noncopyable and owned by one CPU thread.

This gate does not implement authentication or socket transport. Its caller
must verify the digests, bind/authenticate the opponent, retain/retransmit exported
readiness even after configuration consumption, coordinate cancellation, and
provide the actual game hold and safe recovery. The owned qualification caller
below uses it; normal gameplay does not activate it.
Tests cover rejection cases and use two gates to start the paired 600-update
1F model. Native agreed checkpoint construction, transport integration, safe
startup padding and round handover remain unqualified.

`DelayReadyMessage` defines an experimental 96-byte host-control payload. Bytes
0..3 are ASCII `T6DR`, byte 4 is version 1, byte 5 the sender slot (1 or 2),
byte 6 delay 1, and byte 7 reserved zero. Bytes 8..23 carry the attempt ID;
24..27 the round epoch and 28..31 the application starting sequence, both little
endian. Bytes 32..63 carry the profile digest, 64..95 the checkpoint digest.
Decode rejects wrong length/version/reserved fields and invalid identifiers,
and leaves the output untouched on rejection. The gate rejects a decoded plan
that differs from its locally verified plan and invalidates that attempt.

These bytes must travel on an authenticated host-control route and must never
be injected into Tekken's native datagram parser. No such route is wired yet.
Tests cover an independent byte-layout vector, all truncated lengths, every
single-byte identity mutation, and a lost readiness followed by retained-message
retransmission after the sender consumes its configuration. The paired model
then completes 600 updates with 1F on both sides; this is not a socket/game test.

`DelayLoopbackChannel` adds an owned, nonblocking localhost UDP research route
for those messages. It binds an ephemeral port on 127.0.0.1, freezes the expected
peer port, filters unrelated endpoints and wrong-sized datagrams, and limits
each receive call to 16 datagrams. Calls must remain on the owning thread.
The caller owns network initialization and retains readiness for retransmission.
This is endpoint filtering, not peer authentication. It does not use native PSP
sockets, guest memory, the relay, or an Internet transport.

The socket test exchanges readiness between two real local UDP endpoints,
rejects a third endpoint, exercises duplicate delivery after one gate has been
consumed, and checks thread ownership and close/reopen behavior. Both gates
produce 1F configurations. All 86 C++ tests pass and Windows Release headless
and Android arm64 debug build. Android runtime is untested. The emulation-loop
qualification caller below now uses this channel. Shared full-game state
qualification, recovery and coordinated round transitions remain outstanding.
All 446 PSP regressions pass. Evidence: parent
work/one-frame-channel-{focused,all,psp,release,android}.log.
The main Windows GUI executable was left untouched while another task used it.

### Owned native 1F startup qualification

`--tekken6-rollback-one-frame=ATTEMPT:FILE` opts into a bounded localhost
qualification path and requires a planned core start. ATTEMPT is a fresh nonzero
32-hex-digit ID. At the held native frame each CPU owner opens an ephemeral
127.0.0.1 UDP port and reports it. FILE must be published atomically by the owned
test coordinator as exactly two little-endian bytes containing the opposite
endpoint's port. The file binds an endpoint; it cannot authorize 1F activation.
Both game processes must exchange and validate real readiness datagrams.

The profile digest hashes the actual original instruction words at the verified
readiness, shadow, simulation and scene signatures. The input-checkpoint digest
hashes a versioned domain, common native sequence and both slots' real normalized
wire words at that cut, including their auxiliary words. Local analog bytes are
preserved for delayed staging, but are absent from the native wire projection.
This digest identifies a shared input checkpoint, not equal role-dependent full
emulator states. The existing raw peer-state comparison is unchanged.

The 1F warmup binds the real receiver while traffic still flows. Observer copies
are retired before activation while the native game processes the original
receives. Startup seeds are read from its real ring. Fault/epoch/queue checks
remain active; no queue capacity is increased or network input fabricated.
The coordinator recognizes its own explicit readiness hold while requiring both
real ring records before starting the checkpoint provider. Readiness is retained
and retransmitted after one peer consumes its single-use configuration.

`NativeDelayWindow` checks every delayed local input against the exact previously
consumed native ring record, including analog bytes and valid consumed flags.
Only the explicitly agreed first update accepts neutral padding. Default staging
still requires equality to the current native record. Both roles, modulo-300 and
32-bit sequence wrap, corrupt analog bytes and invalid prior flags are tested.

Startup errors and failed 1F corrections require stopping the owned process.
After a confirmed qualification window the coordinator releases resources and
stops at `one-frame-window-complete`; it does not resume native 0F gameplay or
mark the overall session passing. Coordinated round handover and production
disconnect recovery are still required. This path is restricted to the owned
localhost fixture; it does not authenticate Internet peers or use the relay.

Owned Windows run v178 activated 1F at common native sequence600 on both peers.
The later original reports recorded315/302 updates and five GGPO corrections,
five independent literal references and five live returns per peer. A changed
PDP transport epoch then stopped the experiment. The immutable harness remains
overallfalse. Its fault fixture forwarded183 delayed packets under80ms one-way
delay with20ms jitter and no drops or fixture errors. This is bounded live1F
coverage, not a completed match or demonstrated stable rollback.

The next attempt v179 is invalid: unrelated discovery logins tripped the strict
owned-MAC guard before gameplay. Its subsequent timeout cleanup does not identify
v178's first transport reset. The fixture can now bind discovery at127.0.0.2
with separate UDP aliases; the research server check accepts only the two exact
loopback addresses127.0.0.1/127.0.0.2. All identity, epoch, admission and raw-state
checks remain unchanged. Passive static reason tags now identify each PDP
checkpoint invalidation in logs and the failed-session report. Reproduction with
the isolated endpoint is still required. Neither resetting an epoch nor ignoring
a raw peer-state difference is permitted as recovery.

The current Android build contains the shared implementation but does not expose
the localhost1F qualification as playable PC/Android rollback. Android runtime,
coordinated round handover, rematch/reconnect and Internet/relay qualification
remain untested or incomplete. Test packaging can use a separate application ID
so the regular PPSSPP install and its private data remain separate.

Current shared source passes86 C++ tests,446 PSP regressions and10 real fixture
socket checks. Isolated Windows Release and Android arm64 debug builds succeed.
The separate test APK is org.ppsspp.ppsspp.rollbacktest, version1200441; manifest,
ARM64 contents, ZIP integrity and v1/v2 signatures were checked. Android execution
remains untested. Evidence: parent work/one-frame-final-{all,psp}-20261024.log,
one-frame-isolated-server-release.log, one-frame-live-android-20261024.log and
one-frame-test-apk-20261024.log. The package init script is retained in parent work.

Owned v180 reproduced the reset after319/306 updates, five corrections and five
literal references/returns on each peer. v181 reached406/419 updates with4/5
corrections before failing. Its real discovery history records peer2's30.0s
control-read timeout before peer1's disconnect cleanup. This is separate from
packet-delay faults and occurs before the harness closes its server. Original
reports remain failing; the bounded history and opcode counts contain no packet
bodies or names. Eleven fixture socket checks cover timeout recording separately
from strict identity rejection.

The control gate now yields fresh CPU checkpoint leases to a waiting discovery
worker. Recursive work under an already held CPU lease can finish; cancellation
clears the worker's pending state. A real mutex/thread test checks these cases
and rejects a fresh CPU barger before the waiting worker runs. Host-only wait
counts/current/maximum durations are diagnostic and are not serialized or used
to admit replay. The worker still acquires its existing gate before any I/O;
there is no keepalive bypass during a retained restore. Existing30s server
timeout, transport epochs and replay checks are unchanged. This addresses a
possible starvation path, not a proven completed fix until paired qualification.
Windows builds,86 C++ tests,446 PSP regressions and Android arm64 compilation
pass (parent work/one-frame-worker-priority-*). The APK already delivered as
version1200441 remains preserved separately. Android execution is still untested.

v182 still failed at282/295 updates with4/5 verified corrections/references/returns
under80ms+/-20ms and173 faulted packets. The real control server timed out peer2
after30.016s. Worker wait maxima were17.833s/35.643s, so priority between leases
does not solve a lease held throughout a long restore/replay/reference interval.
The source now records count/total/max/last host durations for capture, restore,
release, fingerprint, correction and independent reference. These measurements
cannot authorize inputs or relax timing checks. Use them to identify the long
operation before changing any freeze/keepalive policy. The fixture timeout and
first original failures are preserved rather than made passing by a longer wait.

Rolling capture reports also expose bounded `captureStageTiming` aggregates for
each serialization stage, separated into measure/write passes, and native ATRAC,
SAS and page-store costs. `reportTiming` measures diagnostic JSON/file overhead;
its count excludes the report currently being written. These are CPU-owner,
host-only observations, retained outside serialized PSP state. Ordinary saves do
not enable the capture profiler. Synchronization, audio cloning, snapshot budgets
and correction/reference equality checks remain unchanged.

Owned v190 completed 120 observations at720/721 updates, with37/30 verified
corrections, independent references and live returns. Both peers recovered after
the6.172s outage and were connected at the final check. Overall qualification is
still false because the3600-update target/released audits were not completed.
The canonical packet-delay-result.json precedes fixture shutdown; subsequent
epoch errors in capture-profile-original-result.json are cleanup observations.
Capture profiling measured page storage averaging11.858/12.818ms, followed by
the RAM serialization copy at2.958/3.493ms. Report writing averaged16.8/21.6ms.

Page capture now retains the preflight's exact matching-page references instead
of scanning their bytes again. New pages copy valid bytes directly into their
allocation. Partial-page lengths remain checked before sharing, and all new
pages must fit the existing budget before allocation. Failed captures retain no
temporary references or capture ID. Regression risks are page ownership,
partial-page reads and budget accounting; the store tests cover rejection/retry,
retirement, size changes and independently restored correction branches.

v183 timing evidence reached488/501 updates and14/15 verified corrections,
references and live returns before the same30s control timeout. Serialization
maxima were tens of milliseconds, while correction/reference maxima grew to
20.38/20.32s and the worker waited40.71s. Host presentation during replay is now
withheld through the existing forceNoFlip path; PSP GE rendering, emulated
VBlank/timing and input/state checks still execute. A host-only suppressed-present
counter is reported and is not part of the savestate format.

With that change, owned v184 completed one PC's600-update1F window with17 GGPO
corrections,17 independent literal references,17 live returns and matching full
user RAM/registers/ticks; all its checkpoints released. The other PC reached597
updates and18 matching corrections/references/returns, then failed its bound inbox
after the first PC's deliberately bounded stop. Maximum worker waits were0.774s
and0.915s; no control-read timeout occurred.518 packets were delayed under the
same80ms+/-20ms policy. This validates a bounded improvement, not coordinated
completion or a playable whole session. Overallfalse remains. The strict peer
comparison rejects these stopped/non-passing reports, so no peer-state equality
is claimed. The original harness additionally raised CPU-not-started when it
queried the intentionally stopped PC; that original error is preserved. The owned
wrapper now records such bounded stops separately without running live-resumption
checks or marking the run passing. Windows/Android builds,86 C++ and446 PSP
regressions pass (parent work/one-frame-replay-present-*). The delivered APK
version1200441 remains unchanged. Next qualification: longer1F sessions under
loss/outage, terminal handover, rematch/recovery and actual Android/direct/relay.

The longer v185 run used80ms+/-20ms, every17th drop and a measured6.094s complete
gameplay-packet outage. It advanced from180/197 before the outage to209/214,
with one verified correction/reference/live return per peer. It did not recover
fully. The first error is journal status2 (Full) while recording at position8592,
not a demonstrated replay divergence. Continued live polling exhausted retained
history after the gap; the other peer then lost its transport epoch during cleanup.
Worker waits stayed below0.42s and control-read timeout did not recur.74 packets
were delayed and17 dropped; both recovery-send selection counts were0. Originals
and the first failure remain preserved in tekken-owned-netlab-v185-20261021.

The native resend planner's zero-delay stall condition was still fixed at native
lag8. Explicitly negotiated1F maps native sample N to application N+1, making
native lag7 the corresponding prediction barrier. The planner now takes only
added-delay0/1, keeps0F's original8-frame rule, and uses7 only for active negotiated
1F. Unsupported delay is rejected without changing the output. Both player roles,
mode isolation, poll bounds, real queued batches and rejection preservation are
tested. The sender still validates each of eight real retained records and uses
the native writer; no input/confirmation is fabricated and no capacity is raised.
Windows/Android builds,86 C++ and446 PSP tests pass (one-frame-recovery-credit-*).
Live outage recovery with this change remains to be qualified.

Owned v186 selected real resend batches240/125 times, so the1F recovery credit
is now exercised. It still failed at207/202 updates: the first peer reported
bound-inbox fault4 (Full), then the second lost its transport epoch during
cleanup. The fixture delayed116 packets and dropped141 under the same loss/outage
policy. No control-read timeout occurred. Original failures remain preserved as
recovery-credit-original-result.json; the run is not passing recovery evidence.

The bound observer inbox is now drained at the signature-checked native receive
return as well as the simulation input cut. This retires real received copies
between input updates, including resend bursts. GGPO Receive only queues confirmed
inputs; it cannot restore a pending native update. Corrections still begin at
PrepareFrame on the existing input boundary. Replay/reference paths do not drain
live traffic. The observer inbox remains32 packets and the journal8192 effects.
Keeping that receive cut alongside both reset barriers requires ten fixed owned
execution cuts. The generic boundary test executes all ten and rejects eleven.
A deferred1F regression delivers confirmations during pending updates for both
roles across sequence wrap, requires no early restore, and compares corrected
execution with an on-time reference. Native epoch/admission/state guards remain
unchanged. This affects execution-hook scheduling; paired outage recovery must
be qualified before treating it as stable. No serialized state changes.
Windows/Android builds,86 C++ tests and446 PSP regressions pass. Logs are
parent work/one-frame-receive-drain-* (the completed PSP log is psp-rerun.log).

v187 exercised that drain and resumed after its measured6.157s outage, reaching
362/372 updates with10/11 matching corrections, literal references and live
returns. The inbox did not overflow. It still failed: the first discovery
connection timed out after30.015s, and replay plus literal reference reached
15.600s+15.763s while its worker waited31.375s. The harness also recorded a real
debugger-response timeout. Original failing reports are preserved as
receive-drain-original-result.json. This proves bounded input recovery, not
stable or playable latency. The fixture delayed1686 packets and dropped239.

An owned restore can now explicitly pin its existing control-server socket in
the retained control lease. While blocked on that lease, the discovery worker
may send only the existing one-byte PING opcode at the existing2s interval. It
does not receive, parse, reconnect, invoke callbacks or touch the guest/peer list.
The CPU keeps the same control gate throughout restore and reference; PDP I/O
and all replay/epoch/admission/state checks remain frozen. A separate mutex
serializes the single-byte send with capability removal before the gate unlocks.
Socket identity change or a write error invalidates the capability and prevents
checkpoint eligibility; it never closes or replaces a socket from this path.
Ordinary leases do not enable this behavior. No serialized state changes.

The real TCP socket regression checks repeated PING bytes while the gate stays
held, unread incoming server data, rejection without lease ownership, duplicate
pin rejection, cancellation, socket replacement, real write failure and ordinary
lease isolation. Host-only ping/failure counters are diagnostic. This changes
the research freeze policy for control keepalives; it does not make slow replay
playable or establish disconnection recovery. Native paired qualification is
still required. Windows and Android builds,87 C++ tests and446 PSP regressions
pass. Logs use parent work/one-frame-control-heartbeat-*-verified.log. Repeated
live outage qualification remains pending. The delivered Android1200441 APK
is preserved separately; this does not enable Android1F gameplay.

v188 retained its real control connection through a35.811s worker wait, with
35/52 pinned PING sends and zero heartbeat failures. There was no discovery
TimeoutError. It still failed: peer1 filled the8192-effect journal while recording
at position11513 (status2, replay0). Final reports show250/237 updates and5/7
verified corrections/references/live returns; peer2's final report remains in
continuous replay, not a passing completion. The harness recorded a debugger
timeout and later closed its fixture. The6.187s outage resumed from180/184 to
later progress.2153 packets were delayed and267 dropped. Originals remain in
control-heartbeat-original-result.json. This validates bounded keepalive behavior,
not playable performance or full recovery.

Owned1F direct-PDP prediction waits now pace empty native polls. At the verified
input cut, with no pending frame/scene ticket or HLE network request, a host yield
returns at the same PSP PC. Readable native sockets bypass pacing; actual queued
input batches flush without pacing. Otherwise a poll becomes eligible after10ms
to continue native retransmission. The host remains responsive without generating
extra PSP instructions, ticks, controller samples or empty journal effects during
the yield. Replay/reference, default0F and relay handles retain their existing
behavior. No packet, confirmation, queue capacity or replay admission is changed.

The execution-boundary regression yields three host frames with identical PC,
register and guest tick values, then verifies exactly one instruction resumes.
The pacing check bounds empty polls over a second and exercises I/O wakeups,
sequence changes and host-clock/wrap edges. This changes live guest scheduling
at a stalled prediction boundary; matching native correction/reference and
paired recovery tests remain necessary. No serialized state changes.
Windows and Android builds,87 C++ tests and446 PSP regressions pass (parent
work/one-frame-prediction-pacer-*-verified.log). Native paired qualification
remains pending; Android execution is still untested.

Owned v189 completed all300 observation iterations without a local failure or
harness error. After the measured6.156s packet outage it reached1230/1219 native
updates with67/65 corrections, matching independent literal references and live
returns. Both CPUs were advancing and both control connections remained connected
in the final postcheck. Bound-inbox and heartbeat failures remained zero. The
fixture delayed2795 packets and dropped197; it recorded no identity/overflow
errors.1355/1173 host yields exercised the pacer. Worker wait maxima still grew
to15.720s/11.953s, so playable speed is not established.

The run remains overallfalse: it did not reach the3600-update qualification
target or release a completed native audit, and the unchanged strict peer
comparison rejects it as invalid for that reason. No full-round, terminal drain,
rematch, reconnect, Android or WAN/relay success is claimed. Canonical evidence
is tekken-owned-netlab-v189-20261021/packet-delay-result.json, sampled before the
fixture closed normally. Later per-node reports are preserved separately as
prediction-pacer-original-result.json, including any teardown effects. All owned
processes were stopped by saved PID/executable identity. Next: profile remaining
replay/snapshot work, qualify complete shared round handover and actual Android.

`Tools/rollback/verify_ggpo_game.py` drives **actual offline Practice gameplay**:

1. Starts its own headless emulator with a copied memory stick and WLAN disabled.
2. Connects GGPO save/load/free callbacks to the bounded checkpoint history,
   including native ATRAC decoder snapshots. Unique capture IDs distinguish
   different branches of the same simulation frame.
3. Applies GGPO-selected inputs at the verified native input consumer and lets
   the game execute normally to the next input update.
4. Compares on-time execution against eight missing/predicted updates followed
   by an actual eight-frame GGPO correction and eight confirmed updates.
5. Requires equality of all 24 MiB of user RAM, all exposed CPU registers, PC,
   ticks and emulated time. Requires different RAM and fighter state before correction,
   and releases
   all captured snapshots afterward.

The controller uses the unit-test executable's `--ggpo-replay-bridge` subprocess
mode to service synchronous GGPO callbacks. It never reenters a CPU run-loop from
a WebSocket callback. This mode is absent from Android and interactive PPSSPP.
Install `websocket-client` in the test Python environment before running it.
Arguments are documented by `--help`. The input fixture is 28-byte records
(six little-endian words plus one auxiliary word); entries 220..235 are used.

`--deferred --input-delay=1` verifies the native sample mapping with one agreed
neutral prefix update. On 24 October 2026 this passed 17 real Practice updates,
an eight-update correction, full 24 MiB RAM/register/PC/tick/time comparison and
complete snapshot release. It uses fixture entries 220..236 and records the
actual added delay in `result.json`. Evidence is in parent
work/one-frame-native-game-20261024. This offline test moves the remote-input
fighter while the local-input fighter remains neutral; it does not qualify
non-neutral delayed local staging in the online shadow-input path.

The final shared-code builds pass 86 C++ tests and 446 PSP regression tests;
Windows x64 GUI/headless outputs are isolated under
outputs/PPSSPP-OneFrame-Mapping-20261024, and Android arm64 debug compiles.
Android live execution remains deferred by the user. The initial Android
invocation failed at Gradle plugin configuration; quoting the dotted property
argument corrected the invocation. One earlier PSP suite reported a reverb
volume mismatch; that report remains preserved. The final full suite passes.
Logs: parent work/one-frame-common-start-{all,psp,debug,release,android}.log and
one-frame-native-mapping-*. No default gameplay or ISO change is enabled.

The new `replay.checkpointHistory` action `release` retires one capture ID and its
native decoder snapshot. It retains the endpoint's stopped, offline, headless
guards. This introduces no on-disk savestate format changes or syscall changes.

## Rolling network checkpoint history

`SaveState::PdpRollbackTimeline` adds a bounded history of full-machine snapshots
sharing one retained PDP socket/effect journal. Each capture retains its own
native audio decoder state and pending PDP kernel-request checkpoint. Capture IDs
increase across corrected branches; they are distinct from simulation frames.

Restoring seals the current live head, restores a chosen retained capture, and
replays its recorded effects. `FinishPdpRollbackTimelineReplay` requires catching
up to the sealed ticks and effect cursor before resuming recording on the same
transport. Retiring snapshots discards journal entries by the earliest retained
**effect position**, rather than capture ID, since a new corrected capture can
belong to an earlier point. Release during replay defers journal retirement.
Capture IDs cannot be reused after all earlier snapshots have been released.

Limits are 2..16 retained snapshots, a 32..512 MiB serialized-page budget, and the
bounded 4,096-effect journal. The larger journal leaves room for repeated wait polls
before the first rollback snapshot is cut. The page budget excludes capture scratch space,
native decoder clones, SAS reverb history and allocator metadata. No on-disk save-state section or
syscall layout changes. Existing one-checkpoint experiments are preserved.

`Tools/rollback/verify_ggpo_pdp.ps1` tests this provider through GGPO in an owned
headless emulator and loopback UDP peer. The `replay.pdpMachineTest` endpoint now
also runs 144 synthetic guest-memory updates with 36 four-frame GGPO corrections.
It checks the independently computed confirmed model state after every correction,
actual incoming and outgoing PDP operations, no duplicate sends during replay,
retained socket identity, journal wrap/retirement, complete snapshot retirement,
and preservation of a packet arriving after the recorded head. It rejects unknown
and reused capture IDs. Prior pending kernel-wait and callback replay checks also
remain. Timer-requested HLE work is completed through an ordinary clock syscall in
the **test fixture** before saving; production snapshot safety checks are intact.

The default test is a synthetic network model inside an emulator, not a Tekken multiplayer
fight, active Adhocctl controller, relay session, Android runtime or 60 FPS test.
Actual offline Tekken 6 Practice corrections remain a separate regression test.
The timeline still rejects matching lifetimes, unsupported
transports, changed outgoing effects, unsettled HLE boundaries and unsafe replay.
No live session automatically creates a timeline or GGPO coordinator.

Before mutating the guest for a correction, the timeline retains a separate full
pre-correction head and native decoder clones. `RecoverPdpRollbackTimeline` may
restore that head after an incomplete or divergent replay, provided the transport
epoch, socket identities, game and stopped HLE boundary still match. It restores
kernel waits, closes the effect window, and discards all snapshots; the failed
GGPO session must first be destroyed and cannot continue. Recovery never rewinds
host sockets or consumes queued future packets. Changed transport or failed head
restoration remains a hard failure requiring isolated-process teardown. This API
requires a quiesced connected Adhocctl controller and still rejects matching sessions.

The network test also abandons an incomplete replay and deliberately requests a
divergent outgoing effect after restoring a pending receive. In both cases it
requires recovery of all 24 MiB of user RAM, GPRs, PC and ticks, correct kernel
wait removal, released history, preserved future packets and working subsequent
send/receive on the same socket. Recovering without a head and reusing a closed
timeline are rejected. The extra serialized head and decoder clones are outside
the page budget. Recovery capture adds cost; this is not a performance claim.

Regression risks are incorrect kernel-wait/timer restoration, escaped network
side effects, native decoder state and retained-memory cost. The owned-process
checks exercise the supported PDP path; they do not establish live-match,
relay, Android execution or realtime safety. Ordinary multiplayer does not start
these experiments. Savestate sections and HLE syscall ordering are unchanged.

The shared backend is intended for additional PSP fighting games. Tekken 6 is
the current compatibility priority; each other title needs a verified input/state
adapter and gameplay/network validation before enabling prediction for it. The
existing verified-build allowlists remain in place.

## Required before live activation

- A CPU/frame-loop coordinator at the verified online input readiness boundary;
  repeated readiness queries must not advance GGPO multiple times for one frame.
- A replayable state provider for an active multiplayer connection. Current
  connected-controller snapshots are verified only in the owned server fixture;
  matching lifetimes and actual fight restoration remain unverified.
  GGPO does not remove that restriction or make ordinary savestates network-safe.
- Safe replay of kernel/network callbacks and outgoing side effects, while
  retaining live sockets, private-room identity and packets received in the future.
- Peer negotiation, disconnect/desync recovery and rollback-window exhaustion.
- End-to-end PC/Android tests, direct and relay latency/loss/reordering tests,
  round transitions, rematches and returning to the lobby.
- Performance work: full serialized snapshot capture/restoration has measurable
  cost; passing deterministic replay does not establish 60 FPS rollback.
- A separate verified Dark Resurrection adapter and gameplay tests.

The existing measured PING / DELAY / ROLLBACK overlay is preserved. This isolated
test must not publish its numbers as live multiplayer metrics. When a production
coordinator exists, publish the applied local delay and successful GGPO correction
depth only for its bound live session; measure RTT through the actual peer route.

## Connected controller lease

A nonblocking CPU-owner `AdhocControlLease` excludes the FriendFinder worker while
serializing a checkpoint or restoring/replaying it. The worker drops its gate
while sleeping/paused, and observes shutdown while waiting for the gate. Recording
does not hold the lease continuously. Capture/restore reject a busy, disconnected
or pending controller, matching contexts, changed control socket, BSSID, group,
callback handlers or helper-thread identity. Controller mutations during an
effect window fail before their host I/O; shutdown releases the lease before join.

`verify_ggpo_pdp.ps1 -ActiveControl` starts an owned loopback TCP server, calls the
real Adhocctl init/login/group/callback paths, and repeats the PDP/GGPO corrections
with that connected controller. The fixture resumes only the dispatch flag to let
the background worker poll, without reentering a CPU run loop. It also proves a
queued lobby chat message is deferred while leased and delivered after release,
and recovers from an attempted disconnect rejected during replay. The CPU
checkpoint and native pending-wait guards remain enabled. This does not activate
online prediction, validate a real fight, support matching threads or prove relay
and Android runtime behavior.

Live read-only inspection of TEKKEN6v89 found the native callback counter at -3:
the completion action decremented it, but queued actions never incremented it.
`AfterAdhocMipsCall` now counts its object lifetime, covering queued, executing,
restored and cancelled calls without changing serialized action data. HLE shutdown
releases actions that were cancelled before dispatch. Nested/cancelled action
checks guard against returning to zero before all callbacks are released.
After the fix, five read-only samples in a real TEKKEN6v89 PC/Android fight
reported zero callbacks and eligible retained PDP transport metadata. This
performed no full game capture, restore, prediction or correction. Live activation
and end-to-end replay remain unverified.

Regression risks include host-control lock ordering and shutdown, callback timing,
changed lobby membership and packet retirement. Test ordinary multiplayer joins,
rematches and returns separately; the loopback fixture cannot certify those paths.

## Emulator-owned frame execution

`Session::PrepareFrame` / `CommitFrame` is an alternative to the synchronous
`Step` / `Correct` interface. It invokes no `advance` callback. The emulator can
select inputs at a verified native boundary, leave GGPO, run one complete game
input update through its outer CPU loop, then commit that frame with its ticket.
Both interfaces retain the same GGPO input queues, prediction policy, snapshot
callbacks and bounded history. Their execution contracts cannot be mixed within
one session. Capture/load/free callbacks still execute synchronously on the owner.

`PrepareFrame(&local, &frame)` may first restore an earlier checkpoint and return
a replay frame. Keep the same new local sample until a non-replay frame is
returned; local input is not re-added for replay. A null local pointer requests
correction only and returns `Idle` after catch-up. `Waiting` consumes no input;
`Idle` and `Waiting` leave the output unchanged. Ready frames carry a monotonic,
single-use ticket, relative simulation frame, replay flag and both 76-byte inputs.
`CommitFrame(ticket)` saves the resulting state only after the caller has executed
exactly one actual game input update. Duplicate preparation, wrong/reused commit
tickets, callback failure or API mixing faults the session. A failed or abandoned
game update requires provider recovery before a replacement session can start.

Remote input can arrive between preparation and commit on the owning thread.
A disagreement with the prepared input is corrected after that update completes.
Inputs arriving during catch-up stay in the bounded host queue until that pass
reaches its original head, then can schedule a further correction. Correction
counts/depth are published only when a replay reaches its original head; queue
retirement waits for another successful consistency check. Simulated frames and
predictions never advance confirmation: only contiguous real `Receive` records do.

The imported Sync core has explicit deferred rollback begin/end methods. Begin
uses GGPO's original earliest-mismatch detection, state load and prediction reset;
the emulator then commits replay frames until the original head is reached.
The existing synchronous correction path is preserved.

`GGPORollbackDeferred` checks 600 frames for each player role and delays 0/2/8,
including sequence wrap, out-of-order batches, repeated corrections, full prediction
barriers, confirmation during a prepared frame and during replay, idle requests,
misused tickets and failed capture/load/commit. It compares with synchronous
on-time GGPO execution and requires matching observed inputs and model state.

`verify_ggpo_game.py --deferred` drives actual offline Tekken 6 Practice between
prepare/commit calls. An eight-frame correction and eight confirmed continuation
updates match on-time execution across all 24 MiB user RAM, exposed CPU registers,
PC, ticks and time; the wrong prediction must first change fighter state. The
test supplies no advance callback and releases all retained checkpoints.
The owned network model can exercise the same interface with
`verify_ggpo_pdp.ps1 -ActiveControl -DeferredFrames`, retaining its PDP sockets,
controller connection, queued future packets and pending-wait recovery checks.

This is a frame-execution interface, not a production game hook or online release.
The CPU boundary adapter, peer negotiation and native confirmation/ACK handling
still need integration. Full network restoration remains restricted to stopped
owned headless tests; these APIs do not weaken those guards. Regression risks are
incorrect native frame boundaries, uncommitted updates, callback restoration,
confirmation retirement and accounting after partially failed replay. Windows,
Android execution, relay corrections and sustained frame rate need separate proof.

## Native confirmation boundary investigation

Static inspection of the locally dumped ULUS10466 executable maps the native
300-entry online queues as follows. These roles are not a negotiated rollback
protocol and require execution checks before an adapter may bypass native waits.

- Manager offsets +88/+92 track produced input; +96/+100 track simulation
  consumption. +104/+108 are advanced by the outgoing packet-building path;
  they must not be treated as verified remote acknowledgement counters.
- `089B7BE8` consumes an online input by requiring present bit 1, setting bit 4
  and advancing its consumption counter. Its offline path clears the slot.
- `089B7D74`, called by packet builders `089C430C` and `089C48B8`, sets bit 8
  and advances the outgoing cursor. This establishes transmission bookkeeping,
  not proof that the peer received or simulated that input.
- `089B86E0` rejects an already-present remote slot, copies the 76-byte record,
  sets its present flag, clears the next slot's flag and updates the producer.

Writing a prediction into the native queue and setting its present bit would
therefore cause the native late-arrival path to reject the real input. It could
also change outgoing bookkeeping and the next queue entry. A production adapter
must retain actual confirmations outside rewound guest state and handle this
conflict explicitly; setting native flags is not an acceptable confirmation
mechanism. The existing host inbox retains real arrivals but does not install
that game hook. The strict PDP effect journal also rejects changed outgoing
payloads, so corrected prediction needs an explicit network-effects policy.

### Native online replay probe and SAS reverb history

The headless-only `--pdp-replay-probe=REPORT.json` experiment waits for the
verified ULUS10466 online readiness cut in a disposable local multiplayer pair.
After 120 neutral input updates it captures a PDP timeline, records two native
input updates, restores, and executes those same updates through the outer CPU
loop. It compares all 24 MiB of user RAM (normalizing JIT/replacement opcodes),
exposed CPU registers and emulated ticks/time, and requires the complete PDP
journal head. It releases the history on success; divergence attempts recovery
of the pre-replay head. It never enables GGPO prediction or interactive rollback.
Existing readiness breakpoints are not replaced. Use only with owned clients
and private copied memory sticks, never a public lobby or someone else's match.

This real-fight check exposed a previously omitted SAS reverb delay-line history:
ordinary state loading resets that history, so subsequent audio samples written
into PSP RAM differed despite matching registers and timing. PDP checkpoints now
retain the reverb workspace, cursor, preset and parameters alongside the native
ATRAC clones. Capture/restore drains pending SAS mixing first. Restore validates
the complete reverb snapshot before mutation. The disabled effect does not read
its uninitialized workspace. No ordinary savestate section or version changes.
An active reverb adds 256 KiB per retained snapshot and recovery head, outside the
serialized-page budget (at most 17 histories for the 16-capture timeline limit).

The owned Windows two-client TEST 37 checks passed on local slots 1 and 2,
including threaded SAS mixing on the second check. Each recorded five native PDP
operations and matched every compared memory word/register/tick, with retained
connection and no remaining checkpoints. Separate tests reproduce reverb tails across wraparound,
multiple presets including Echo/Delay, and rejection of malformed history.
This proves unchanged-input checkpoint replay, not wrong-prediction correction,
Windows/Android interoperability, relay behavior, rematches or 60 FPS performance.
The production input hook, prediction/confirmation and peer negotiation remain
incomplete; the playable online rollback feature is not enabled by this probe.

### Native GGPO correction over a recorded online window

The headless-only `--pdp-ggpo-probe=REPORT.json` runs a stronger owned test.
It records eight real ULUS10466 online input updates, restores that window,
and drives the ordinary CPU loop using GGPO's deferred prepare/commit tickets.
Confirmed remote records are withheld from GGPO so it predicts neutral input;
the captured confirmations are then delivered late and in reverse order.
The test requires a changed fighter structure before correction, one actual
GGPO correction of eight updates, and exact agreement with the on-time reference
across 24 MiB user RAM, exposed CPU registers, PC and emulated ticks/time.
Repeated native readiness polls do not commit another ticket or consume an input.
No recursive advance callback or display-frame-as-input-frame assumption is used.
Memory fingerprints drain pending SAS mixing before reading PSP RAM, matching
the snapshot provider's existing audio boundary.

This exposed a PDP receive replay defect: the request comparison treated prior
receive-buffer contents and sender/port output values as input arguments.
Receive replay now validates the actual input arguments and reproduces only the
writes performed by the recorded receive. Empty polls leave outputs untouched;
short packets leave the unused tail intact. Direct oversized peeks reproduce
their prefix and metadata writes; relay size checks only update length. An
unusual failed receive that partially changes its buffer is rejected rather than
guessing its write extent. Send payloads, destinations and syscall timing remain
strictly compared. Peer-info queries share the ordered effect journal, including
their original result, complete packed output, HLE cycles and logging epilogue.
Replays do not reread or rewind live peer receive timestamps. Peer-list queries
record their original length and full output buffer, bounded to 4 KiB (enough
for 20 packed peer records). Both paths execute the existing 100-microsecond HLE
delay through normal scheduling. Size-only queries do not depend on the prior
output length. Peer-name queries remain unsupported and stop the experiment.
The owned query regression changes host nickname data after recording and checks
that replay returns the original output without changing that host data. Ordinary Ad Hoc calls do not enter this retained-effect path.
The loopback provider test checks changed initial output bytes, empty polls,
oversized receives and short packets, alongside the existing 36 GGPO corrections,
144 replayed updates, retained sockets, future packets and recovery checks.

A speculative branch may consume every recorded effect yet end at a different
CPU time. It must never be promoted to live I/O. The explicit
`RestartPdpRollbackTimelineReplay` restores a retained full-machine capture and
restarts the journal without leaving replay mode or replacing the original
confirmed recovery head. It requires a complete, non-divergent effect stream,
unchanged transport, retained capture and stopped owned headless boundary.
Unknown/foreign captures, partial streams and divergent journals are rejected.
Final confirmed catch-up still requires the original exact ticks/effect head.
Malformed restore remains a hard failure; a failed correction discards its owned
test process rather than continuing a speculative game against the real peer.

The TEST 37 tests passed on local slots 1 and 2, with threaded SAS mixing:
wrong prediction changed fighter state, GGPO corrected eight updates, all
compared machine state matched, and checkpoints were released. Slot 1 covered
21 ordered effects and slot 2 covered 20. Ordinary confirmed play continued on
both owned Windows peers after correction. The second-player check exposed
a one-word peer timestamp mismatch that the recorded peer-list output fixes.
This is correction over an already recorded real network window, not automatic
prediction while genuinely waiting for new network input. No production app
installs these breakpoints or starts a coordinator. Peer negotiation, preserving
real confirmation/ACK behavior when bypassing a native wait, changed network
control effects, presentation/audio suppression and performance remain work.
Android builds alone do not establish Android execution or Windows/Android
interoperability. No Internet, relay, rematch or 60 FPS claim follows from this test.

Validation: 76 C++ tests passed. The exact CI PSP regression command completed
with 446 passed, zero failed and zero missing on retry. A prior run stalled in
`audio/mp3/getsamplerate` during the concurrent Android rebuild; a diagnostic
minidump was retained. Its cause is unconfirmed, and no fix for that stall is
claimed. Windows x64 and Android ARM64 builds passed; Android device execution
was unavailable. Ordinary savestate sections and HLE table ordering are unchanged.

### Native late-arrival insertion constraints

`verify_tekken_consumer.ps1` also executes the original remote insertion function
at `089B86E0` in constructed online managers. Its 24 cases cover both local
roles, ring indices 299/300, UINT_MAX, simulation one/eight updates ahead,
and an absent/present native record. An absent record accepts the real input
even with consumption ahead; a pre-existing presence bit rejects it without
replacing its bytes. The test verifies unchanged consumption/transmission
counters, native next-slot clearing and the unsigned producer-update behavior.
At UINT_MAX the successor ring index is 196, while the wrapped sequence is 0;
these are different native operations and cannot substitute for host sequence
ordering. Predicted data must remain separate from real presence flags, and
confirmed history must survive native next-slot clearing. These are native
function tests in an offline fixture, not a live missing-input game hook.

### Native packet confirmations into GGPO

`Session::ReceiveNativePacket` accepts a complete inner Tekken 6 datagram
already copied from the explicitly bound host inbox. It checks the entire
framing and every type-5 batch/tag before passing any frame to GGPO. Malformed
later batches and wrong tags cannot install an earlier input prefix. Non-input
messages remain the native game's responsibility; this API neither acknowledges
nor suppresses them. It does not authenticate a sender, unwrap private-room
headers or negotiate a session. Those remain required before calling it.

The ingress returns separate accepted, duplicate and out-of-window counts.
Conflicting real confirmations fault the session through the existing GGPO
policy. Output counts are left untouched on rejection or failure. Allocation
and callback failures also fault the session. No receive call advances the
simulation or claims a completed correction; execution remains on the owner.

GGPO tests feed reverse-order batches across sequence wrap and delayed local
inputs, compare corrected execution with the direct-record reference, and
cover malformed trailing batches, wrong tags, duplicates, empty/control-only
packets, stale/future inputs and conflicting records. The native PDP checkpoint
fixture also feeds actual successful UDP and relay receive copies from the
bound host inbox into GGPO for both roles, correcting a synthetic two-frame
model. This proves ingress through the existing transport, not a game match.
The real-game headless probe re-encodes its recorded native confirmations as
complete datagrams before delivery; it does not call them new network arrivals.
The shared API is available on Windows/Android, but production activation and
automatic bypass of native input waits remain unimplemented.

The packet-ingress checkpoint passed all 76 C++ tests and 446 PSP regression
tests (zero failures or missing tests). The eight-frame real-game recorded
window passed through the packet bridge on both local roles, with 20 ordered
effects each and exact RAM/register/time agreement. Confirmed play continued
on both owned peers after each role's correction. Windows x64 and Android
ARM64 debug 1200422 builds and APK signatures passed. Android device execution,
Internet relay matches, rematches and sustained correction performance remain
unverified. Earlier checkpoint audio-stall diagnostics remain retained.

### Internal CPU execution boundary

`Core_SetExecutionBoundary` registers one CPU-owner callback at a verified,
non-delay-slot guest instruction. Native JIT, IR and interpreter checks request
`CORE_REENTER_DISPATCH` and return before the instruction executes. The outer
CPU loop invokes the callback after draining queued owner work. This makes a
full-machine capture/restore possible without a debugger pause or recursive
CPU execution. A one-instruction resume allowance prevents repeated cuts at
the same instruction. The registration is outside normal savestates.

The nonzero ownership token prevents another caller from removing the hook.
Wrong-thread registration/removal and registration from inside a callback are
rejected. A callback can release itself. Callback exceptions or recursive
`Core_RunLoopUntil` calls stop emulation. Shutdown and memory reinitialization
remove the registration. A queued user pause is respected. Internal cuts do
not enter the user's breakpoint list, clear temporary step breakpoints, count
as user hits, or issue debugger pause/resume notifications.

The guarded PDP snapshot/effect APIs accept this scoped CPU-owner cut in
addition to a stopped CPU. Their isolated-headless, supported-game, retained
transport, control-worker lease and HLE-work checks remain enabled. No
interactive Windows/Android session is automatically started by this change.

`--pdp-ggpo-boundary-probe=REPORT.json` opts an owned headless process into the
existing recorded-window GGPO correction check through this hook. It verifies
eight actual native input updates, wrong-prediction fighter divergence,
ordered effect replay and exact RAM/register/time agreement. It also rejects
any debugger stepping transition between reference capture and correction.
The confirmations are still withheld/re-encoded recorded inputs. This does
not yet predict through a genuinely missing native remote record or prove
production online activation.

The `ExecutionBoundary` C++ test executes a MIPS loop under the interpreter,
native JIT, IR interpreter and IR JIT. It checks instruction execution exactly
once between cuts, simultaneous user breakpoint hit counts, owner/thread
rejection, delay-slot rejection, teardown, self-removal, callback exceptions
and recursive-run rejection. No normal savestate section or HLE table changed.

The execution-boundary checkpoint passed 77 C++ tests and 446 PSP regression
tests, with zero failures or missing tests. Both owned Windows player roles
passed the eight-frame correction with exact compared machine state, 16 ordered
PDP effects per role, zero debugger stops during correction, and released
checkpoints. Confirmed play and the connection continued on both peers after
each role's correction. Windows x64 and Android ARM64 debug 1200423 built, and
APK v1/v2 signature checks passed. No Android device was connected. Native
missing-input prediction, negotiation and production session activation remain
unimplemented; these builds are research artifacts, not playable online rollback.

### Separate native simulation inputs

The ULUS10466 adapter can stage a private 46,312-byte native input manager,
including its own two 300-entry record banks and presence flags. Four verified
execution cuts route the original copy and pair-consume functions through that
manager, then commit one consumed sequence to the original manager. The native
receiver, outgoing input bank, real input payloads and producer counters remain
separate. A predicted remote record never gains a real presence bit. A real
record already present receives the native read/consume flags; an absent record
remains absent so the original receiver can insert it later.

Staging requires a real, byte-identical local record, the verified instruction
profile, 32 MiB PSP memory and non-overlapping owned scratch. Transactions reject
repeated copies, premature/double consumption, changed managers and malformed
records. A separate bounded observer permits remote production up to eight
updates behind consumption; the public read-only observer remains strict.
A future ring slot can still hold flag 7 from its consumed prior generation.
The bounded adapter classifies it as missing using the producer sequence and
leaves it for native sequential insertion to clear; it never reads that stale
payload as a real confirmation.
Neither observer authenticates a peer or authorizes production prediction.

`Core_SetExecutionBoundaries` extends the internal CPU-owner hook to at most
eight distinct addresses under one token. A restore can request dispatcher
reentry while staying at the same guest instruction. Its one-instruction
resume allowance now survives that cache reentry, avoiding a duplicate callback
with a readiness result already changed by the owner. The four-backend MIPS
loop test exercises interleaved cuts and this reentry path.

`--pdp-ggpo-shadow-probe=REPORT.json` uses the separate manager for the recorded
reference, prediction and correction. `--pdp-ggpo-live-shadow-probe=REPORT.json`
opts one owned headless process into a single bounded missing-input experiment.
It waits for an actually absent native remote record, retains real local
records, controls the simulation readiness result/cache, and commits deferred
GGPO tickets after native pair consumption. Real remote confirmations are
harvested from the native receiver queue and deliberately withheld from GGPO
until eight updates. This is not the production bound-inbox receive path.

After correction, the live probe restarts the retained baseline and executes
an independent run with all confirmed input pairs and the same ordered I/O.
It compares 24 MiB of user RAM, MIPS/FPU/VFPU registers and emulated time exactly
between that run and the corrected branch. The original speculative head is
retained for failure recovery; a failed experiment discards its owned process.
No recursive CPU execution or target debugger stops are used for correction.
The original probe requires neutral physical controls. The separate local-control
probe below records and replays controller sampling while physical controls change.

### Quiescent logical input-cut return

Corrected inputs can change native instruction cost. The confirmed branch may
reach the same input sequence a small number of CPU cycles away from the old
speculative head. Forcing extra readiness polls to land on that exact timestamp
can overshoot it. The fixed-time checkpoint APIs retain their original exact
clock and kernel-wait checks.

A separate headless-only timeline API verifies the ULUS10466 readiness profile,
local role and both expected consumed sequences at an internal CPU cut. Its
transport return requires every ordered effect consumed with unchanged request
payloads and I/O timestamps, unchanged transport/epoch/control lease, and no
pending PDP requests, send targets or kernel network waits at either head.
Execution-cost drift is bounded to 1 ms. It validates a copy of the captured
socket metadata at the corrected cut, without changing the CPU clock, timers
or any pending wait age. Only the live probe requests this policy, after its
exact independent-reference comparison. Ordinary Windows/Android sessions do
not install a coordinator or call this return API.

The direct UDP and production relay C++ fixture covers successful bounded
return and rejection of incomplete effects, pending/current/orphan waits,
changed transport, non-headless execution and excessive forward/backward drift.
The original exact-time return still rejects the same timing difference.
No savestate section or HLE function-table ordering changed.

The headless live probe clamps both the cached native readiness bit and the CPU
result while its eight-update prediction budget is spent, local input is absent,
or a required owner lease is busy. Changing only the CPU result allowed a ninth
unprepared update through the native object's other readiness check. The probe
waits for every retained real input plus a confirmed next pair before capturing
the return head. Both correction and independent reference apply the same clamp
while replaying the remaining ordered I/O. This changes the simulation readiness
cache, not real payloads, presence flags, producers or outgoing records.

Validation on 19 October 2026: 78 C++ tests and 446 PSP regression tests passed,
with zero failed/missing PSP tests. Two fresh owned localhost Windows pairs
passed the live missing-input probe, one target role per pair. The other peer
was deliberately CPU-paused for approximately 250 ms to create missing input;
this is controlled fault injection, not an Internet/relay latency test. Each
target consumed eight updates while real remote records were absent, received
all eight actual native records afterward, performed one eight-frame GGPO
correction and matched the independent confirmed-input run exactly for the
compared user RAM, exposed registers and emulated time. Role 1 replayed 30
ordered effects and role 2 replayed 32. Both released checkpoints with zero
target debugger stops during correction, and confirmed native play continued
on both connected peers afterward. The other peer's deliberate pause is not
included in that target-only debugger-stop count. A prior recorded shadow
window also passed; failed intermediate diagnostics remain in the workspace.

Windows x64 and Android ARM64 debug 1200424 compiled; APK v1/v2 signatures and
ARM64-only payload were verified. No Android device was connected. The
interactive Windows app and Android APK do not activate this headless probe
or a continuous coordinator. Native-queue harvesting and re-encoded packets do
not prove the production bound-inbox path, peer compatibility negotiation,
general local-controller history, changed-I/O recovery, rematch/disconnect
lifecycle, sustained performance, catch-up presentation/audio suppression or
Windows/Android gameplay. Real measured live HUD values are not claimed.
These are research builds; playable automatic online rollback remains incomplete.


## Retained local controller sampling

The rolling PDP timeline now owns a separate, bounded `sceCtrl` sample journal.
It retains the post-rapid-fire button bits, both analog sticks and the original
guest-visible sample timestamp. The complete-machine checkpoint still restores
the guest controller buffers, latch, read cursor, sampling mode and timer state.
Physical controller state remains outside snapshots. Replay selects retained
samples without overwriting newly arriving host buttons or analog values.

Each request identifies the exact scheduled sampling tick, CPU clock, sampling
cycle and analog mode. Display vblank and controller timer callbacks forward their
existing instruction-overshoot value so the identity uses the scheduled tick.
Normal sampling still uses its original timestamp and behavior. A diagnostic
caught a legitimate ten-cycle difference in callback execution after changing
predicted inputs; matching callback execution ticks rejected the same scheduled
event. Replayed samples retain their original guest timestamp. This does not
move the CPU clock, change event deadlines or introduce an arbitrary tolerance.

The journal is CPU-owned, host-only and limited to 16,384 samples. Rolling
retirement uses the oldest retained **controller** mark independently of the PDP
mark; several samples can occur between identical PDP positions. Restart and
return require every sample consumed. Foreign/stale owners, missing/reordered or
extra sampling, changed mode/clock and capacity exhaustion fail closed before
writing the guest buffer or latch. A failure during replay requires restoring the
full original machine head before closing the history, or discarding the owned
process. Ordinary save-state fields/versions and syscall ordering are unchanged.
The separate one-shot `PdpRollbackSnapshot` diagnostic remains unchanged.

Host rapid-fire phase, timed button-press countdowns and vibration decay advance
only on the live timeline. Replayed vibration writes are suppressed. New physical
input and timed presses supplied during correction remain available afterward.
A user Replay stream cannot share the rollback journal; starting either during
an active conflicting stream is rejected or faults the isolated experiment.

`RollbackControllerHistory` exercises actual controller sampling and guest-state
serialization: both analog sticks, changing buttons, rapid fire, timed presses,
repeated replay, instruction overshoot at the same scheduled event, independent
history retirement beyond capacity wrap, foreign owners/marks, exhausted replay,
clock divergence, hard capacity and user-Replay conflicts. Rejected sampling must
leave guest buffers/latches byte-identical to their pre-call state. Raw new input
must survive replay. The full C++ suite contains 79 tests.

The headless-only `--pdp-ggpo-live-controller-probe=REPORT.json` uses actual held
local movement during the native missing-input experiment. After restoring the
first correction checkpoint it changes physical buttons and both sticks. It
requires the old controller samples to reproduce the corrected/reference run,
and the new physical controls to remain intact through both passes. The report
contains measured sample counts and a physical-preservation result. This remains
an isolated test, not a production coordinator or proof of sustained gameplay.

Regression risks include controller event identity, host-input ownership during
machine restore, vblank/timer delivery, replay retention and host haptic behavior.
The new journal remains inactive during ordinary play; normal HLE behavior still
requires both C++ and PSP regression suites. Windows/Android shared compilation
alone cannot establish Android execution, crossplay, real-time performance,
rematch/disconnect handling or the production packet-inbox path.


Validation on 19 October 2026: both final Windows target roles passed fresh owned
localhost fights with non-neutral local movement and deliberately late remote
inputs. Role 1 retained 18 samples and replayed them twice (correction plus the
independent reference); role 2 retained 24 and replayed them twice. Their ordered
I/O counts were 28 and 33. Both performed one eight-update GGPO correction,
consumed all eight real inputs after prediction, matched independent confirmed
RAM/registers/time exactly, preserved the new physical buttons and both analog
sticks, released checkpoints and continued native play on both connected peers.
Neither target was debugger-stopped during correction. The deliberate pause of
the other peer remains controlled fault injection, not a WAN measurement.

The exact final source passed 79 C++ tests and 446 PSP regression tests with zero
failed/missing tests. The stopped full-machine diagnostic also passed 36 repeated
GGPO/PDP corrections (144 resimulated frames), future-packet preservation, no
duplicate sends, pending waits and original-head recovery. Windows x64 GUI/headless
and Android ARM64 debug 1200425 built. APK v1/v2 signatures, version and ABI were
verified. No Android device was connected; the Android runtime and crossplay are
untested. Interactive builds still do not start a continuous rollback session.

## Continuous native inbox experiment

The headless-only `--pdp-ggpo-continuous-probe=REPORT.json` joins deferred GGPO,
the rolling complete-machine provider and the native receive inbox for an owned
localhost pair. It observes a successful native receive at a signature-checked
caller, then binds the existing socket, opponent MAC, source port and input tag.
Both the configured server and observed peer must be loopback addresses. It does
not add another socket reader or fabricate confirmation packets. The initial
pair comes from the verified native queue; subsequent confirmations come from
successful real receives retained outside guest snapshots. The inbox's existing
epoch, capacity and whole-datagram validation remain enforced.

The experiment waits for 120 native updates, then captures per-update states,
prepares GGPO tickets, stages the private simulation queues and commits only
after the corresponding native consumer finishes exactly once. A controller
lease covers each commit and its snapshot callbacks. A busy worker defers that
commit before any GGPO mutation. Prediction exhaustion, absent local input and
pending/orphaned native network requests take the native wait path. The live
prediction limit remains eight updates. No CPU run loop is called recursively.

A restored native queue can lag host confirmations already delivered to GGPO.
A separate replay context identifies the original sequence, head and local role,
with a correction depth of at most eight updates. Only that context permits
native producer lag up to eight plus elapsed replay updates, capped at sixteen.
It does not authorize additional live prediction, change real producer values,
mark missing inputs present or overwrite native packet payloads. The public
readiness observer and live staging retain their original eight-update bound.
An unsupported later replay root still fails closed; this is not general queue
rebasing or support for arbitrary repeated backlog.

Each live update retains its admission positions in both the ordered PDP journal
and controller journal. During correction it waits for those same two positions
before staging its prepared pair. Capturing a GGPO frame at the first readiness
poll does not mean the native update was admitted immediately in the original
run. Skipping its original wait changed the order of send/receive calls. The
bounded admission history rejects missing/overwritten records and passed
positions; it never weakens the journal's request, payload or timestamp matching.
Tests cover independent journal cursors, missing entries, overwrite and sequence
wrap, as well as both roles' replay-only queue allowance.

Each completed correction is repeated from the retained root using literal
copies of its selected input pairs, without advancing GGPO a second time.
Compared user RAM, exposed CPU/FPU/VFPU registers and emulated time must match the
first corrected run. This checks deterministic re-execution of the selected
pairs; it is not an independent second prediction algorithm, a peer desync
checksum or proof of Internet/Android equivalence. Both passes must consume the
complete ordered I/O and controller histories. Only then may the provider return
at the verified native input head. The original recovery state remains available
until that transition succeeds. Replayed sends never call the live transport.

This diagnostic ends only after at least 600 native updates, three successful
corrections and current input confirmation. It releases its snapshots, inbox,
execution cuts and scratch allocation, then allows ordinary native play to
continue. Reports count actual accepted native inputs, corrections, resimulated
updates, literal references, live returns and target debugger stops. The test
harness deliberately pauses the other owned peer to create late input. That is
local fault injection, not a measured WAN delay or a real-time performance test.

Regression risks include CPU update admission, controller/PDP history alignment,
snapshot owner leases, retained native queues and network-worker starvation.
Ordinary state serialization and HLE syscall ordering are unchanged. This path
remains inactive in the interactive Windows app and Android APK. Production
peer negotiation, private-room/rematch epochs, safe failure recovery, catch-up
audio/presentation, sustained performance and real Windows/Android direct/relay
validation remain required. The HUD is not supplied invented live measurements.

Validation on 20 October 2026: the final source passed 79 C++ tests. A fresh
owned Windows localhost pair passed the continuous inbox diagnostic with both
roles active at once. Role 1 completed 600 native updates with 31 corrections and
125 GGPO replayed frames; role 2 completed 601 updates with 33 corrections and
141 replayed frames. Every correction also passed a separate literal-pair replay
with exactly matching compared 24 MiB user RAM, exposed registers and emulated
time. Both peers released all checkpoints/inbox/cuts and reached the passed
state; debugger stops during correction were two and one. The real inbox accepted
602 and 609 normalized inputs across 314 and 321 datagrams.

This run validates simultaneous rollback in the owned localhost diagnostic. It
does not validate a whole match lifecycle, rematches, disconnect recovery,
public/relay paths, Android execution, performance or peer desync checks. The
repeat comparison uses each GGPO pass's selected pairs, so its scope is
deterministic machine re-execution. Failed intermediate diagnostics remain
retained separately from the final run.

Windows x64 GUI/headless and Android ARM64 debug 1200426 compiled. The APK's
version, ARM64-only native payload, GGPO license and v1/v2 signatures were
verified. No Android device was connected. Shared compilation does not activate
the continuous headless experiment in either interactive app.

## Shared core opt-in experiment (21 October 2026)

`Core/Tekken6RollbackSession.*` now owns the existing deferred session and native
execution-cut coordinator. The headless proof uses that same class. The shared
CPU loop polls an explicitly requested coordinator before processing its native
execution cuts, so the normal Windows app can exercise the tested adapter.

The launch-only `--tekken6-rollback-core-probe=REPORT.json` option is accepted by
both entry points and defaults to absent. It is not a persisted preference or a
production online-play switch. It requires ULUS10466, 32 MiB memory, the verified
readiness/getter/shadow-copy/consumer/route instructions and a configured localhost
server with an observed loopback opponent. Other games and public/relay peers
remain ineligible. The old headless probes cannot share its input-cut ownership.

Interactive snapshot permission is limited to the coordinator's own CPU callback.
Setting the launch option or stopping the debugger alone does not unlock the
provider. Existing HLE-depth, transport, queue, controller and control-worker
checks still apply. Shutdown and memory reinitialization clear the coordinator;
its destructor releases host callback ownership without restoring a machine
being destroyed. No ordinary savestate section or syscall order changed.

During core replay the display's host frame limiter is temporarily unthrottled.
Guest timing and the native update count still come from restored emulated state.
This is initial catch-up handling; complete audio/presentation suppression and a
sustained performance target remain unfinished.

The experiment retains its finite proof target: at least 600 native updates,
three completed corrections and current confirmation, followed by resource
release and ordinary native play. It does not rearm for a second match or perform
peer capability negotiation. It still repeats corrections with the same literal
input pairs to check machine re-execution, not peer desync equivalence.

Validation: the shared-core headless route passed on both owned localhost peers
with 600 updates and 30 corrections each. Two normal Windows GUI instances then
passed with 600/603 updates, 28/29 corrections and 120/122 GGPO replayed updates.
All 57 corrections matched their literal-pair replay for compared 24 MiB user
RAM, exposed registers and emulated time. Both reported `interactiveApp: true`,
`coreCoordinator: true`, released snapshots/inbox/cuts/scratch and continued the
fight. The harness deliberately introduced three 50 ms debugger pauses on each
peer; those pauses are counted. This is not a zero-stop or WAN performance test.
The exact source also passed 79 C++ tests and all 446 PSP regression tests.

The stronger GUI stress run with longer pauses still failed: the native manager
left online mode, and the other peer subsequently lost its transport. Removing
the replay frame wait did not by itself fix this. Long-wait/disconnect recovery
must be resolved before this can become a general playable rollback session.
The failed v71/v72 diagnostics are retained alongside passing v69/v73 evidence
under the parent workspace's work directory.

Windows GUI/headless and Android ARM64 debug version 1200427 built. The APK's
version, ARM64 native libraries, GGPO license and v1/v2 signatures were checked.
No Android device was connected; Android execution and Windows/Android crossplay
are untested. Complete match/rematch/room epochs, peer negotiation and desync
checks, public direct/relay validation, failure recovery and production settings
integration remain required. HUD measurements are not invented for this probe.

## Longer-pause investigation (22 October 2026)

The v74 owned GUI pair, using 250 ms pauses, captured a peer-list query replay
divergence at effect 629: actual tick 29603825575 versus recorded 29603815654.
The other peer subsequently lost transport. This is a distinct observed failure
from v72 leaving native online mode; neither proves a timeout-only cause.

The effect window now retains its first failure reason, including query timing
and whether all request fields except ticks match. Timeline status forwards this
reason to the session report before cleanup. Later failures cannot overwrite it.
No replay equality, timeouts, prediction limits, or transport gates are relaxed.
The new regression assertion checks first-error retention after a second call.
Windows builds, 79 C++ tests and all 446 PSP regression tests passed.

The v75 repeat reports passed on both GUI peers (600/601 updates, 34/35
corrections, 154/167 replayed frames, resources released). Its outer debugger
harness did not finish successfully: the owned processes were stopped before
it wrote the aggregate result. Treat the individual reports as bounded correction
evidence only, not a complete stress-harness pass or continued-play verification.
The intermittent long-pause failure remains unresolved. Overlay work is deferred
at the user's request; Android and public-network recovery remain untested.

The v76 one-second alternating-pause run reproduced the query mismatch at effect
929 (frame 283 on slot 2), after six completed literal-reference comparisons.
The request differed only in ticks: 31522342874 versus 31522328662, a 14212-cycle
difference. Its aggregate dual-result.json is a failed run; subsequent transport
loss on the other peer is not the originating error. Seven deliberate pauses
were issued. Evidence is retained in work/tekken-owned-netlab-v76-20261021 in the
parent workspace.

Peer queries now also retain their PSP thread, syscall PC, return address and
CPU frequency as part of request identity. Failure reports include both recorded
and replayed origins. This distinguishes execution-cost drift at the same call
from a different thread/call site or clock change before considering any timing
policy change. Exact tick matching remains enabled. These fields are host-only
journal state and do not change savestate layout, ordinary network calls, ISO
contents or gameplay timing. The regression risk is stricter rejection of a
speculative query whose caller changes; the experiment remains opt-in.

Validation for the query-origin change: Windows x64 GUI and headless Release
builds succeeded; all 79 C++ tests and 446 PSP tests passed (zero failed or
missing). No Android runtime or public-network validation is claimed.

The v77 GUI run ended with `CPU not started`; v78 headless reports individually
passed at frames 600/601, but its debugger connection ended before the aggregate
result was written. Neither is a complete paired stress pass. The new owned
pause runner retains both reports and injection history on debugger errors and
marks such runs incomplete.

The v79 one-second GUI repeat captured the same peer-list request at effect
1157, slot 2 frame 414: ticks 31196422802 versus 31196420611. Thread 0x114,
syscall PC and return address 0x089fdf18, and 222 MHz clock all matched. Seventeen
literal-input reference replays had already completed. The 2191-cycle difference
is about 10 microseconds and is consistent with corrected instruction cost.

Peer-list replay now permits execution-cost drift within the existing logical
head's 1 ms budget when thread, syscall PC, return address, CPU frequency and all
query arguments still match the next ordered effect. Timing drift with missing
identities or larger differences rejects. Packet sends/receives and peer-info queries retain
exact tick matching. No guest clock, query delay or host timeout is adjusted.
The unchanged complete effect cursor, quiescent transport head and independent
literal-input RAM/register/time comparisons are still required before committing
a correction. Accepted query drift is logged for coverage checks.

This is restricted to retained experimental effect windows. The regression risk
is accepting a query at the wrong logical moment within the same call site and
1 ms budget; ordered effects, caller checks and independent replay comparison
limit that risk. Longer-pause stability still requires repeated paired runs,
and Android and public-network validation remain outstanding.

Validation of the bounded query policy: Windows x64 GUI/headless Release builds,
all 79 C++ tests, and 446 PSP tests passed (zero failed or missing). Tests cover
the captured 2191-cycle drift, the exact 1 ms limit, exceeding that limit, changed
thread/caller/clock, missing identity and extreme tick differences. The first PSP
suite attempt and v80 GUI launch hit a host memory-map failure; the PSP suite
passed when rerun without the paired GUI workload.

The v81 GUI reports passed at 604/600 updates with 34/32 literal-reference
comparisons, but its controller waited indefinitely for an ignored debugger
pause. That run is not counted as a completed pause stress pass. The owned
runner now retries pause requests with a five-second deadline; boot failures
also retain an explicitly failed aggregate result.

The v82 GUI run completed seven alternating one-second pauses before failing.
The bounded peer-list policy was exercised twice at identical actual/recorded
ticks 31026074759/31026048038 (26721 cycles at 222 MHz, about 120 microseconds),
once in correction and once in its literal reference. Native execution then
returned live, so this query no longer stopped that correction. The later
failure on slot 2, frame 350, effect 1205 was a PDP receive (request enum 6): ticks
differed by 33 cycles and the first different output-buffer byte was offset 24.
Receive output-buffer contents are deliberately excluded from request equality,
so that byte difference does not establish payload divergence. The remaining
request fields must be compared before choosing a timing policy. Slot 2 had
completed 18 literal references; slot 1 completed 21 before the secondary loss.
The full v82 result is failed, retained in the parent workspace's
work/tekken-owned-netlab-v82-20261021/dual-result.json. The earlier interpretation
as an outgoing packet was incorrect; PDP_SEND is enum 5. Longer-pause recovery
and playable public rollback remain unfinished.

### Receive-call investigation and bounded timing

Replay failures now preserve differing request fields in the first error report.
For outgoing sends they also identify the message type and relative byte offset
when the existing datagram parser recognizes the framing. Receive buffer bytes
are outputs, excluded from equality, and must not be diagnosed as outgoing
payload divergence. The changed-payload unit case verifies that its original
failure offset survives later errors.

The v83 final individual reports passed at 602/600 updates with 34/35 literal
references after five recorded pauses. Its aggregate is failed because repeated
reads caught incomplete report rewrites before completion. The external owned
runner now reads reports independently and retains the last complete value on a
transient read failure, recording retries and cache fallbacks. A cached active
report cannot manufacture a successful terminal report. The v84 run genuinely
failed after two pauses at receive effect 364, frame 119, with equal ticks and
buffer bytes; it predates full differing-field diagnostics, so its other field
difference remains unidentified.

The v85 attack-and-movement repeat failed after three one-second pauses. Slot 2
received the same request at effect 686, frame 273, at ticks 30727592132 versus
30727594472 (2340 cycles). No differing argument/socket/result fields were logged.
This receive timing drift is distinct from the earlier peer-list query drift.

Nonblocking PDP syscalls now record PSP thread, syscall PC, return address
and CPU frequency. The same ordered call may replay its retained outcome
within the existing logical head's 1 ms instruction-cost budget only when these
identities and all arguments/socket fields match. Outgoing payload bytes and
targets still match exactly; pending callbacks and peer-info queries still
require exact ticks. No guest clock or syscall scheduling is changed, and replay
never consumes a new host packet or transmits a duplicate. A second literal-input
replay and the complete quiescent effect head remain prerequisites for commit.

The actual registered syscall test exercises the changed timing over both UDP
and the relay client: a receive reached 33 cycles later returns its recorded
WOULD_BLOCK, leaves the guest clock displaced, and preserves the future queued
packet. The same UDP/relay test replays an identical send 42 cycles later,
preserves its cycle cost and verifies no second packet was emitted.
All 79 C++ and 446 PSP tests passed; Windows x64 GUI/headless Release
builds succeeded. These are experimental host-only changes, with no savestate
layout, ISO or normal-launch behavior change. The regression risk is matching a
repeated receive at a different logical polling moment within the 1 ms budget;
ordered effects, caller/argument checks, complete replay and reference comparison
remain enforced. Android runtime and public-network recovery remain untested.

The intermediate receive-only fix in v86 exercised matching receive drift in
both correction and reference, then failed after four one-second pauses on a
send at effect 726, slot 1 frame 262. All 2048 retained payload bytes and logged
arguments matched; ticks differed by 1626 cycles (about seven microseconds).
This is the evidence for applying the same caller-bound timing budget to
nonblocking sends, while preserving exact outgoing bytes and destinations.

The combined policy passed the complete v87 GUI pair harness with movement and
attack inputs and seven alternating one-second pauses (four on node 1, three on
node 2). Slot 1 completed 600 updates, 28 corrections and 114 replayed updates;
slot 2 completed 602 updates, 29 corrections and 134 replayed updates. All 28/29
literal-reference comparisons matched and both checkpoint arenas released.
Four accepted send/receive timing-drift observations were logged. No report-read
retries or cached fallbacks were needed. The separate continued-emulation check
observed advancing clocks on both running CPUs and connected controllers after
release. Evidence: parent work/tekken-owned-netlab-v87-20261021/dual-result.json
and continued-emulation.json. This is a bounded localhost Windows pass, not
full-match/rematch, WAN, relay-path or Android gameplay validation.

The v88 two-second pause run failed after three alternating pauses at slot 2,
frame 254, send effect 733. Ticks, packet bytes and logged socket/argument fields
matched; host log-stack depth was 1 on replay versus 0 in the recording. The
origin of that transient depth difference is not established. This stack is
diagnostic host context, not serialized guest state. The successful live send
returns zero without leaving the log stack; its replay also leaves that stack
untouched. Replay now permits only a 0/1 top-level depth difference for the same
identified nonblocking send, and only when the retained result is immediate,
successful and has no log-stack unwind. Error results, receives, queries and
nested depths retain strict matching. Validation precedes output, socket and
cycle changes. UDP and relay tests cover both directions of the 0/1 difference,
preserved current context, no duplicate packets, and rejection before mutations
for both alerted-error directions and a nested context. The regression risk is
accepting a harmless-looking host context difference whose underlying cause
is still unknown; guest arguments and outgoing bytes remain exact and each
correction still requires an independent literal-reference comparison.

The updated v89 GUI pair passed eight alternating two-second pauses, with
movement and attack inputs. Slots 1/2 completed 600/604 updates, 31/29 corrections,
137/140 replayed updates and 31/29 matching literal-reference comparisons. Both
checkpoint arenas released, and a separate post-run check observed advancing
guest clocks on running CPUs with both controllers still connected. No report
read retries or cached fallbacks were needed. This run exercised receive timing
drift, but did not log the successful-send depth exception; that exception is
covered by the direct/relay unit cases, not independently reproduced in v89.
Evidence is parent work/tekken-owned-netlab-v89-20261021/dual-result.json and
continued-emulation.json. This strengthens bounded Windows localhost pause
coverage; it does not establish full-match/rematch, real WAN delay or Android
gameplay stability.

The shared changes also compiled for Android ARM64 debug version 1200428
(v1.20.4-pdp-timing-research). APK badging, ARM64-only native libraries, bundled
GGPO license and v1/v2 signatures were verified. Android execution and crossplay
were not tested; the launch-only, gated experiment and normal-launch behavior
are unchanged. Windows GUI/headless Release and all 79 C++ / 446 PSP tests passed.

A fresh v90 repeat also passed eight alternating two-second pauses, with no
report-read retries or cached fallbacks. Slots 1/2 completed 600/607 updates,
29/33 corrections, 141/146 replayed updates and 29/33 matching literal references.
Both arenas released and the post-run running/connected check passed. As in v89,
the successful-send depth exception was not observed in the GUI trace. The two
passes therefore demonstrate the combined policy under these bounded faults,
not independent reproduction of every diagnosed failure path. Evidence:
parent work/tekken-owned-netlab-v90-20261021/dual-result.json and
continued-emulation.json.

### Longer pause and opponent-loss boundary (2026-10-22)

The v91 five-second pause run failed after its first pause, at updates 104/113.
The unpaused peer rejected a readiness cut whose online-fight manager field had
cleared; the other peer then reported a lost PDP lifetime. The server shutdown
message in its log makes that latter report a possible secondary failure, not
proof that the original cause was a socket failure. This is not a five-second
pause pass. The earlier two-second results remain the longest passing GUI runs.

The v92 opponent-loss diagnostic terminated only the retained process handle of
the owned client, leaving the owned server peer running. Both were in continuous
mode before injection (updates 150/150). The survivor stopped the game instead
of returning to the lobby. Its report retained a bound inbox and unreleased
checkpoint state before normal shutdown. The run is explicitly diagnostic-only
and failed, even though the fault-injection script itself completed successfully.

Failure handling now stops its input inbox immediately after releasing GGPO,
before checkpoint cleanup. It also reports the cleanup error and whether the
game must stop. PDP lifetime guards distinguish epoch retirement, controller
lifetime, active matching, invalid sockets/requests and a non-recording/replaying
window, while retaining the original first failure. Their acceptance rules are
unchanged. A recovered speculative head is still not allowed to resume against
the real peer; removing that guard would conceal the unresolved recovery problem.
No guest state layout, normal-launch behavior, ISO or gameplay timing changed.
The risk is failure-path ordering: stopping the host input collector must not be
mistaken for restoring a valid agreed game state.

Windows GUI/headless Release and Android ARM64 debug 1200429
(v1.20.4-lifecycle-cleanup-research) compiled. All 79 C++ tests and all 446 PSP
regression tests passed. Android execution/crossplay were not tested. Genuine
packet delay/jitter injection is still pending: suspending a peer also suspends
its packet production and is not equivalent to a delayed network path.

The updated v93 repeat confirmed the first failure as a PDP transport epoch
change. Cleanup refused to restore a head across that changed transport and
reported the reason; `failureRequiresStop` was true and `continuousInboxBound`
was false before shutdown. This verifies inbox retirement and honest cleanup
diagnostics, not reconnection. Checkpoint release remained false in the failure
report; normal game teardown follows. Evidence for all three runs is in parent
work/tekken-owned-netlab-v91-20261021, v92 and v93/dual-result.json. The next
recovery work must establish a safe native match-abort/reconnect boundary,
without restoring a checkpoint bound to a retired connection or treating a
speculative head as peer-agreed state.

The next cleanup change separates failed live recording from interrupted
replay. A live recording has no rewind to undo; failure now attempts ordinary
timeline closure rather than unconditionally restoring an obsolete head.
Network/controller close operations still reject an unfinished replay, and the
continuous-session stop guard remains in place even when resources release.
This does not authorize continued speculative gameplay or bypass the epoch guard.
The relay regression test retires the transport during recording, verifies that
the next send fails without emitting a packet or altering its result/flags,
then closes the failed recording. The existing incomplete-replay test still
requires rejection. All 79 C++ and 446 PSP tests passed; Windows GUI/headless
and Android ARM64 debug 1200430 compiled. Android runtime remains untested.

Native comparison v94 disconnected during character selection, not a fight,
and therefore does not establish in-match recovery. v95 reached a fight, but
its pre-injection screenshot already showed the native network-error dialog;
its error cannot be attributed to the subsequent injected disconnect. A separate
acknowledgment of that dialog returned the native game to the battle lobby,
confirmed by native-error-acknowledged.png. This verifies an existing UI return
route only, not rollback recovery or another successful connection. These
limitations are retained rather than labeling the native baseline a pass.

The v96 rollback opponent-loss repeat verified the live-recording cleanup:
the survivor reported the retired transport, an empty cleanup error, no bound
inbox and `checkpointsReleased=true`. It still reported `failureRequiresStop=true`
and stopped the game. This is a resource-cleanup pass only, not a disconnect
recovery pass. Compare v93, where the same cleanup tried to restore an obsolete
head and reported unreleased checkpoints. Evidence is parent
work/tekken-owned-netlab-v96-20261021/dual-result.json. The surviving process
and all baseline lab processes were stopped after collecting their reports.

### Native abort handoff experiment

The localhost coordinator now has a bounded native-abort path for one specific
live-recording failure: a retired PDP transport with the bound opponent absent
or marked disconnected under the control/peer locks. It requires the continuous
live phase, no active shadow transaction, no replay or literal reference, and
successful release of the recording and scratch arena. It removes all input
hooks, disables further prediction and waits up to 30 host seconds for the same
input manager to leave online mode. Peer revival, unverifiable retirement,
manager replacement or timeout still stops the game. A successful offline
transition is reported as `native-aborted`, not a completed rollback test.
The experiment remains disabled by default and does not rearm for another match.

v97 exposed an omitted handoff: PDP journal failure calls Core_Break, and all
subsequent samples had identical CPU time while the native-abort timeout elapsed.
v98 manually resumed that diagnostic stop and reached the native error dialog;
acknowledging it returned to the battle lobby. The final implementation releases
only an HLEDebugBreak stop, outside an execution boundary, after closing the
failed recording. It does not release arbitrary user breakpoints or permit an
interrupted replay to run live. v98 is a manually assisted diagnostic, not proof
of the automatic implementation.

The main regression risk is resuming live guest execution after an incomplete
match. This path neither restores a checkpoint nor permits another predicted
frame; it is restricted to confirmed opponent loss and requires the native game
to exit online mode within the deadline. Restarting rollback after recovery,
loss during replay, temporary delay recovery and WAN/Android execution remain
separate validation work. No ISO, savestate layout or normal-launch behavior
changes. All 79 C++ and 446 PSP tests passed on the final resume change; Windows
GUI/headless and Android ARM64 debug 1200432 compiled.

v99 and v100 exercised the final automatic implementation with two owned Windows
GUI peers. Each reached continuous recording before terminating one owned
process: v99 removed node 1 (client); v100 removed node 2 (localhost server).
The survivor in both runs reported native-aborted, released checkpoints, an
unbound inbox, no cleanup error and no required hard stop. Independent samples
confirmed advancing CPU clocks without a manual debugger resume. The normal
error-dialog OK action returned to a visually inspected Battle Lobby screen.
Evidence: parent work/tekken-owned-netlab-v99-20261021 and v100-20261021,
dual-result.json and the survivor's abort-ui-result.json / abort-return-lobby.png.

This verifies safe match exit after these two process-loss cases, not reconnection.
In v100, the lobby screen was empty and serverConnected/controlSocketPresent
remained false after losing the server. Starting a replacement server, rediscovering
an opponent and creating a fresh rollback session remain unverified. Reports
retain passed=false and diagnosticOnly=true; neither run is a full rollback pass.

### Fresh session after a native abort

The opt-in core coordinator can now replace a cleanly aborted continuous session
when a subsequent native online fight appears. It requires released checkpoints,
no timeline/GGPO/inbox/scratch/hooks or shadow transaction, the verified online
manager mode, and a connected, quiescent normal-group controller with an active
server socket. It never rearms a failed replay or a finite successful proof.
The old instance is destroyed; the replacement starts its normal signature,
route, inbox and warmup validation with empty histories. Later reports use
`.session-2.json` (and increasing suffixes), preserving the previous terminal
report. Emulator reset clears the generation count.

The main risk is accepting a new match too early or reusing old peer history.
No per-match history is copied, and controller readiness alone does not bypass
the existing native input/route validation. This does not implement server
migration, automatic invitations or reconnect the native network itself.
Savestate layout, ISO and default launch behavior are unchanged.

The separate v101 repeat of a five-second debugger pause still failed after its
first interruption. One peer later reached native-aborted; the other stopped
outside the verified native online readiness cut. This remains a failed long-pause
test, not proof of temporary-delay recovery. Evidence is parent
work/tekken-owned-netlab-v101-20261021.

v102 verified rejoin initiation: the original server process survived client
termination, returned to the lobby, discovered the relaunched owned client and
started a new fight. Its new `.session-2.json` and the client's fresh report both
reached 2640 continuous input updates with no error. Idle inputs produced zero
corrections, so neither report met the finite correction-proof criterion. An
additional late diagnostic attempt failed with CPU not started; its subsequent
failure reports are retained rather than counted as a correction pass.

The v101 stopped peer had native manager online mode (+16) already zero when
readiness validation failed, with both histories released. A separate safe
handoff for a native-initiated offline transition remains to be investigated;
this rearm change does not weaken that existing failure guard.

v103 repeated the client-loss/rejoin sequence with six alternating 0.5-second
pauses and movement/attack input changes in the new fight. The surviving server
retained its PID, created `.session-2.json`, and both fresh sessions passed:
600/604 native input updates, 26/27 corrections and the same counts of independent
literal-input references. Both released checkpoints and unbound their inboxes.
A separate two-second postcheck verified advancing, unpaused CPU clocks and
retained server/group connections on both peers. Evidence: parent
work/tekken-owned-netlab-v103-20261021/rejoin-result.json and rejoin-postcheck.json.
This is a finite localhost Windows rejoin/correction pass; it does not verify
server replacement, uninterrupted five-second pauses, full-match/rematch epochs,
real packet jitter, public direct/relay networking or Android crossplay.

Validation: 79 C++ tests and 446 PSP regression tests passed. Windows GUI/headless
and Android ARM64 debug 1200433 (native-rearm-research) built successfully.
Android runtime remains untested. Owned lab processes were stopped after capture.

### Native-initiated offline cleanup

The continuous live session now also permits native abort cleanup when the
verified readiness boundary observes that the game's input manager is already
offline. It requires the exact failure site, an aligned user-memory manager
matching a0, readiness result 1, manager type 1 and online mode 0. It still
requires no replay/reference/shadow transaction, successful timeline closure,
checkpoint/inbox release and scratch deallocation. No checkpoint is restored;
all input hooks are removed and the terminal native-aborted report is retained.
The existing fresh-match rearm checks apply only after a later online transition.

Regression risk: misidentifying malformed readiness as a legitimate native exit.
The new branch is limited to the installed verified profile and boundary; other
readiness errors, replay failures and cleanup failures retain their stop guards.
No network timeout values, game frame timing, ISO or savestate layout change.
This improves abort handling, not uninterrupted play across long pauses.

Preliminary v104 repeated a five-second pause. Both peers reached native-aborted,
released their history and passed independent advancing-CPU checks. Acknowledging
the error on each returned to visually inspected Battle Lobby screens; the second
return showed the first opponent. Its overall uninterrupted-play result remains
false. The final source also adds explicit alignment, user-range and getter-result
guards, which require a separate repeat below.

Final v105 repeated the five-second interruption with all guards compiled. Both
peers reported native-aborted with released checkpoints, no bound inbox, no
cleanup error and no required hard stop. Both passed advancing-CPU checks and
returned to the lobby after the normal OK action; the second lobby image showed
the opponent. Evidence: parent work/tekken-owned-netlab-v105-20261021/dual-result.json
and node*/abort-ui-result.json / abort-return-lobby.png. This is a timeout-cleanup
pass; the interrupted match still ends, so the stress test's passed flag is false.

The subsequent same-process reinvitation created fresh second-session reports
on both peers but failed during correction after two half-second pauses. Node 2
reported an effect-history mismatch at operation 562, type 6/6, equal tick and
buffer, payload offset 168, equal targets, logDepth 1/0. The strict replay guard
stopped it; cleanup could not recover its changed transport/head and checkpoints
were not released before process termination. Node 1 subsequently entered native
abort. The harness's final screenshot failed because the CPU had stopped; the
reports and harness failure are preserved in reinvite-result.json. This is not
a rejoin/correction pass and remains a separate investigation. Do not loosen
replay matching merely because the printed difference is log-stack depth.

Validation on final source: 79 C++ and 446 PSP tests passed; Windows GUI/headless
and Android ARM64 debug 1200434 compiled. No Android device was attached to adb,
so Android execution/crossplay remains untested. Owned lab processes were stopped
only after collecting evidence. The opt-in localhost restriction remains.

### Immediate receive logging context

The native PDP implementation returns successful receives and empty nonblocking
polls without unwinding the host HLE logging stack. Replay now accepts a 0/1
logging-depth difference for caller-matched immediate receive calls, as it does
for successful sends. The recorded result must still be immediate, with no retry
or log unwind. A nonzero receive result is permitted only for WOULD_BLOCK with
zero cycles and no buffer, length, MAC or port writes. Nested contexts, other
errors, socket/argument/route differences and transport changes remain failures.
Recorded outputs are applied only after this result guard; replay never reads
new network arrivals. No HLE wrapper, game timing, ISO or savestate format changes.

Regression risk: accepting a different host context for an operation that alters
HLE state. The result guard rejects such operations before applying their effects.
The UDP and production relay fixtures cover both depth directions for success and
empty polls, error rejection, nested-context rejection, recorded bytes/identity,
cycle accounting and preservation of the next packet in the real queue.

Validation: 79 C++ tests and 446 PSP regression tests passed. Windows GUI/headless
and Android ARM64 debug 1200435 (receive-context-research) compiled. Android runtime
and crossplay remain untested. Same-pair timeout/rejoin testing is recorded below.

Owned Windows v106 repeated the five-second timeout: both sessions exited with
native-aborted, released checkpoints, no bound inbox and no cleanup error. Both
passed advancing-CPU checks and the normal OK action returned to Battle Lobby;
the second return showed the opponent. The original fight ended (not a long-pause
uninterrupted-play pass).

Without restarting either process, a new invitation created session 2 on both.
Eight alternating half-second pauses with movement/punch input changes completed
600/600 updates and 25/25 corrections. Each peer completed 25 independent literal
reference replays; checkpoints were released and inboxes unbound. Separate final
checks found advancing CPU clocks and retained server/group connections. Final
screenshots show both fights still running. This is a finite same-process
rejoin/correction pass, not full match/rematch or Internet/Android certification.
The live log did not exercise the new logging-depth exception in this run; its
success/empty/error/nesting behavior is established by the UDP/relay fixtures.
The earlier v105 failure remains preserved.

Evidence: parent work/tekken-owned-netlab-v106-20261021/dual-result.json,
node*/abort-ui-result.json, reinvite-result.json, and node*/native-pdp-replay.json.session-2.json.
Build/test logs: parent work/receive-context-{unit-tests,psp-tests,release-build}.log
and receive-context-android-result.json. Owned processes were closed after capture.
Next: actual packet delay/jitter/loss recovery, repeated lifecycle transitions,
peer-to-peer state comparison, and Windows/Android runtime validation.

### Actual UDP delay, jitter and loss fixture

Tools/rollback/loopback_pdp_netem.py adds an external two-client loopback fault
fixture. It advertises separate peer aliases through a minimal PRO discovery
server, preserving PDP payloads, sender identity and ports while scheduling actual
UDP forwarding. This changes no emulator/game code or saved-state formats. Both
owned instances disable the built-in server and UPnP, use direct PDP mode, copied
memory sticks, explicit owned MACs and a matching discovery product ID. V5 TEST 37
uses NPJH50184 for discovery despite its ULUS10466 disc ID; PPSSPP's second local
instance derives its runtime MAC from the instance counter. Identity mismatches
reject instead of joining an unintended client. See Tools/rollback/loopback_pdp_netem.md.

Seven real-socket tests cover bidirectional delayed payload/source preservation,
deterministic jitter/drop behavior, stale-room queue retirement, unknown-source
and wrong discovery identity rejection, bounded parameters and active-client
shutdown. Reports have per-direction traffic/drop counters, measured forwarding
durations and bounded queue/error counts, without packet contents/player names.
Atomic report publication retries Windows sharing conflicts; fixture shutdown
closes client writers before waiting for Python 3.12's server closure. Bring-up
v107-v110 was incomplete due to discovery identity, file-sharing and fixture
shutdown issues. Those runs are not delay/rollback passes and remain preserved.

v111 enabled 20 ms one-way delay with +/-5 ms deterministic jitter after both
rollback sessions were active, without pausing either emulator during faults.
Both completed 600 updates and 25/26 corrections with 25/26 independent literal
reference replays. The captured report records 574 delayed datagrams, about
22.46 ms mean receive-to-forward duration after activation (including the policy
switch boundary) and 47 ms maximum. Both released checkpoints/inboxes and passed
separate advancing-clock and retained-connection checks. Final images show the
fight running. This is a finite localhost correction pass; no cross-peer game
state comparison is implied by each peer's independent replay reference.

v112 increased delay to 40 ms one-way, jitter to +/-15 ms and dropped every 17th
accepted datagram in each direction. Both completed 600 updates and 33/30
corrections, each matching 33/30 independent literal reference replays. Captured
stats show 541 delayed packets and 34 drops (17 in each direction), about 39.92 ms
mean forwarding duration after activation and 79 ms maximum. Neither fixture
reported rejected/stale/overflow traffic or control errors. Both released history
and inboxes and passed advancing-clock/connection checks; final fight images were
inspected. The UDP scheduler permits reordering when jitter changes packet due
times; this is a deterministic synthetic condition, not a public Internet model.

Evidence: parent work/tekken-owned-netlab-v111-20261021/packet-delay-result.json,
work/tekken-owned-netlab-v112-20261021/packet-delay-result.json, netem-v111.report.json,
netem-v112.report.json and node*/packet-delay-final.png. No new C++/Android binary
is needed for this tooling-only change; the tested core is the receive-context
build. Owned emulators and fixture processes were stopped after collection.
Next: compare both peers' game state at the same confirmed input frame, full-match/
rematch epochs, burst outages and real Windows/Android direct/relay validation.

Final validation: 7 socket fixture checks, 79 C++ tests and all 446 PSP
regression tests passed. The fixture and all owned emulator instances exited.

## 2026-10-23: Native baseline and cross-peer timing audit

Added opt-in native observation with --tekken6-rollback-audit-only plus the
existing core-probe report option. It runs without GGPO, checkpoint restoration,
input substitution or readiness override. The v2 report samples fighter blocks
and wire inputs at absolute native input sequences; local GGPO frame numbers
are not interchangeable between peers. Tools/rollback/compare_native_peers.py
rejects incomplete/invalid reports and compares confirmed samples without masks.
The owned harness now separates local replay/transport success from cross-peer
comparison success instead of treating local replay success as synchronization.

v116 native baseline completed 600 updates per peer under 40 ms delay +/-15 ms
jitter and every-17th packet loss (598 delayed packets, 44 drops). All 20 sampled
input pairs matched. Raw fighter blocks differed, including offset 0x414 in all
samples and brief one-step differences in known counters. Raw byte differences
can include local metadata; this baseline does not establish a canonical checksum.

v117 rollback completed 603/600 updates with 32 verified corrections per peer
under the same fault policy (492 delayed packets, 38 drops). All 20 sampled
input pairs matched, but fighter state diverged. All 64 correction-head counter
comparisons stayed unchanged across restore/replay. Larger counter drift appeared
during live progression/waiting. This narrows the next investigation to the
relationship between the input-readiness cut and complete fighter updates; it
does not yet identify a safe fix. A shared-start alignment experiment in v115
did not solve the mismatch and was removed. No counter clamping was introduced.

Evidence: parent work/tekken-owned-netlab-v116-20261021 and v117 equivalents,
packet-delay-result.json, peer-comparison.json and node*/native-pdp-replay.json.
Both runs have transportAndLocalChecksPassed=true but overall passed=false.
All owned emulator and fixture processes were closed after capture.

Validation: 79 C++ unit tests, 446 PSP regressions and 17 Python checks passed.
Windows Release GUI/headless and Android arm64 debug builds succeeded. The build
result is in work/peer-audit-final-android-result.json; Android runtime is untested.
This adds launch-only diagnostics and no serialized-state format change. The
remaining timing/scheduling risk prevents declaring playable rollback complete.
Next: locate complete simulation progress relative to live input waits, resolve
and recheck cross-peer divergence, then full-match/rematch and disconnect/recovery
qualification, followed by Windows/Android direct and relay runtime validation.
Overlay telemetry remains deferred.

## 2026-10-23: Locate counter writer during repeated input holds

Added a signature-checked, read-only execution observer at 0x088D2444. Static
analysis finds S5 = S4 +0x3D4 at 0x088D1BC8 and the counter load/increment/store
at S5 +0x6C (fighter +0x440). Runtime additionally verifies both base registers
against the known player blocks. Diagnostics are bounded, launch-only, and do
not modify guest registers, memory, serialized state or timing decisions.

Owned v118 completed 602/600 updates and 31 corrections per peer with 518
faulted packets under 40ms +/-15ms jitter/every-17th loss. Local replay and
transport checks passed; cross-peer comparison still mismatched. Writer samples
captured 117/119 adjacent pairs with unchanged native sequences but incrementing
counter values, after successive explicit hold calls. Cached readiness was 1
in every retained sample. Thus the writer can run repeatedly while consumption
sequence does not progress, and the cached readiness bit has been reasserted by
the time of the writer. This does not prove which intervening call reasserts it.
Next trace the native path between the held readiness branch and this writer,
including shadow input routing, before changing scheduling or any guest counter.
No synchronization fix or playable-rollback completion is claimed.

Evidence: parent work/tekken-owned-netlab-v118-20261021, node*/native-pdp-replay.json
and packet-delay-result.json. All owned emulator processes were stopped after
the fixture completed. Windows GUI/headless and Android arm64 debug builds
succeeded. 79 C++ tests and 446 PSP regression tests passed. Android runtime,
full-match/rematch and WAN/relay qualification remain outstanding.

## 2026-10-23: Complete scene admission (research, correction validation pending)

The input-readiness cut can advance before the fighter scene update. A0=0 at
0x088DD1A0 is not an online wait: the 0x088DD404 path rejoins 0x088DD268. The
v120 branch trace identified the ready/wait callbacks as 0x088444D4/0x0882B450;
neither establishes that a full fighter frame completed. This corrects the
initial interpretation tested in v121, which changed no simulation calls.

Continuous opt-in research now stages one scene ticket with each shadow pair.
The pinned scene entry consumes it once; without a ticket it returns to one of
three signature-checked callers that discard V0. Native network tasks remain
runnable. Both the correction path and independent reference wait to commit an
input until the scene used its ticket. New staging and checkpoint capture reject
an outstanding ticket, and restoration clears the host ticket before replay.
The scene entry, callers and return instructions are checked before registration.
No persistent savestate format is changed. This scheduling change is limited to
the existing localhost research launch; ordinary emulation does not acquire it.

v122, which omitted the commit wait, skipped scene admissions and failed native
I/O history checks; that variant was replaced. v123 was interrupted by Windows
report-file contention before active coverage. The fixture now preserves packet
forwarding after bounded report retries and requires final publication; transient
and persistent contention tests bring the Python total to 19. v119 exceeded the
execution-cut budget and was replaced by v120; it provides no gameplay result.

v124 (40ms +/-15ms jitter/loss17): finite snapshot 840/864 inputs and exactly
840/864 live scene updates, 771 faulted packets. All 28 common confirmed samples
matched wire inputs, move counter 0xC4, move pointer 0x108 and clock 0x440.
v125 (180ms +/-40ms jitter/loss17): 2133/2131 inputs and the same live scene
counts, 2907 faulted packets; all 32 common confirmed samples matched those
inputs/known fields. Raw fighter blocks still differed in every sample. These
are incomplete-prefix diagnostics, not passes from compare_native_peers.py.
Neither run produced GGPO corrections, so the experiment did not meet its
completion requirement. v125 also reached a native sequence reset at match end;
one peer stopped on the existing sequence guard. Both owned processes and the
fixture were closed. Diagnostics: parent work/tekken-owned-netlab-v124-20261021
and v125 equivalent, simulation-prefix-diagnostic.json and packet-delay-result.json.

The new ordering removes the observed missing/repeated scene relationship in
these finite live prefixes. It does not establish corrected replay at the new
boundary or playable rollback. Native local input was not available early enough
to require prediction in either delay run. Next: qualify correction replay at
the complete scene boundary with controlled confirmation withholding, locate an
earlier local-input capture that can predict ahead of native waits, then qualify
match-end/reset cleanup, long outages and Windows/Android direct/relay runtime.
Previous input-cut correction passes do not automatically qualify this new cut.
Overlay measurements remain deferred. Timing/scheduling and epoch cleanup remain
material risks until these checks pass.

Final checkpoint validation: Windows Release GUI/headless and Android arm64 debug
builds succeeded; 79 C++ tests, all 446 PSP regressions and 19 Python checks passed.
Android runtime remains untested. Logs: parent work/simulation-boundary-final-*,
simulation-boundary-android-build.log and simulation-pending-python-tests.log.
# 2026-10-23: Measure continuous input waits before changing capture timing

Added host-only poll counters to the launch-only continuous research report.
They distinguish local/remote input availability, pending scene completion,
control-lease contention and the native PDP quiescence guard. They do not alter
input admission, guest memory, checkpoint state or normal-mode behavior.

Owned loopback run v126 used 80 ms one-way delay, 20 ms jitter and every-17th
packet loss. The saved `packet-delay-result.json` snapshots reached 1200/1214
continuous frames and exactly 1200/1214 live scene admissions, with zero replay
admissions or missing-remote updates. The first peer recorded 4940 local-only
polls and 4940 pending-scene waits; the second recorded 4446 local-only polls
and 5525 pending-scene waits. Both recorded zero native network-quiescence
waits. Commit/prepare lease waits were 3/7 and 21/17 respectively.

This rules out the quiescence guard as the observed wait source in this run.
Local input is already available during many pending-scene waits, so earlier
controller capture is not yet justified as the next fix. Trace the scene caller
and input-consumption ordering at those waits before changing either gate.
Poll counts are not frame counts or latency measurements.

The second peer stopped on the existing sequence-reset guard at prepared frame
1214 (`sequence=4294967171`, relative to the retained first sequence). The harness
subsequently encountered `CPU not started`; this is not a completed match or
rollback proof. The saved evidence is under
`work/tekken-owned-netlab-v126-20261021/packet-delay-result.json` in the parent
workspace. No real prediction, correction or Android runtime claim follows.

## 2026-10-23: Online scene readiness after input consumption

The bounded v127 event trace locates online scene calls at return PC 0x08A2C440.
At input sequence 265 on peer 1, frame 140 had been consumed but retained its
scene ticket while native readiness was zero and the remote producer was 265.
The scene ran only after that producer reached 268. Static disassembly of TEST 37
shows the online caller tests 0x089B7984 at 0x08A2C40C, then skips the scene on
zero at 0x08A2C414. This second check concerns the next queued input, after the
current pair's consumption. The earlier generic scene caller is not the observed
online caller in this trace. v127 still reproduced the sequence-reset failure.

The continuous localhost research path now owns this eighth execution cut. Its
six-word signature is pinned. It supplies a true branch result only for an active,
admitted, pending frame whose shadow transaction is finished and whose two native
consumption counters equal first+preparedFrame+1. The input manager identity,
online mode and local slot must match. The cached ready word stays unchanged, so
the override does not authorize the next input consumption. No persistent state
format, normal-mode behavior or production activation is changed.

In v128, 80 ms one-way delay, 20 ms jitter and every-17th packet loss produced
26/25 completed corrections with 26/25 independent literal references and live
returns. The saved finite snapshot reached 540/531 frames and recorded 207/219
updates with the native remote input absent. All completed reference comparisons
matched RAM, registers and timing. The driver ended before the 600-frame proof
threshold, then closed its fixture; subsequent live JSON errors belong to that
shutdown and must not replace the saved packet-delay-result snapshot.

The 17 common confirmed v128 samples match wire inputs and the known move counter,
move pointer and fighter clock fields. All 17 still differ in raw fighter bytes:
both +0x414 fields, plus occasional +0x8E4/+0x8E8 words. These remain unmasked and
unqualified. This establishes correction progress, not complete peer equivalence,
full-match stability, WAN operation or Android runtime validation.

Repeat v129 did not qualify: peer 1 failed its seventh correction at head frame
246 after six successful reference/live returns. Registers and ticks matched,
but RAM differed. Peer 2 had seven successful returns before the resulting
transport retirement. The strict guard stopped the owned experiment; no mismatch
was ignored. The next investigation must retain the differing RAM words at this
reference failure and identify their writer. The scene-readiness change remains
research-only. Android arm64 debug compilation succeeded (scene-ready research
build); Android runtime was not exercised.

## 2026-10-23: Completed local correction qualification and RAM diagnostics

Continuous literal-reference failures now count every unequal RAM word and retain
the first 64 addresses and corrected/reference values. The equality requirement
and fail-stop policy are unchanged. This addresses the missing evidence in v129;
it is diagnostic instrumentation, not a fix for that intermittent failure.

Three following owned runs completed and released both local research sessions:

| Run | One-way delay / jitter / drop cadence | Frames P1/P2 | Corrections P1/P2 | Faulted packets |
| --- | --- | --- | --- | --- |
| v130 | 80 ms / 20 ms / every 17th | 603 / 600 | 33 / 33 | 516 |
| v131 | 160 ms / 40 ms / every 11th | 600 / 600 | 31 / 32 | 492 |
| v132 | 180 ms / 80 ms / every 7th | 604 / 600 | 28 / 28 | 459 |

All three runs passed the harness's local correction/reference, resource release,
transport connectivity and continued CPU advancement checks. None reproduced
the v129 RAM failure. This is the first completed 600-frame correction qualification
for the combined complete-scene and consumed-scene-readiness research path.

Overall results remain failed: the strict peer comparator reports `mismatch`.
Each run has 20 common confirmed samples, matching wire input pairs and all three
named move/clock fields. Raw fighter differences include +0x414 in both players
throughout, plus occasional +0x8E4/+0x8E8 values. No field has been masked, and
the baseline's similar +0x414 difference does not establish that it is harmless.
These finite tests do not qualify full fights, round/reset recovery, longer
pauses, WAN/relay sessions or Windows/Android interoperability.

### Three-second gameplay packet interruption

Run v133 repeated 80 ms/20 ms/every-17th faults and then set `drop_every=1`
for 3.047 seconds once both reported frame 180. Its fixture still forwarded the
lobby control connection. The interruption ended at reported frames 180/194;
peer 1 subsequently failed at frame 209. Its application log identifies
`Rollback controller sample status=2 position=1224 end=1224`, where journal
status 2 is Full. There was no pending replay request. This establishes exhausted
controller retention rather than a RAM reference mismatch in this failure.

The controller journal bound is increased from 1024 to 16384 samples. Controls
continue sampling while native networking waits without advancing a fight frame;
retained checkpoints therefore require a separate sampling budget from the
eight-frame prediction bound. The new fixed bound covers about 4.5 minutes of
emulated 60 Hz sampling; it is not a wall-clock outage guarantee. It allocates
additional host memory only while the experimental history exists. Ordinary
controller sampling and serialized state formats are unchanged. Overflow still
fails closed; no retained samples are discarded to hide a failure.

With that change alone, repeat v134 passed the former controller limit but filled
the PDP effect journal instead. Peer 2 logged `PDP journal stopped: status=2
replay=0 position=4488`; journal status 2 is Full. Its fixed bound is raised from
4096 to 8192 entries. Each entry retains packet/peer-list output, so this doubles
the experimental network journal's host allocation; it does not grow prediction
depth or remove the finite bound. The existing HLE test now fills all 8192 entries
and verifies the next operation fails before invoking live networking. The
controller test explicitly passes the former 1024-sample bound and still rejects
an extra sample after 16384 entries.

The larger packet-array initializer exceeded MSVC's compiler heap. Journal storage
now allocates its fixed entry count once with a vector and never resizes it;
reset clears entries in place. This preserves retention indices, replay behavior
and hard exhaustion while avoiding a giant aggregate initializer and large inline
storage. Windows and Android compilation exercise the same implementation.

Repeat v135 did not qualify recovery. With both larger bounds it exhausted the
PDP journal at position 8620 (status Full, not replaying). At failure, peer 2's
remote producer was 308 while both consumption sequences were 316; peer 1 showed
remote producer 322 versus consumption 330. Both had reached the eight-input
native lag budget after the interruption. The three-second drop policy had
already been removed. The next investigation is retransmission/acknowledgement
and native receive insertion while simulation waits at that budget. These data
do not yet establish which protocol operation prevents progress. Increasing
storage again would only defer the observed failure. The bound changes are not
a qualified outage-recovery fix, and the v129 RAM mismatch remains unresolved.

Final validation for the bounded heap storage and updated tests: Windows Release
GUI/headless and Android arm64 debug builds succeeded; all 79 C++ tests and all
446 PSP regressions passed. Logs: parent work/retained-history-{release-build,
unit-build,unit-tests,psp-tests}.log and work/scene-ready-android-build.log. Android
was compiled only. Storage allocation/retirement, controller sampling, network
effect identity and replay scheduling remain material regression risks for the
experimental path; no persistent savestate version or syscall ordering changed.

## 2026-10-23: Native retained-input recovery sender experiment

Static TEST 37 analysis identifies the native send cursor at manager+104/+108.
At 0x089C47F4..0x089C4808, the type-5 builder computes its upper sequence from
the cursor plus pending count and copies at most the latest eight records.
0x089B7D74 marks a selected record sent and advances the cursor when appropriate.
After the outage, the retained 300-record ring still contains older inputs, but
the latest-eight selection can skip the missing prefix while both simulations
wait at their prediction budgets.

The continuous localhost coordinator now observes the pinned getter return at
0x089C4788. This replaces its fighter-clock writer observation point, preserving
the eight-cut limit. The native-baseline audit retains that writer observer;
both modes still collect raw fighter samples and named clock fields.

First trial v136 periodically selected just one older eight-record window.
It advanced the stalled peer's receive producer from 308 to 316, but then stalled
again and filled the effect journal. Its sender selection counts were 429/432.
This did not qualify recovery. It also showed that one fixed window is insufficient
when another part of the retained range is missing.

The revised plan retries a consecutive 32-record range in native eight-record
batches. It starts only at exactly eight remote inputs behind, with no pending
native send and at least 16 native sender polls; the cursor is moved back 32
records only after verifying every selected record is still present. Pending
9..32-record queues are walked from their oldest eight rather than dropping
their prefix. The native writer advances the cursor and builds/fragments/tags
the packets normally. This uses only previously produced input records; no move,
damage, hitbox or frame-timing data is edited. Guest cursor state makes the
selection rewind with the existing machine checkpoint. All changes remain in
the launch-only owned-loopback experiment, with strict replay/reference checking.

Trial v137 recovered both peers after a 3.063-second complete gameplay UDP
interruption. The fixture enabled 80 ms one-way delay, 20 ms jitter and every-17th
packet loss before and after the interruption, with 740 faulted packets total.
Both peers completed 600 input/scene updates and released their checkpoints.
There were 33/30 GGPO corrections, literal-input reference replays and live
returns, with RAM, registers and ticks matching after each local correction.
The recovery selector ran 1018/997 times across live execution and replay.
Transport remained connected and both CPUs continued advancing after completion.
Evidence is the saved reports in parent
work/tekken-owned-netlab-v137-20261021/packet-delay-result.json.

Repeat v138 did not enter a fight: both coordinators stayed in `waiting`, no
packet faults were enabled and zero correction frames were covered. This is a
setup failure, excluded from recovery evidence. The local harness now waits
longer for lobby setup, saves lobby/settings captures before the active interval
and fails setup early if neither peer enters the coordinator.

With that setup change, v139 recovered after a 3.047-second interruption under
the same fault policy. Both peers completed 600 frames, with 32/33 corrections,
literal references and live returns. RAM/register/tick comparisons and checkpoint
release passed on both sides, with 786/786 recovery selections and 688 faulted
packets. The post-run CPUs advanced and the control transport remained connected.
Its saved packet-delay-result.json is under the corresponding v139 directory.

The longer v140 trial recovered after a 5.078-second interruption, starting at
reported frames 180/180 and restoring packet delivery at 191/180. Both peers
completed 600 frames and released their checkpoints, with 31/28 corrections,
literal references and live returns. All local RAM/register/tick comparisons
passed. There were 824/703 recovery selections and 663 faulted packets, with
advancing CPUs and connected control transport at the post-check. Strict peer
comparison again reports `mismatch`, with matching inputs and named fields.
The saved v140 packet-delay-result.json preserves the pre-fixture-shutdown
reports; later live reports after transport teardown are not qualification data.

This is a local recovery result, not an overall synchronization pass. The strict
peer comparison still reports `mismatch`: all 20 common confirmed samples match
wire input pairs and named move/clock fields, but raw +0x414 and occasional
+0x8E4/+0x8E8 words differ. They remain unmasked. The earlier intermittent v129
RAM reference failure was not reproduced here and remains unresolved. Native
send-cursor mutation, resend traffic and replay ordering are material risks;
full fights, sequence resets, rematches, Android runtime and WAN/relay behavior
remain unqualified. No persistent savestate layout is changed.

Validation of the consecutive recovery plan: Windows Release GUI/headless and
Android arm64 debug compilation succeeded, all 79 C++ tests passed, and all 446
PSP regressions passed with zero failures. Logs are parent
work/recovery-walk-{release-build,unit-tests,psp-tests}.log and
work/scene-ready-android-build.log. No Android device was attached to ADB during
the runtime availability check, so Android remains compile-checked only.

## 2026-10-23: Native +0x414 countdown writer identified

Owned baseline v141 used the native audit without GGPO, shadow inputs, readiness
bypass or checkpoints. Thirteen conditional, log-only instruction breakpoints
observed candidate stores to +0x414 only when their base register matched the
actual fighter addresses 0x08C07860 or 0x08C08190. They did not stop the CPU or
modify registers, memory or scheduling decisions. Both peers completed their
600-frame native audits. All 20 common confirmed samples matched inputs and
named move/clock fields; strict raw comparison still reports `mismatch`.

The positive hits identify initialization at 0x088EEB18 and updates including
0x088EEEBC and 0x088EED8C. Initial fighter-1 counters were 0xBD on peer 1 and
0x115 on peer 2; fighter-2 counters were 0x10F and 0x6A. The following hits show
each native update decrementing them independently. The update caller return
is 0x088D2718, following the call to 0x088EEBAC in the fighter update routine.
Complete logs contain 1553/1552 matching stores, including startup and post-audit
execution; these counts are not restricted to the 600 sampled audit frames.

Static TEST 37 dataflow at 0x088EEA9C..0x088EEB30 shows initialization from
0x08B7B600, modulo the fighter's +0x280 range and plus its +0x27C base. The
callee updates a 64-bit pseudo-random state. The same update routine controls
the fighter's +0x8DC structure through 0x0882621C; the other differing words,
+0x8E4 and +0x8E8, are that structure's +8 and +12 fields. This establishes a
shared code path for the observed countdown and controller differences in native
play. It does not yet establish that the controller is presentation-only, that
all indirect readers are covered, or that these differences cannot affect combat.
No field is masked, no random state is synchronized and no comparison is weakened.

Evidence: parent work/tekken-owned-netlab-v141-20261021/{packet-delay-result,
peer-comparison,field-writer-summary}.json, node*/app.log, and read-only static
analysis work/fighter-field-counter-static.txt. The owned baseline processes
were stopped after collecting the result. Next trace this controller's resource
bindings and consumers, then establish the gameplay state projection needed for
cross-peer qualification. Round/reset and rematch cleanup, Android runtime and
WAN/relay testing remain outstanding.

## 2026-10-23: Native controller binding and comparison diagnostics

Native-only v142 and v143 each completed 600/600 audited frames. Six conditional,
log-only controller API sites recorded bindings, selection and query callers,
without GGPO, shadow inputs or readiness bypass. The live +0x8DC controllers bind
the moveset's +0x244/+0x248 resources. The v143 snapshot reads the 12-pointer
array at moveset+0x234 and verifies that those pointers are exactly slots 4/5 on
both fighters and both peers. Primary resources 0x087C48FC/0x08718CFC and the
shared secondary 0x097C05E0 have valid MOTA headers, with 33/14 animation entries.
The first trial's conservative 0x08800000 resource-read lower bound omitted the
primary headers; v143 reads them through the debugger's checked memory API.

The [reference T6 layout](https://github.com/Kiloutre/TekkenMovesetExtractor/blob/ddd676a50222bf29ef72bd6e053ffd8de0f2709d/motbinExport.py)
places its MOTA pointer array at +0x234, using 4-byte entries. Its
[shared MOTA slot labels](https://github.com/Kiloutre/TekkenMovesetExtractor/blob/ddd676a50222bf29ef72bd6e053ffd8de0f2709d/motbinImport.py#L962-L975)
identify 4/5 as facial animation. The PSP pointer mapping is verified locally;
the facial classification is an inference from that mapping and reference code,
not a claim that the reference's other platform layouts apply unchanged to PSP.

0x0882621C sets controller+8 to the floating-point frame, +12 to the 16-bit
selector and +14 to the 16-bit blend count. These explain +0x8E4/+0x8E8. The
recorded getters at 0x08826138 return into 0x088EEC08, with selection callers in
the previously traced countdown path and other native animation code. This
supports the facial-animation origin of the observed differences. It is not an
exhaustive proof of every indirect reader or complete gameplay equivalence.

The peer comparator now adds `nativeAnimationDiagnostic`: descriptive candidate
labels for these three words, plus a count of all unclassified player/offset
pairs. It uses the complete difference collection, even beyond the 64-row display
limit. Raw comparison, input comparison, status and CLI exit policy are unchanged.
Candidate-only differences still produce `mismatch`. Three regression checks
cover this invariant, truncated diagnostics and equal-raw samples. All 22 Python
checks pass. Annotating the saved v137/v139/v140/v141/v142/v143 reports preserves
every pre-existing result field exactly; each has only these candidate words
among its raw differences. The original comparison files are preserved.

Evidence: parent work/tekken-owned-netlab-v142-20261021 and v143 counterpart,
controller-summary.json, immutable packet-delay-result.json, node logs and
peer-comparison-annotated.json; static context is work/fighter-controller-static.txt.
The reporting change changes no emulator code, game data, random seed, move,
damage, collision or timing. Cross-peer gameplay qualification and lifecycle
recovery remain unfinished; the strict result is still failed.

Fresh validation: all 22 Python checks, all 79 C++ tests and all 446 PSP
regressions passed (zero failures). Logs: parent work/native-controller-
{diagnostic-tests,unit-tests,psp-tests}.log. Windows/Android emulator binaries
are unchanged from the previously compiled recovery checkpoint; Android runtime
remains untested.

## 2026-10-23: Native connected input-counter reset captured

v144 completed the native-only 600-frame audits, then kept its private transport
running and sampled manager state while ordinary forward/punch inputs continued.
This post-audit observation contains no GGPO or correction coverage. After 72
polls, the consumed sequences dropped from 1945/1945 on peer 1 and 1946/1946 on
peer 2 to 0/0 on both. Producers changed from 1950/1948 and 1949/1950 to 2/0 and
1/2. Manager 0x090B4800, online mode 1 and local roles 1/2 were preserved.
Both control connections remained connected and server-connected at the saved
post-check; the CPUs continued advancing. The immediate image captures the
post-fight character transition, not proof of a successfully resumed next round.

This identifies a native lifecycle reset independent of disconnection. It does
not qualify retirement of speculative checkpoints or restarting a GGPO session.
An automatic lifecycle handler still needs verified game-phase/reset identity,
confirmed-tail retirement and a fresh input epoch on both peers before new
prediction. Existing research guards remain in place. Evidence: parent
work/tekken-owned-netlab-v144-20261021/packet-delay-result.json under
`nativeResetObservation`, plus native-reset-final.png in each node directory.
Both owned v144 processes were stopped after collection.

## 2026-10-23: Verified native reset entry and resumption audit

The v145 native-only trace identifies the queue-clearing entry at 0x089B83B0.
Its online setup caller returns to 0x08A2A8FC; offline cleanup returns to
0x08A2B654. During the observed between-round transition, both peers call the
online path with mode already 1 and consumed sequences 1943/1943. The preceding
mode setter therefore returns without clearing the queues; the reset entry then
clears producers, consumers, send cursors and slot flags. Twelve seconds later,
the saved image shows the next round running with one round-win marker. This
distinguishes that native transition from a transport reconnect. Initial online
setup uses the same caller, so caller identity alone does not prove a new round.

`InspectInputReset` checks the exact 19-instruction reset body, call/delay-slot
instructions, disc/RAM profile, enabled manager pointer, local role and expected
online/offline mode before returning a read-only descriptor. Rejections preserve
the output. Tests cover both roles/modes, counter wrap, every body instruction,
caller corruption, invalid pointers, disabled manager and unsupported profiles.

The launch-only `--tekken6-rollback-audit-reset` option requires both
`--tekken6-rollback-audit-only` and `--tekken6-rollback-core-probe=FILE`. It preserves
the usual 600-frame baseline, then watches the verified online reset and requires
60 further consumed updates with the same manager/role and restarted sequence.
It has a 180-second observation deadline. Failed observations remove their own
execution cuts and report failure without changing native game/error handling.
The ordinary baseline and continuous GGPO experiment are unchanged when omitted.

This observes native round lifecycle; it does not retire speculative checkpoints,
create a shared rollback epoch or qualify GGPO across a round/rematch. Those still
require a confirmed tail and explicit handling of pending simulation/correction
work before the native clear. No game RAM, registers, inputs, syscall ordering,
serialized state or fighting mechanics are modified by this audit. The added
CPU execution cut can affect host pacing while explicitly enabled; regression
coverage and a native two-peer run are required before accepting its evidence.

Owned v146 validated the packaged observer: both peers completed 600 baseline
updates, identified the online reset at sequence 2721, restarted consumption at
0, and consumed 60 more updates with manager 0x090B4800 and roles 1/2 preserved.
The final screenshot shows ROUND 2; this proves resumed native input consumption,
not rollback correction or active gameplay after the round intro. Both control
connections remained live and CPUs advanced. The 20 common pre-reset samples
had equal input pairs and named fields; raw comparison remains mismatch with
only the previously labeled candidate animation words differing. The harness
overall passed flag is false (zero injected fault packets and strict raw mismatch);
only the two native lifecycle reports passed. No GGPO ran in this test.

Windows Release GUI/headless and Android arm64 debug builds succeeded. All 80
C++ tests, 22 Python checks and 446 PSP regressions passed. No ADB device was
attached, so Android runtime remains untested. Logs: parent work/native-reset-
{unit-build,release-build,unit-tests,python-tests,psp-tests,android-build}.log.
Evidence: work/tekken-owned-netlab-v145-20261021 node logs and reset images;
v146 counterpart packet-delay-result.json, reset-audit-summary.json and
packet-delay-final.png. Both owned v145/v146 process pairs are stopped.

## 2026-10-23: Confirmed-tail retirement and live reset fence

The GGPO adapter now exposes CanRetire(), an owner-thread query requiring a
fresh consistency check, every completed frame confirmed, no outstanding ticket,
no deferred correction and no fault/callback in progress. An accepted confirmation
or any new prepared/committed frame invalidates the check. Idle alone is not
sufficient: a history can be idle while still speculative. The continuous
coordinator uses this gate before releasing its completed research window.
Tests cover input gaps, out-of-order arrivals, wraparound, unfinished tickets,
correction completion, stale confirmation statistics, duplicates, future arrivals,
wrong-thread queries, callback queries and faults.

After the native receive inbox binds, the CPU owner replaces the unused route
execution cut with the signature-checked input-reset cut. It performs the swap
outside the callback and stays within the existing eight-address cap; debugger
breakpoints are preserved. If a native reset is reached while the experiment
still owns that input epoch, it records the manager/sequence/role, online versus
offline caller, and seven state flags (pending input, admitted input, scene
ticket, shadow transaction, replay, literal reference, confirmed adapter tail).
It then stops the owned experiment. No reset is silently authorized, even when
the adapter tail is confirmed: a fresh shared wire epoch is still required.
The online-to-online reset helper is intercepted before its queue writes; the
offline mode setter may already have cleared queues before calling that helper,
so this fence is not a pre-clear guarantee for offline cleanup.

The launch-only --tekken6-rollback-core-frames=N option permits a bounded
continuous target of 600..3600 frames for reset tests, with 600 unchanged as the
default. It requires an explicit core report and rejects native audit mode.
These hooks remain localhost-only, profile-gated research; nothing is enabled
for ordinary play. The added host checks/cut replacement can affect dispatch
and cleanup, so delayed-packet and real native-cut regression tests are needed.
No serialized state, syscall ordering, game data or fighting mechanics change.

Owned validation v148 installed the replacement reset cut on both peers and
completed 600/600 continuous frames after a 3.047-second complete gameplay-packet
outage, with 80 ms one-way delay, +/-20 ms jitter and every seventeenth datagram
dropped afterward. Confirmed cursors ended at 599/599. Corrections, independent
literal references and verified returns were 28/29; full local RAM, registers
and ticks matched, retained checkpoints released, connections survived and CPUs
advanced. There were 620 faulted packets and 641/592 native recovery-send
selections. All 20 common sampled input pairs and named fields matched; strict
raw comparison still fails only on the existing candidate animation words.
The harness transport/local checks pass; overall passed remains false due to
that raw mismatch. Startup-only v147 timed out in the debugger before a fight
and is excluded from rollback qualification.

Longer owned v149 requested 3000 frames, with 20 ms one-way delay and +/-5 ms
jitter. Both online reset fences fired before the helper cleared its queues.
Peer 1: first sequence 122, completed frame count 1401, confirmed through 1400,
reset sequence 1523, CanRetire true. Peer 2: completed count 1406, confirmed
through 1401, reset sequence 1528, CanRetire false. Thus peer 2 had four completed
unconfirmed frames (1402..1405), not five; the head-to-confirmed index difference
is five because frame is the next-frame count. All pending/admitted input,
scene-ticket, shadow, replay and literal-reference flags were zero on both.
Each retained manager still had equal nonzero consumed sequences at the fence.
Prior local corrections/references/returns were 79/80, with RAM/register/tick
matches and zero differing local RAM words. Both reports intentionally ended
failed with failureRequiresStop=true, and no guest reset instruction was resumed.
This is a successful safety-fence check, not a successful round transition.

The v149 harness then attempted a final screenshot after Core_Stop and received
CPU not started; that harnessError is preserved in the original result. Terminal
reports copied before process termination and reset-fence-summary.json preserve
the actual boundary evidence. Its peer comparison is invalid because these are
intentionally failed sessions; no failed report is promoted into comparison
qualification. Both owned v147/v148/v149 process pairs are stopped. Evidence:
parent work/tekken-owned-netlab-v148-20261021 and v149 counterpart, immutable
packet-delay-result.json, peer-comparison.json and native-reset-fence-terminal.json.

Windows Release GUI/headless and Android arm64 debug compile. All 80 C++ tests
(including expanded deferred-retirement/CLI cases), 22 Python checks and 446 PSP
regressions pass. Logs: parent work/retirement-fence-*.log. Android runtime and
WAN/relay remain untested. The next lifecycle handler must drain/resolve the
unconfirmed tail at this verified pre-clear boundary and establish a shared new
wire epoch before allowing native queue clearing; automatic restart is not
implemented. Existing native offline/disconnect cleanup guards remain separate.

## 2026-10-23: Opt-in replay of a confirmed reset tail

The --tekken6-rollback-terminal-probe option requires an explicit core report,
rejects native audit mode, and remains disabled for ordinary play. At a verified
online reset with no pending input/scene/shadow/reference work and CanRetire true,
it restores the latest saved readiness checkpoint for that same consumed pair
sequence. It replays only the ordered, previously recorded readiness holds; no
new input pair or simulation ticket may be admitted. The bounded poll trace binds
its capture ID, sequence, PDP effect position and controller position. Repeated
holds at the same positions remain distinct decisions; any unexpected order,
sequence, position, extra poll or overflow rejects the trace. A replay mismatch
latches the trace invalid so a later matching call cannot conceal failure.

The recorder includes waits after a GGPO replay capture, while excluding the
separate independent reference pass. That distinction matters when the newest
GGPO checkpoint was created before the preceding correction consumed all of its
recorded I/O. The first v150 implementation omitted that prefix and was rejected
at the first terminal readiness poll; its original reports remain preserved.
Actual/expected effect/controller marks are now exported for rejected polls.

At the reset entry the probe requires every recorded poll and effect/controller
sample consumed, the same enabled manager/role/sequences and reset signature,
and exact full RAM/register/tick agreement with the recorded reset head. It then
uses the existing exact-tick PDP timeline finish API; no logical-cut tolerance,
network-wait rule or state-comparison policy is weakened. Even a verified replay
still stops before executing the queue clear: resolving an unconfirmed tail and
establishing a shared wire epoch are separate work. The ten-second replay deadline
and all existing failure/recovery/discard guards remain active. This adds no
serialized state or syscall entry and changes no ISO/game data. Restoring the
CPU at a new terminal context is a regression risk, requiring owned live checks
in addition to the pure trace and launch-option tests.

The first complete-recording run v151 reached the initial 256-entry limit and
rejected the trace before restoration. The retained trace is now fixed at 4096
entries (64 KiB of host memory); overflow still invalidates it. This changes no
PSP memory allocation. v152 with 20ms one-way delay and +/-5ms jitter retained
455/533 polls, but neither peer could retire: frame count 1331 with confirmed
1329/1326 leaves one/four completed unconfirmed frames. Both stopped before
clearing queues, without attempting a replay. Prior corrections, independent
literal references and live returns were 75/76, with local RAM/register/tick
agreement. That is safety-fence evidence, not terminal-replay qualification.

Owned v153 removed added packet delay to isolate the confirmed tail. Peer 1
reached frame count 1759, confirmed through 1758, native sequence 1880. It restored
capture 2079 and replayed all 598 recorded holds. All 24 MiB of compared user RAM,
CPU/FPU/VFPU registers, ticks and microseconds matched the saved reset head;
there were zero different RAM words. Effect/controller heads matched and the
existing exact-tick finish API returned successfully to live I/O. Its preceding
70 corrections, literal references and live returns also matched. Peer 2 reached
frame count 1768, confirmed through 1761 (six unconfirmed completed frames), so
it did not attempt the terminal replay. Its preceding 64 corrections/references/
returns matched. No test executed the native queue clear or authorized a new
shared epoch. Both reports deliberately remain failed terminal fences and the
strict peer comparator remains invalid; no playable or cross-peer equivalence
claim follows from this single-peer terminal proof.

Evidence is retained under parent work/tekken-owned-netlab-v150-20261021 through
v153, including terminal-replay-original-result.json, terminal-replay-summary.json,
immutable packet-delay-result.json and peer-comparison.json. The combined summary
is work/terminal-replay-evidence-summary.json. All four owned process pairs are
stopped after preserving their reports. Next work is transferring/confirming
retained old-epoch inputs, validating corrected terminal replay independently,
and establishing a shared wire epoch; the existing per-peer reset sequences are
not assumed to be equal.

The saved v149 manager arrays also show peer 1 local producer 1529 and next send
cursor 1524, while peer 2 still lacks completed inputs 1524..1527. This suggests
those confirmations may need transfer from the sender's retained queue before
handover. Producer counts alone do not authorize copying: any such path must
verify actual local record flags/generations and peer/session ownership. Neither
terminal replay nor a local host generation authenticates a new remote epoch.

Windows x64 Release GUI/headless and Android arm64 debug builds succeed. Fresh
81 C++ tests (including the new ordered trace and launch guards), 22 Python
checks and all 446 PSP regressions pass. Logs are parent work/terminal-replay-*.log;
Android build details are in terminal-replay-android-result.json. No Android
runtime or WAN/relay test was performed. Raw gameplay equivalence, unconfirmed
terminal correction, shared-epoch restart and full rematch/disconnect lifecycle
qualification remain open. The real-measurement overlay stays deferred.

## 2026-10-23: Retained local-input tail inspection

The terminal probe now captures a bounded, read-only local-input tail at the
verified online pre-clear reset entry. InspectRetainedLocalTail validates the
reset signatures/caller, enabled online manager, the manager and local role saved
at continuous-session start, equal consumer sequences, 300-record ring ranges,
production/send distances and the bounded session-relative counter interval. It
copies at most 32 actually produced generations, requires present known flags,
and rechecks manager/role/counters/cursor after reading. Failure leaves the caller
output unchanged. Empty production exports no stale slots; counter wrap is handled
by bounded unsigned differences. Producer counts or old presence bits alone never
identify an entry to copy. This inspection does not authenticate a remote epoch.

Local records include additional analog fields that are not in native type-5
messages. Each snapshot preserves all 76 source bytes verbatim in raw; the input
view contains exactly the six native wire words and auxiliary word, validated as
a normalized type-5 input. It does not reject valid local-only analog bytes or
replace them in PSP RAM. JSON retains both views separately: terminalTailPosition
is [manager, localSlot, consumed, producer, sendCursor, count]; terminalTailRecords
contains [sequence, flags, sixWireWords..., auxiliary]; terminalTailRawRecords
contains [sequence, all19RawWords...]. Bound/inspected/valid are distinct fields;
no partial valid tail is exported. Capture samples the same active, unfaulted native inbox token at inspection start;
that observation is not a continuing transport lease or send authorization.
No packet is sent and no native queue is advanced.

The added pure test covers both local roles, empty/short/full tails, ring and
32-bit counter wrap, stale slots outside production, manager/role/mode mismatch,
invalid ranges/cursors/flags, auxiliary validation, full analog preservation,
changed counters during capture, and unchanged output on rejection. The observer
adds CPU-owner memory reads and report data; network history and all existing
state comparisons remain unchanged. There are no serialized state, syscall,
ISO, game-mechanics or production activation changes.

Prior v153 counters suggest that only inputs 1883..1885 existed before peer 1's
reset, while peer 2's unconfirmed interval extended through 1888. Those old
counters are not payload/flag evidence. Even a valid retained entry is not proof
of receipt or permission to clear the old epoch. Recovery must distinguish inputs
retained for transfer from inputs never produced at the sender's reset, and must
validate corrected terminal replay before establishing a fresh shared epoch.

Owned v154 (20ms one-way delay, +/-5ms jitter) used the first inspection build,
which required zero local-only bytes and did not yet export raw records. Peer 1
validated 32 entries 1467..1498 at consumed1493, producer1499, sendCursor1486;
observed flags were 1, 7 and 15. Thirteen produced entries were beyond that cursor.
Its prior 80 corrections/literal references/live returns matched. It stopped at
the reset fence with an unconfirmed completed tail. Peer 2 then took the native
transport-retirement error path before a reset snapshot. The original harness
also tried a screenshot after Core_Stop and recorded CPU not started; that error
and the failed qualification remain preserved. Subsequent harness runs omit this
screenshot when any failed coordinator explicitly requires stop; no pass criterion
or comparator result is changed.

Owned v155 removed added delay and used the full raw/analog-preserving snapshot.
It failed before either terminal inspection: peer 2's existing continuous replay
admission guard rejected a passed/lost retained input admission point at frame1366,
confirmed1364, after 59 corrections. Peer 1 followed native transport retirement.
This provides no terminal-tail evidence and does not qualify the new snapshot or
playable rollback. The admission-order failure is still open; its strict guard
was not relaxed. Keep this failure separate from successful prior local replay
comparisons and from synthetic inspection tests.

Owned v156 restored 20ms one-way delay and +/-5ms jitter with the final snapshot
implementation. Both native reset fences captured 32 valid local entries, and
all exported raw words agree with their separate native wire projections. Peer 1:
consumed1860, producer1866, sendCursor1865, records1834..1865. Peer 2: consumed1873,
producer1879, sendCursor1866, records1847..1878. Both sessions began at wire
sequence122. Peer 2's completed unconfirmed interval is frames1743..1750, wire
sequences1865..1872. Only 1865 is a validated retained sender entry (also pending
at its captured native cursor); 1866..1872 had not been produced at peer 1's reset.
The sampled already-confirmed remote wire input at 1860 matches the sender's
retained bytes. This is one input comparison, not strict gameplay equivalence.
Keyboard-only local-extra bytes were zero in this run; nonzero analog preservation
is covered synthetically, with no Android runtime claim.

Peer 1 again verified its confirmed terminal replay: 663/663 holds, exact user
RAM/register/tick agreement, zero different RAM words and successful exact live
I/O finish. Prior corrections/literal references/live returns were96/96/96 on
peer 1 and105/105/105 on peer 2, with local machine agreement. Both intentionally
stop before queue clearing. Reports remain failed safety fences, raw comparison
remains invalid, and no queued record was retransmitted. Seven unproduced inputs
cannot be fixed by resending the retained queue or silently confirming prediction;
the logical round boundary and corrected terminal replay need coordination.

Evidence is in parent work/tekken-owned-netlab-v154-20261021 through v156:
retained-tail-original-result.json, retained-tail-run-summary.json and, for v156,
retained-tail-summary.json. The combined file is retained-tail-evidence-summary.json.
All owned pairs were stopped after preserving reports. Windows x64 Release GUI/
headless and Android arm64 debug build; fresh 82 C++ tests, 22 Python checks and
446 PSP regressions pass. Logs are work/retained-tail-*.log. Android live, WAN/
relay, full round/rematch/disconnect and raw gameplay qualification remain open.
The v155 admission-order failure also remains unresolved. The new observer does
not execute before reset and supplied no evidence in that failed run; preserve it
for a separate expected/actual admission-mark investigation. No guard was weakened
and no shared new wire epoch or automatic restart is authorized. Overlay is deferred.

## 2026-10-23: Admission-order rejection diagnostics

The v155 admission-order failure previously exported only a generic error. The
history now provides a by-value Recorded mark including valid/sequence/effect/
controller positions for its indexed slot. A collision therefore remains visibly
different from an empty slot or a matching sequence. Inspect retains exactly the
same Ready/Wait/Missing/Passed policy; the diagnostic mark never authorizes input.
Existing pure tests also verify empty marks, retained values, overwritten-slot
identity and the immutability of an earlier copied mark.

Before the continuous coordinator fails a Missing/Passed replay admission, it
records the failure sequence/frame/result, actual and expected effect/controller
positions, retained-slot sequence/validity, whether this is the independent
literal reference, root/latest capture IDs and CPU ticks. It also reports the
last restored root positions, including direct literal-reference restarts.
Result codes are Ready=0, Wait=1, Missing=2, Passed=3. An unobserved failure has
observed=false and frame=-1; zero default marks are not evidence of an error.
The report fields are prefixed continuousAdmission, plus continuousRestoreMarks
and continuousLatestCapture. Values are copied before cleanup releases history.
No admission guard, comparison, I/O replay rule or game data is changed. There
is no serialized state or syscall change. Additional CPU-owner observations and
report writes may affect host scheduling, so owned runtime checks remain required.

Owned v157 repeated the v155-style no-added-delay 3000-frame-target test, attacking
after600. It did NOT reproduce the admission rejection. Peer1 reached frame1613,
confirmed1612, and verified507/507 terminal holds with exact machine/live-I/O
finish; preceding corrections/literal references/live returns79/79/79 matched.
Peer2 reached frame1618,confirmed1610, and stopped at the unconfirmed reset fence,
with preceding78/78/78 local comparisons. Both failure-observed flags are false.
The terminal reports remain failed safety fences, not passing peer or playable
qualification. The immutable harness result sampled peer1 during terminal replay;
its separately preserved final report records the later successful local finish.
This non-reproduction does not resolve v155 or permit a new wire epoch.

Owned v158 applied 80ms one-way delay, +/-20ms jitter, every-17th gameplay packet
loss and a six-second complete gameplay-packet outage. Measured outage was6.094s;
reported frame counts before were191/180 and at restoration210/180 (these are
sampled report positions, not an exact per-update stall trace). Both resumed and
advanced to1376/1385, confirmed1374/1376. Corrections/literal references/live
returns were78/78/78 and80/80/80, with local RAM/register/tick agreement. Native
recovery-send selections were2327/2046;1869 packets were faulted. Neither peer
observed an admission-order rejection. Peer2 stopped at the unconfirmed native
reset fence, then peer1 followed the verified native transport-retirement abort.
This verifies recovery across the longer outage within the owned experiment;
it does not qualify a round restart, WAN or strict cross-peer gameplay. Overall
passed remains false and the strict comparator invalid. The v155 failure remains
unresolved because neither new run reproduced it; default zero failure marks are
not substituted for missing evidence from the original v155 build.

Windows x64 Release GUI/headless and Android arm64 debug build. Fresh82 C++ tests,
22 Python checks and446 PSP regressions pass. The history-metadata assertions
extend Tekken6ShadowInputs within the existing82 tests. No Android runtime test.
Logs are parent work/admission-order-*.log and Android result JSON. Evidence in
work/tekken-owned-netlab-v157-20261021 and v158 includes immutable harness results,
admission-order-original-result.json and admission-order-summary.json; combined
admission-order-evidence-summary.json retains both outcomes. Owned processes are
stopped after preservation. Next: obtain real rejection marks if v155 recurs,
reconcile the unconfirmed/unproduced round-end tail through a shared logical
boundary and independently checked terminal correction, then establish a new
shared wire epoch. No automatic restart, raw comparison relaxation or overlay
activation was added. Playable rollback remains unfinished.

## 2026-10-23: Keep checkpoint lock contention out of guest timing

Owned v159 reproduced the admission rejection in the original 5047983 build.
Peer2's GGPO correction (not its literal reference) reached native sequence1690,
relative frame1568, in a root1689/head1697 window. Its retained slot was valid
and matched sequence1690. Expected network/controller positions were4109/2320;
actual positions were4109/2321. The restored root was4107/2319. Thus the failure
was a passed controller position, not a missing or overwritten admission slot.
The report preserves failure ticks38405532444 and root/latest captures1887/1896.
The original report is admission-order-original-result.json under owned v159.

Inspection found a source of nondeterministic guest wait cycles: a failed
nonblocking AdhocControlLease in the continuous commit/preparation path called
HoldNativeUpdate and let the guest execute. Worker lock contention depends on
host scheduling, so those cycles can differ between live execution, GGPO and
literal reference even without a newly recorded network/controller effect.

Those two operations now request a bounded100ms host-only lock retry. Contention
does not run the guest or modify its controller cursor. Exhausting the deadline
fails before commit/preparation instead of adding an unrecorded guest wait.
Existing users of AdhocControlLease retain its default nonblocking behavior.
The control-worker-before-event/peer-lock order and recursive owner tracking are
unchanged. Reports export continuousCommitHostWaits and
continuousPrepareHostWaits, each indexed live/replay. The legacy guest lease-wait
poll counters stay zero in this path. Network/prediction/scene-ticket waits and
strict admission positions retain their existing checks.

The AdhocControlLease test covers recursive ownership, immediate rejection on a
foreign owner, a bounded timeout without ownership, eventual acquisition after
release, and cleanup of thread-local ownership on both threads. Fresh83 C++
tests,22 Python checks and446 PSP regressions pass. Windows x64 Release GUI and
headless and Android arm64 debug build. No Android live claim. Logs are parent
work/checkpoint-host-wait-*.log and the Android build result JSON.

There is no serialized-state, syscall-table, ISO or game-data change. The
opt-in localhost coordinator is the only caller requesting the new wait.
Potential regression risk is host stalling during the100ms retry budget, including external
network deadlines and audio pacing; a timeout fails the experiment. Timed worker
acquisition is bounded to avoid waiting indefinitely on a control transition.
This change removes a timing hazard; repeat owned runtime evidence is needed to
assess recurrence of v159. No raw peer comparison is relaxed, controller sample
discarded, input invented or new round epoch authorized. Round-end unproduced
inputs, strict cross-peer gameplay, live Android, rematch and WAN remain open.

Owned v160 did not reach gameplay: its fixture expected IDs1/2 while an existing
user PPSSPP window kept the shared instance allocator alive. Preserve the failed
fixture result; it supplies no rollback coverage. The external work harness now
reads that allocator through a read-only mapping, predicts the next two IDs using
the existing native allocation rule, admits exactly their two MACs and checks the
allocator after launch. An intervening allocation still rejects the run. It does
not stop, control or alter the user's separate emulator or change fixture rules.
This is parent work/run-owned-packet-delay-host.py, not production emulator code.

Owned v161 repeated the no-added-delay3000-frame-target test with attacks after600.
It reached frames1573/1583, confirmed1572/1574, without admission rejection.
Corrections/literal references/live returns were83/83/83 and72/72/72, with exact
local RAM/register/tick comparisons. Live host lock retries were commit1/0 and
preparation17/13; no replay host contention was observed. Peer1 reproduced676/676
terminal holds with exact terminal machine/I/O finish. Both still stopped at the
existing reset fence (peer2 has unconfirmed inputs); the overall result remains
false and the strict comparator invalid. This non-recurrence plus exercised live
contention is evidence for the timing change, not proof that every cause of v159
is resolved or that the round can restart.

Owned v162 used80ms one-way delay, +/-20ms jitter, every17th packet loss and a
6.125s measured complete gameplay-packet outage. Sampled frames before were
210/203 and at restoration217/210; these are report samples, not per-update stall
measurements. Both resumed to600/605, confirmed599/604. Corrections/references/
returns29/29/29 and26/26/26 matched local RAM/registers/ticks, and both native
sessions passed and released their checkpoints/inboxes. The transport/local
harness checks passed;619 packets were faulted. Admission failure flags are false.

The strict peer comparison still reports mismatch over20 common confirmed
samples. Wire input pairs and named move/clock fields match. Raw differences are
at candidate native animation words0x414,0x8E4 and0x8E8; their gameplay implications
remain unqualified. No words were masked or values forced equal. Overall passed
therefore remains false despite both local sessions passing. No Android device
was attached to ADB for live testing. The overlay remains deferred.

Original final peer reports are checkpoint-host-wait-original-result.json in
v160/v161/v162, alongside their immutable packet-delay-result.json. Combined
work/checkpoint-host-wait-evidence.json includes v159 and the new run outcomes,
source/binary hashes and test scope. All owned emulators were stopped by their
recorded PID/executable identity after preserving reports; the user's window was
left running. Next: validate the remaining admission-order possibilities, resolve
cross-peer state differences and coordinate confirmed terminal input/epoch
handover before permitting round reset, rematch or live Android/WAN qualification.

## 2026-10-23: Entity-aware native RNG evidence and earlier queue-clear barrier

Read-only native v165 verifies the RNG arithmetic and fighter counter assignments
without GGPO, shadow inputs, checkpoints or readiness bypass. Six log-only sites
record before/after RNG state, returned values, seed arguments and initializer
stores. Entity and thread identity are required because the same initializer is
also used by other game entities. Tools/rollback/analyze_native_rng.py checks
complete calls, the exact64-bit recurrence and masked high-word result. Fighter
counter stores additionally need the same entity/thread and exact initializer
return, followed by output modulo range plus base. Other entities cannot supply
a fighter's result. Truncated, ambiguous or mismatched calls reject. CLI success
means recorded arithmetic only; it is never a gameplay or peer-equality pass.

The complete captured v165 logs contain13/12 checked RNG transitions and two
fighter initialization stores each (counts include execution outside the sampled
audit window). Both native audits completed600 frames. Fighter1's initial counter
is145 versus97; fighter2's is82 versus285. The observed per-context random states
already differ before these initializations. These observations establish the
native RNG origin of these recorded counter values; they do not certify every
consumer, every later raw difference, or absence of a combat effect. Strict raw
comparison still fails over20 common samples. Inputs and named move/clock fields
match. No seed, field, comparison or original result was changed.

Static dataflow identifies08B793A4 selecting context from k0+4, with a fallback at
08BF0BD0. Its seed fields are context+A8/AC. The direct seed caller0889D5C4 obtains
its value through08B78B5C and import08B88FB8, NID27CC57F0 (sceKernelLibcTime).
No runtime seed event was captured in v165, so exact boot seed/draw chronology is
not claimed. Kernel libc time already uses a saved start_time plus emulated time;
RTC base time is also serialized. There is no missing wall-clock journal fix here.
The verified ISO EBOOT matches the static image, SHA256
e45003fb9bd81fd5e4c8ad9c479b20745820cc691be7c263b6762a0f4df4e36a.
See work/early-mode-reset-image-profile.json and native-rng-*-static.txt.

v163 omitted entity identity and its original analysis rejected ambiguity. Those
results remain preserved. v164 never reached gameplay: the external observer's
mmap API created a read-only allocator section when no emulator existed, blocking
native allocator writes. The work harness now uses OpenFileMappingW/MapViewOfFile
with read-only access to an existing object only; absence is handled without
creating an object. It still checks the predicted owned IDs after launch. The
failed startup is not rollback coverage. No user emulator or allocator is written.
The RNG helper's13 regression cases plus prior checks give35 passing Python tests.

Native-only v166 shows an earlier destructive path:089B8C2C sets manager+0x10 and
can reconfigure buffers and zero queue counters before089B83B0 is entered.
In the first observed online-to-offline transition, both peers' consumed counters
are1943 at the setter and zero at reset entry. Native mode/reset observations
share UID114 and k0=09FFFB00. These sites do not establish the input producer's
thread. The old reset-entry guard protects that function's writes, but alone is
too late for mode-changing callers. Historical descriptions of it as protecting
all queue clearing must be read with this limitation.

The opt-in continuous coordinator now interposes at089B8C2C before its prologue.
InspectInputModeReset validates44 setter instructions, the19 reset instructions,
the original manager/role, old/target modes, and each exact caller including the
following reset call. Unchanged-mode setup is also fenced because the subsequent
reset remains destructive. The existing089B83B0 barrier is retained as a stopping
fallback for direct/unexpected reset routes. Keeping both barriers needs nine
physical instruction cuts. Core's bounded maximum increases from eight to nine;
CPU ownership, uniqueness, alignment, callback/reentry and teardown checks stay
unchanged. ExecutionBoundary tests exercise all nine on interpreter, JIT, IR
interpreter and IR JIT, and reject ten. No old barrier was traded away.

The retained-tail reader shares a checked-cut implementation. Its original public
entry remains tied to the old reset PC; the new entry validates the real earlier
PC/caller and requires an old online mode. Raw-tail capture remains restricted to
online setup, not offline cleanup. The new diagnostic fields nativeResetFencePC,
nativeResetFencePrimaryPC and nativeResetModeBefore/After distinguish observed
entry from installed primary entry and old mode from requested mode. Unobserved
PC is zero. Terminal independent replay now ends at the earlier entry and still
requires exact RAM/register/tick/I/O-head equality. It still stops after a local
proof because no shared new wire epoch has been negotiated.

There is no serialized-state, syscall-table, ISO or combat-data change. Regression
risk is an additional owned JIT/interpreter cut and an earlier stop for unsupported
mode transitions. All84 C++ tests,35 Python checks and446 PSP regressions pass;
Windows x64 Release GUI/headless and Android arm64 debug build. Android remains
compile-only. Logs are work/early-mode-reset-*.log. The source RNG helper is in
commit05e0f44; the runtime changes are separately qualified below.

The first candidate live run v167 reproduced the remaining admission rejection
before reaching either reset barrier (observed fence PCzero). Peer1 GGPO replay
at sequence749/frame628 in root744/head752 expected I/O1841/1073 but observed
1841/1074. The retained slot is valid; restored positions1834/1069. Corrections/
literal references/live returns29/29/29 matched before failure; peer2 had31/31/31
before native transport abort. Live/replay commit lock waits0/0, preparation5/0,
scene-ticket waits0. The c6a25c9 host-lock change therefore does not resolve every
admission-order failure. The guard was not relaxed. Original reports are
work/tekken-owned-netlab-v167-20261021/early-mode-reset-original-result.json under
each node. This run does not validate terminal replay at the new cut.

Owned neutral-input v168 reached the new primary entry on both peers, at native
sequences3898/3896 and relative frames3776/3774 (confirmed3771/3771). Both report
valid mode1-to1 cuts at089B8C2C with old counters intact. No corrections occurred:
this is barrier-entry coverage only. The normal completion gate also requires
corrections, so execution ran beyond its configured3000-frame target before the
native timer transition. The bounded retained-tail observer did not qualify it;
neither terminal replay was attempted. Do not broaden that observer or invent
confirmations to turn this run into a terminal proof. Both stopped at the fence;
overallfalse/strict comparison invalid remain.

Owned v169 applied80ms one-way delay, +/-20ms jitter, every17th packet loss and
a measured6.094s complete gameplay-packet outage. Sampled reports before187/180,
at restore210/180, later advanced to1494/1499, confirmed1492/1490. Completed local
corrections/references/returns83/83/83 and91/91/91 matched RAM/registers/ticks.
No admission rejection was observed. Peer2 reached the valid earlier mode1-to1
barrier at native sequence1623. Its retained local tail remains valid: producer
1629, native send cursor1615,32 raw/projected records. Unconfirmed completed inputs
prevented a terminal replay attempt. Peer1 subsequently failed the existing native
abort timeout/retirement verification after a transport-epoch change. This is
not automatic disconnect/recovery or round qualification. Overallfalse and strict
comparison invalid remain;1990 packets were faulted.

v169 also has three log-only queue-producer candidates, installed when reports
showed frames210/199. They neither paused the CPU nor changed guest registers,
RAM or inputs, but logging can affect host scheduling. Positive local writes at
089B86D4 (return088AB7D4) were2143/2431; remote insertion at089B8890 (return089C468C)
was1563/1500. Every observed local increment was one, and every observed writer
used guest UID114/k0=09FFFB00. Counts include GGPO and literal replays; they are
not counts of fresh physical samples. There were no hits at candidate089B8560.
Native mode/reset traces in v166 also use UID114, which supports a shared task
hypothesis, but one combined live capture is still needed before relying on it
for a thread-suspension design. Suspending that task must not be assumed to leave
local input production running. Producer coverage is not exhaustive.

Evidence is in parent work/tekken-owned-netlab-v165-20261021/native-rng-summary.json,
v166/early-mode-reset-native-summary.json, v167/v168/v169 per-node preserved
early-mode-reset-original-result.json and immutable packet-delay-result.json;
v169 also has producer-instrumentation.json and native-producer-summary.json.
All owned processes were stopped by their saved PID/executable after preservation.
No default/production activation, new wire epoch, queue-clear permission, strict
comparison relaxation or overlay change was added. Next: resolve the recurrent
controller admission overshoot using original/replay timing evidence, retain and
reconcile real terminal inputs before leaving their producing loop, then validate
shared terminal correction/epoch handover and full round/rematch/disconnect on
Windows and live Android. Terminal independent replay at the new entry remains
unexecuted in these runs because its confirmed-tail prerequisites were absent.


## 2026-10-23: Native admission timing evidence

The recurrent extra controller sample is still rejected. AdmissionHistory now
retains the original guest tick at each live admission, alongside its unchanged
exact effect/controller marks. Ticks are diagnostic only: they cannot authorize,
delay or relax admission. The continuous experiment exports the last eight replay
admission attempts since the latest root restore, in chronological order. Each
row contains sequence, actual effect/control positions and ticks, retained slot
identity/positions/ticks/validity and the original inspection result. A separate
restore tick identifies the start of that correction or literal reference. No
serialized guest state, controller sample or networking decision changes.

This evidence distinguishes a late replay visit from a lost retained mark without
attributing the cause from one counter alone. A successful local correction is
still checked against independent literal replay before return to live I/O.
The 32-entry admission ring remains bounded; a slot collision still rejects.
The existing readiness test checks diagnostic tick retention (including the
largest safe integer for JSON-number readers) and replacement/default tick metadata while keeping
the same Ready/Wait/Missing/Passed results.

Windows x64 Debug/Release and Android arm64 debug build;84 C++ tests,35 Python
checks and446 PSP regression tests pass. Android remains compile-only. Owned
v170 startup was invalid: running the headless regression suite concurrently
changed the shared instance allocator. Its strict check rejected the fixture
before invitations, with no gameplay coverage. Its original reports and failure
remain preserved. Stop those owned PIDs by saved executable identity, finish the
regression suite, then start v171 in isolation; never weaken allocator validation.


Owned v171 no-added-delay reached valid earlier mode1-to1 barriers on both peers:
first sequences122/121, completed2279/2280, confirmed2272/2273. Native cut sequences
2402/2401 and local producers2406/2406 remain intact; both32-record retained tails
validate. No corrections occurred and the final seven completed updates remain
unconfirmed, so terminal replay was not attempted. Overallfalse/strict comparison
invalid remain. This is entry/retention coverage only.

v172 is an invalid fault-test fixture, despite its native observer reaching the
fence. The setup screenshot requested stepping after an invitation could already
have entered gameplay; the helper waited there and never enabled its requested
20ms policy. The fault config remained empty and delayed-packet count stayed0.
No latency, correction or recovery coverage is claimed. Preserve original reports,
then stop the owned pair by saved PID/executable; the helper consequently records
a connection-reset error. Its original failure is not rewritten as passing.
The external fixture now removes that post-invitation screenshot/CPU pause and
uses an absolute15s debugger-response deadline. Previous helpers are preserved
under work/*before-no-invite-shot.py and*before-deadline.py. These changes affect
only disposable owned test automation, not emulator or user settings.


Owned v173 (with the non-pausing invitation checkpoint) actually enabled80ms
one-way delay, +/-20ms jitter and every17th drop. A measured6.109s complete packet
outage held sampled frames183/180 before and at restoration; peers subsequently
reached1394/1399. Both completed79 GGPO corrections,79 independent literal
references and79 returns to live I/O, matching RAM/registers/ticks. No admission
rejection was observed. Recorded last-reference polls show nonzero guest tick
drift with equal retained I/O marks (for example26892 cycles early/late cases),
so tick drift alone cannot be labeled a missing controller sample or a pass/fail
cause. The extra-sample failure fromv167 is still unresolved, not made passing.

Peer2 stopped at valid primary089B8C2C, online-to-online, sequence1521, with old
queue state intact, producer1527/send1515 and32 valid retained records. Its seven
unconfirmed completed frames prevented terminal replay. Peer1 later detected a
transport-epoch change and completed the existing native abort path: final phase
native-aborted, nativeAbortExitedOnlinetrue, cleanupError empty, stop-required
false. The immutable harness sampled it earlier while native-aborting; retain
both that result and the later per-node original report. No successful match
handover, terminal replay, reconnect/rematch or gameplay-equality claim follows.
Overallfalse/strict comparison invalid remain;1838 packets were faulted.

Evidence: parent work/tekken-owned-netlab-v170/v171/v172/v173-20261021 contains
immutable packet-delay-result.json and per-node admission-timing-original-result
.json. The source/binary/test/ownership manifest is work/admission-timing-evidence
.json; build/test logs use admission-timing-*. All owned pairs were stopped using
saved PID/executable checks. The separate user emulator was left untouched.
Next: use retained original/replay timing and controller-event evidence to
reproduce the extra sample, reconcile real terminal tails before stopping their
producing loop, then validate coordinated terminal correction/new shared epoch,
full rounds/rematches/disconnect, live Android and WAN/relay. All remain gated.


## 2026-10-25: Hold the scene during automatic startup

The earlier v202 activation result did not establish peer synchronization. Its
32 aligned confirmed samples have equal input pairs but a persistent two-frame
fighter-clock/move-counter difference. A bounded host-only trace in v204 located
the extra updates: while both native input heads were held at sequence304, the
same online PSP task (UID276, return08A2C440) kept entering the scene routine.
Its A0=0 argument still runs physics. P1/P2 clocks advanced from305 to310 on one
peer and305 to312 on the other. No new execution hooks were needed for the trace.

Automatic startup now retains the manager, role, sequence, PSP task and measured
fighter clocks/move counters at the first held readiness cut. Further scene
entries at the verified online caller return without running physics. Every such
entry checks that the held identity and measured scene remain unchanged. The
preceding scene had completed in this same task before the readiness cut in the
observed native ordering. Unknown callers/task changes stop the experiment.
Guest clocks/counters, move data and damage are never overwritten to force a match.

The readiness digest includes the origin's verified neutral-input prefix and the
actual two fighter clocks and move counters in canonical P1/P2 order. This is a
partial startup anchor, not a full simulation-state checksum. Offers select the
origin; only the local held cut can select its measured checkpoint. Early peer
HELLO/ACCEPT packets are ignored until the local measurement exists and are
retransmitted normally. A changed local anchor or a matching-scope peer with a
different anchor cannot authorize startup. A scoped CANCEL can still decline an
attempt before a local measurement. The executable profile domain is advanced
to scene-gated v2 so older startup builds cannot silently negotiate with this one.

After a scene call has been suppressed, an ambiguous failure stops instead of
silently reverting to native gameplay. An OFF/stock peer still supplies no offer,
so no origin hold or scene suppression occurs. Default-off behavior and the
native game packets are unchanged. The main regression risk is the opt-in
profile's CPU cut dispatch and startup scheduling; no serialized state, syscall
layout or save-state version changes were made.

Owned v205 activated at native origin302 with one added delay frame. Both measured
anchor303/303 clocks and3/3 move counters; seven scene calls were suppressed on
each side and held clocks did not advance. The final32 aligned confirmed samples
have equal input pairs, clocks and move counters. Raw fighter differences at
0x414 and sometimes0x8E4 remain unclassified and unmasked. The strict released-
report audit remains unchanged; this is named-field diagnostic evidence only.

The idle match still stops at the old round fence: native sequences3900/3891,
completed frames3598/3589, confirmed3591/3588. Both cuts are valid online-to-online
mode resets; one adapter can retire and the other still lacks confirmations.
Neither terminal replay nor a shared new wire epoch was authorized. This exposes
a remaining round-timing/handover issue rather than completing rounds or rematches.
Zero corrections occurred; no live correction or disconnect qualification follows.

Evidence is retained in parent work/relay-startup-scene-v204-analysis.json,
relay-scene-hold-v205-round-result.json, relay-scene-hold-v205-round-analysis.json
and the per-node preserved reports. v206 repeats startup with eight/seven suppressed
calls and fixed clocks; its intended delay fixture selected an inactive configured
MAC, so zero delayed sends occurred. It provides no one-second-delay coverage.
The retry selects an actual registered host-control recipient and logs measured
delivery delay. The original fixture failure remains preserved.

88 C++ tests and446 PSP regression tests pass with the scene hold. Startup tests
cover each measured anchor word, origin binding, empty/changed anchor rejection,
early readiness, drifted peer rejection and pre-hold cancellation, in addition
to the existing role/scope/nonce/send/timeout cases. Full round handover, rematch,
recovery, cross-device activation and public/WAN relay corrections remain pending.


Owned v207 actually delayed59 host-control sends to one registered recipient.
Measured delivery delays are retained in relay-scene-hold-v207-delay-evidence.json.
This attempt failed before activation: at common native sequence301 the measured
clocks were302/302 versus301/301, already different when the hold began. Both held
clocks then stayed fixed (ten/six scene calls suppressed). The native transport
invalidated during negotiation (deleteFriendByIP/pdp_postoffice_recover), and the
session stopped without acknowledging a mismatched scene. This is a preserved
failure, not a successful long-pause, activation or recovery test. A one-frame
pre-hold scene-order difference and control/transport recovery remain to resolve.
The invalid initial v207 fixture script is retained separately; no game ran in
that syntax-error attempt. No bounds, clock values or acceptance checks were
relaxed to turn the actual failure into a pass.


### Post-round boundary investigation (2026-10-25)

Owned v208 reproduces the later reset sequence difference (3890/3899). Added
read-only diagnostics retain two bounded 16-word regions at08C140A0 and08C00E30,
a partial held/reset snapshot, and up to32 phase transitions at readiness cuts.
Their semantics are incomplete; they do not authorize a new epoch. Native input,
fighter and timing values are never patched to make those observations agree.

Owned v209 has32 aligned samples with equal observed round globals through the
round end. v210 additionally records the same phase transitions on both peers:
sequence3768 changes4->5; sequence3769 enters5; sequence3888 first enters10/10,
phase counter/total0 and fighter clocks1/1. Each has completed the preceding
scene at that readiness cut. Later mode-reset calls occur at3891/3900, after
three/eleven native post-round updates. Thus the later reset difference alone
does not establish an earlier round-countdown divergence. The handoff into the
native next-round preparation is still unresolved, and remains fenced.

A separate launch-only --tekken6-rollback-round-drain-probe is limited in the
session to an owned localhost automatic relay pair. It observes the first5->10
readiness cut after committing the completed scene, requests only pending GGPO
corrections/real confirmations, and yields at the same PC instead of producing
another PSP instruction, clock tick, input sample or native I/O call. The manager,
role, sequence, PSP task, ticks, named clocks and observed globals must remain
unchanged. It holds for a bounded ten-second observation, including after local
confirmation. A terminal HELLO/ACCEPT exchange uses the established bound relay
channel, distinct terminal sequence and a domain-separated partial-state digest.
Both local confirmation and peer agreement are reported separately. This digest
is not a full-state proof. Startup messages cannot satisfy terminal agreement.
It never clears queues, releases a new round, reuses a wire epoch for a new
simulation, or enables public relay handoff. During phase5 the owned probe waits
for real confirmations before admitting further speculative post-round work,
while allowing native network tasks to continue. Each held sequence has a timeout.

The main regression risks are diagnostic/report overhead in the opt-in profile
and CPU scheduling in the explicitly enabled owned probe. No additional execution
hooks or serialized-state changes are introduced. C++ command-line coverage
checks the probe is absent by default and parses for both application/headless.
Evidence is in parent work/relay-round-v208-final.json, relay-round-v209-final.json,
relay-round-v209-globals-analysis.json and relay-round-v210-final.json. Individual
CPU reads/disassembly during these runs make them diagnostic observations, not
strict uninterrupted multiplayer qualification. No delay, correction, rematch,
disconnect or cross-device pass is implied by idle local-relay measurements.

Owned v211 reached common sequence3888 on both peers, but one had six outstanding
inputs while the other was fully confirmed. Immediate stopping of the confirmed
peer invalidated the other's transport. The probe now retains the confirmed peer
during the bounded observation and drains during the phase5 animation. v212 did
not activate rollback: its lobby invitation failed, so it supplies no round-drain
coverage. Connected-lobby screenshot pauses were removed from the next fixture.
Terminal agreement unit coverage rejects stale startup/end messages in both
directions and requires a locally sent acceptance. Latest Windows build passes
88 C++ and446 PSP regression tests; live terminal agreement is still under test.

Owned v213 activated automatically through the localhost relay with one added
input-delay frame. Both peers held terminal sequence3888 after3583 completed
frames, confirmed frame3582, and both reported roundDrainConfirmed=true and
roundDrainPeerAgreed=true. One peer waited260 postlude cycles, the other zero.
Both stopped after the bounded probe with next-round release still fenced; no
native reset was admitted. Evidence: parent work/relay-round-v213-final.json
and relay-round-v213-preserved.json. This confirms only the idle local-relay
terminal agreement prerequisite. Fresh-round epoch/rearm, correction/delay stress,
full-state equivalence, rematch/recovery and Android relay validation remain open.

### Confirmed retirement into native loading (2026-10-25)

A separate launch-only --tekken6-rollback-round-retire-probe implies the owned
round-drain probe. It remains restricted to automatic localhost relay sessions.
After unchanged-cut checks, actual final-input confirmation and terminal peer
agreement, GGPO releases its checkpoint handles and the timeline provider closes.
The native input manager, both complete300-entry queues/flags, GPRs, PC and ticks
are compared before/after retirement. Any difference stops the test. The bound
relay channel remains alive and retransmits terminal agreement during native
loading. The old adapter cannot receive further inputs or run predictions.
Both native reset entry points remain fenced, with a15-second handoff deadline.
This does not yet authorize queue clearing or a fresh round wire epoch.

Risks: changing CPU scheduling and ending network/controller journals at a new
verified cut can expose native timing and provider-cleanup bugs. Those effects
are limited to this explicit owned test flag. No serialized fields or ISO/game
mechanics change. The normal rollback setting retains its existing reset fence.

Owned v214 was interrupted with1110/1140 recorded frames, before the ending;
it provides no retirement result. Fresh v215 completes3587/confirmed3586 on both
peers, confirms/agrees at3888, releases the old GGPO/timeline, and reaches the
mode-reset fence at3889 on both. roundHistoryReleased=true; all seven pending
rollback flags are zero. Both stop before queue clearing as intended. Evidence
is in parent work/relay-round-v215-final.json and relay-round-v215-preserved.json.

### Owned fresh-round wire experiment (2026-10-26)

--tekken6-rollback-round-resume-probe implies retirement/draining and remains
restricted to localhost relay testing. A separate profile digest prevents normal
rollback peers from joining this experiment. At the verified native mode-reset
entry, both peers negotiate the next epoch and a new session identity derived
from the established session, confirmed terminal digest and identical reset
sequence. Epoch overflow, changed producer/sequence/thread/ticks or unsupported
reset paths stop. This partial digest is not a complete canonical combat-state
proof. The direct reset must follow the authorized mode setter.

An unused retired receive hook is replaced by the pinned native reset return
cut, keeping the10-hook limit. No inputs are delivered between epoch arming and
the reset return. The return checks every native queue counter is zero before
enabling delivery and replacing the old session with a fresh startup attempt.
The scratch arena is freed after its history closes. Normal runtime flags do
not authorize these resets. Native packet tag is not a unique round identifier:
08A2A8BC passes fixed values to089C40F4, which stores the tag at sender+108;
089C4658..089C4660 compares received tag with that value. Static observations
are preserved in parent work/round-native-tag-static.txt and callers.txt.

The host T6RI envelope binds native input datagrams to the negotiated session and
epoch. It wraps the original native/T6GP bytes without editing them. Only the
bound opponent's input datagrams use this scope. Stale/raw old-round inputs and
foreign/invalid host envelopes are discarded before the PSP parser. Other native
messages pass normally. The envelope is removed before input observation and
journaling. Transport invalidation makes the host binding unusable. No state
serialization changes are introduced. A non-consuming postoffice payload peek
allows exact native buffer-size preflight without hiding a consumed packet in
an extra host cache. New tests check truncation/order preservation, generation
rejection, native/private payload identity and malformed envelope lengths.

Risks include relay receive ordering, CPU scheduling, journal lifetime and
rearming a second session. Idle activation alone does not validate correction,
held controls during round startup, disconnect/recovery, rematch or WAN/Android.
The latest implementation is under build/live validation.

Owned v216 (fresh-wire profilev1) completes terminal agreement/reset at3888/3889
on both peers, closes the old history without queued-input/register/time changes,
and starts a second automatic1F session with fresh nonce at origin302 using wire
epoch3. Both have300 new-round packets sent/received in the early observation.
A later owned movement/punch input sequence produces one actual1-frame correction
on peer2 and one successful literal reference replay. This did not force late
confirmations. At the final match boundary, both change5->7, not5->10, at4068.
The original probe rejects this unsupported offline cleanup before clearing
queues at4069, as required. This is not a result-menu/rematch pass.32 common
confirmed samples match native input words and sampled round globals. Raw fighter
word differences remain at248,414,8E4,8E8; none were hidden or patched. Full peer
combat-state equivalence remains unproven. Evidence: parent work/relay-round-v216-
final.json, live-inputs.json, preserved.json and peer-analysis.json.

Profilev2 adds the observed5->7 final-match path. The same confirmed retirement
and next-epoch agreement applies before its mode0 setter, which clears queues
before the direct reset. The direct call must therefore see zero counters on
this path. A separate pinned return08A2B654 validates mode0 and zero counters
before enabling the new scope; the new coordinator waits through native result
menus until online input resumes. The mode1 intermediate-round return remains
08A2A8FC. This change passed88 C++ and446 PSP regression tests. Final-match
cleanup, rematch and repeated handovers are currently under live verification.

Owned v217 profilev2 crosses both mode1 and mode0 resets, negotiates epochs3
and4, and creates a third waiting coordinator. Both queues clear normally and
no rollback error is reported for those handovers. The visible menu is later
"Returning to lobby", not the expected result/rematch menu. Therefore no rematch
pass is claimed. Both remain connected to the lobby server. After acknowledging
that prompt and inviting again, automatic startup rejects a one-frame scene
difference at common input302: clocks303/303 versus302/302, move counters3/3
versus2/2. This reproduces the earlier pre-hold ordering problem even without
a synthetic WAN delay. Evidence: relay-round-v217-final.json, preserved.json,
relay-match-v217-reinvite.json and both native-result-menu.png screenshots.
The screenshots were taken only after mode0; that pause is not gameplay proof.

Profilev3 gives each native warmup consumption exactly one scene ticket, before
GGPO activation as well as after it. The verified consumer finish records the
new sequence. Further input consumption waits until that scene completes. The
online scene-readiness branch may admit the already-consumed pair even if the
next input pair is absent; scene calls without a ticket are deferred. The common
startup hold can therefore only begin after its preceding scene. Ticket tests
reject replacement, skipped/repeated sequences, mismatched manager/sequence and
repeated completion. This changes scheduling only in the owned round-resume flag;
normal activation retains its previous guards. Live verification is pending.

Owned v218 profilev3 did not activate rollback. Its warmup ticket wait was placed
before the startup coordinator, preventing route negotiation from progressing.
It eventually reached a native scene-readiness rejection and incorrectly declined
to native play despite prior warmup scene deferrals. Both owned processes were
stopped and the original failure retained; it is not a correction or playability
result. Profilev4 narrows the pending-scene wait to the negotiated origin and
forbids fallback after any warmup scene deferral/readiness bypass. Stale T6RI
envelopes are also rejected after transport invalidation and on other native
sockets, rather than becoming raw PSP input; ad hoc shutdown clears this host
filter. These changes remain under build/live validation.

Owned v219 profilev4 again rejects before activation. Its startup trace shows
1943 native consumed scenes with zero fighter clocks and no event1 fight-input
readiness cuts, followed by Tekken's normal pre-fight reset to sequence0/phase3.
Thus the gate was tracking the character-loading input loop before the verified
fight sampler ran. This explains the rejected ticket at the normal initial reset;
no origin/confirmation guard was loosened. Profilev5 enables warmup ticket
tracking only after the first validated fight-input readiness cut sets warmed_.
The earlier origin-only wait and changed-scheduling fallback prohibition remain.
Original v219 reports and the failed contact attempt are retained.

Owned v220 profilev5 activates after303 warmup scenes on both peers. Held clocks
303/303 and move counters3/3 match. Low-attack contact samples match health180
versus128. Round/mode0 handovers complete, and reinvitation in the same running
game activates again, fixing the reproduced startup rejection for this local
case. A later repeated low-attack sequence records health180 versus8 then0 on
both peers, crosses a KO into the next round, and reaches a visible native winner
result screen with rewards/rank UI intact. No injected input confirmation or
game memory edit was used. The subsequent menu test does not activate a rematch:
FriendFinder loses the lobby socket (10053), and the native network-error prompt
is visible. CPU-paused screenshot captures were involved, so an uninterrupted
menu test is required before attributing that loss or qualifying rematch.
Evidence: relay-match-v220-contact.json, relay-match-v220-reinvite.json,
relay-match-v220-end-menu-test.json, relay-round-v220-preserved.json and images.
The v220 source passed88 C++ and446 PSP regression tests. Android runtime, WAN
delay/disconnect recovery and complete combat-state equivalence remain open.

Owned v221 runs two low-attack rounds with no CPU/GPU stepping or screenshots.
Both mode-reset handovers complete, and both native lobby/control sockets remain
connected after the scripted default menu confirmations. No rematch activates;
therefore the earlier screenshot-associated socket loss is not required for this
menu-selection failure. A non-pausing desktop observation shows Returning to
lobby. v222 explicitly moves up twice from the default menu before confirmation;
the requester then visibly shows Request denied. v223 serializes requester and
receiver input but again does not activate a new fight; the receiver shows
Returning to lobby. The receiver-dialog selection/timing remains unverified,
and none of these observations is reported as a rollback rematch pass. v224
repeats with a longer receiver-dialog wait. All failures/reports are retained.

ARM64 Android normalDebug compiles successfully with the isolated rollbacktest
application ID/version1200458. A metadata rebuild verifies native2c9811f and
profilev5 in libppsspp_jni.so. APK SHA256 is
1f6fb7d351063c4664a43842c4ef564bb507a6f12838b97b76f820befdbd3141.
The phone is not connected; no installation, boot or Android multiplayer test
was performed for this APK. A copy is retained in parent outputs/
PPSSPP-RelayRoundHandover-20261026 with its research-only limitations.

Owned v224 refines the next-reset failure: both peers agree terminal input4069,
with all old frames confirmed and history released. Native cleanup later polls
4070 on one peer and4069 on the other while the observed globals and partial
scene anchor remain identical. Including that local poll cursor in the next
identity makes both HELLO plans incompatible (no matching receives), eventually
hitting the former15-second retirement timeout. This is not an unequal combat
ending and does not justify weakening terminal confirmation.

Profilev7 derives the next generation from the agreed terminal room/session,
profile/checkpoint, epoch, terminal sequence and target mode only. It rechecks
unchanged terminal globals and scene anchor at the pinned local reset, accepts
only paired forward local poll cursors within8 updates, and keeps each local
reset cut/ticks/thread unchanged throughout negotiation. Terminal combat frames
must still match exactly. The new pure derivation is tested for role symmetry,
changed/missing scope, overflow, stale terminal ACK and distinct target mode.
User result waiting has no retirement-observation deadline in the resume probe;
the actual reset agreement has its own10-second deadline. The retirement-only
diagnostic retains its15-second limit. All changes stay owned-localhost opt-in.
88 C++ and446 PSP regression tests pass. Local live v225 is recorded below. Risks:
round scheduling, input-generation filtering and host history ownership remain
sensitive. No serialized-state changes or game combat-data edits were made.
The partial diagnostic digest is not a complete combat-state checksum.

Owned v225 activates1F on both PCs and completes the first round handover with
terminal1690, local reset1691, two next-plan messages each and epoch3. History
is released, queues clear and both fresh coordinators activate. In round2,
peer2 completes two real corrections/eight replayed frames and two local literal
reference checks (RAM/registers/ticks/thread runtime match). The next correction
fails at native sequence710: PDP effect832 matches, but controller position422
has passed recorded421. Actual ticks38464703118 versus recorded38464686190;
root sequence709 starts with exactly matching effect831/controller421/ticks.
The first extra controller sample occurs within that one corrected update.
Peer1 subsequently loses the transport epoch as peer2 stops. No confirmations,
input history, ticks or scene clocks were fabricated to bypass this guard.
This resembles the unresolved earlier extra-sample case; the new round identity
change is not established as its cause. Both owned processes/server are stopped
with saved PID/executable checks. Original reports, uninterrupted fixture failure
and all coordinator generations are retained in relay-round-v225-preserved.json.
No match-result/rematch, long-delay or playability pass is claimed forv225.
Next: isolate changed-input CPU/event ordering at the retained admission boundary,
then repeat final-result handover/rematch and network fault tests.
Desktop capture twice showed PPSSPP home despite live game/debugger activity;
no menu action was based on those captures and that UI path was stopped.

## 2026-10-26: Timed controller sample boundary candidate

The retained controller journal already validates each replay request's scheduled
tick, sampling cycle, CPU frequency and analog mode before replaying its saved
sample. New host-only metadata exports the last successfully replayed sample's
position and scheduled tick. Begin/restart clears its validity; live sampling,
a failed history or a stale position cannot supply this evidence. No controller
data, event schedule or serialized savestate format changes.

Owned resume profilev8 preserves strict admission by default. An explicit timed
inspection can admit exactly one additional retained controller sample only when
its validated position is current, PDP effects match exactly, and its scheduled
tick lies strictly after the original CPU cut and no later than the replay cut.
Missing/overwritten marks, network-effect differences, larger sample overruns,
stale evidence and reversed clocks still reject. Original admission marks remain
unchanged. Full history catch-up and the independent literal-input replay still
must match RAM, registers, ticks and thread runtime before returning to live I/O.
The ordinary/public toggle retains strict admission; the candidate is restricted
to the owned localhost round-resume experiment until live qualification.

88 C++ and446 PSP regression tests pass, including sample timing/bounds and
negative controls. Owned v226 completes two native rounds and both mode1/mode0
handovers, with22 corrections and22 literal-reference matches on peer2. No timed
boundary exception occurs, so this is repeat-play regression coverage only,
not reproduction or proof of the extra-sample fix. All original reports are
retained and the owned pair/server stopped. A separate measured-delay fixture
v227 will force late input after automatic1F activation. Potential regressions
are incorrect admission of an unrelated sample or different HLE ordering; the
journal, bounded proof and literal reference guards remain required.

The native controller-history regression now constructs the boundary with the
actual sceCtrl journal, not a supplied valid flag: it records the CPU cut before
a scheduled sample, replays that exact sample with changed instruction overshoot,
and shows strict admission Passed while timed admission is Ready. Serialized
guest controller state still equals the original saved sample and physical live
buttons/analog remain unchanged. Begin/restart, completed replay, a fresh history
and failed history cannot reuse stale sample evidence.88 C++ and446 PSP tests
pass with these integration assertions.

Owned v227/v228 injected zero packets because the first fixture targeted sending
port1. Those fixtures remain preserved and do not count as delay tests. Route
diagnostics identify receiving PDP port2 as active fight traffic. v229 delivers
7952 packets with measured34..150ms delay, completes43 corrections/references
and both round/match cleanup paths; no timed exception occurs. v230 changes real
inputs on both peers under FIFO35/70/55/90/45ms delay.156 corrections and156
literal references pass, with both online round handovers and final mode0 cleanup.
No timed exception occurs; the later contact fixture missed the already-ended
fight and is retained as a fixture failure, not correction coverage.

Owned v231 supplies the decisive native reproduction. After automatic1F startup,
real packets are delayed, including a configured350ms FIFO hold window (actual
observed delivery measurements are retained separately). At native sequence725
on peer2, PDP effect1034 matches and controller position577 is one past576.
Original CPU tick32609130101 precedes the saved sample's validated scheduled
tick32609141180, which precedes corrected tick32609157123. GGPO and independent
literal replay both accept exactly that proven boundary and match full local RAM,
registers, ticks and thread runtime. The timed admission counters are1/1. The run
continues at least10 more corrections after observing the proof, reaches42
corrections/references total, then completes confirmed round retirement and a
new1F activation; native match-end mode0 cleanup also completes later. All raw
reports and measured delays remain preserved. No CPU/controller clock was edited,
no saved sample discarded and no network-effect mismatch ignored.

After this local qualification, the bounded check is enabled in the common
negotiated1F coordinator, including Windows and Android shared code. Startup
profile changes to scene-gated-relay-start:v3 so old algorithm peers cannot
negotiate the new behavior. The0F path retains strict admission. This fixes the
reproduced class of due-sample boundary rejection; it is not qualification of
arbitrary sample overruns, full peer-state equivalence, WAN relay, Android live
play, rematches or broad recovery. Existing public round-reset safeguards remain.

## 2026-10-26: Normally installable universal Android package

The user reports Samsung A52s/Android13+ rejecting the version1200460 APK as an
invalid package. Inspecting that exact packaged binary finds android:testOnly=true,
which prevents ordinary package-installer installation (it was an injected ABI
build intended for developer install). Its signature is valid; this manifest flag
is a concrete packaging defect, not proof that every installer rejection has the
same cause. No phone is connected for a package-manager error-code capture.

The universal normalDebug build removes android.injected.build.abi, sets
-Pandroid.injected.testOnly=false and retains the isolated rollbacktest application
ID/signing certificate, with higher version1200461. It packages armeabi-v7a,
arm64-v8a andx86_64 in one APK. The finished output is under android/build/outputs/
apk/normal/debug; injected developer builds used intermediates/apk instead, so
output metadata and the binary manifest must be checked before copying artifacts.
The universal binary has no testOnly=true, minSdk21, valid signatures,16KiB ZIP
alignment, matching update certificate and valid native ELF types for all3 ABIs.
It retains rollback profilev3/ownedv8 and1F delay. Actual phone installation/runtime
has not been performed; no Gold app or user savedata was changed.

The32-bit Android NDK exposes PAGE_SIZE as a system macro. The snapshot store's
same-named class constant was expanded to an integer and failed compilation.
Rename it to SNAPSHOT_PAGE_BYTES throughout the store/test; the4096-byte chunk,
budgets, algorithms and serialized state are unchanged. Windows88 C++ and446 PSP
regressions pass, and all3 Android native builds succeed. This is a build-only
compatibility fix with no game/network scheduling changes or new playability claim.

## 2026-10-26: Pause-menu netcode state and independent reports

The Tekken6 ad-hoc pause menu adds a notice directly below server metadata.
It displays Rollback active (1F) only after the automatic session has a negotiated
configuration and live GGPO instance. Ordinary networking/startup/fallback says
Delay-based; retired round handoff and unsafe stops have separate states. The CPU
owner publishes an atomic enum; UI reads never inspect the live session or guest
memory. Reset clears the published state. Shared Windows/Android UI code changes,
with no serialized state, input-delay, packet or game-timing changes.

Automatic reports now include processId and use tekken6-rollback-auto-PID-N.json.
Two user instances shared one memory stick and overwrote the previous auto-N.json
files, obscuring which side stopped first. Owned v233 confirms independent report
paths/IDs and automatic1F activation on both peers, continuing beyond2280 frames.
88 C++ and446 PSP regressions pass. Desktop control stopped during the visual menu
check, so layout is not yet visually qualified. These changes do not fix round
handover or establish public-relay/Android playability.

The preserved public-relay attempt from the user reaches a genuine reset fence:
slot2 firstSequence302,1089 completed/1085 confirmed, native reset sequence1391,
error Native reset reached the rollback epoch fence before queue clearing. The
process remained alive; this evidence identifies an intentional safety stop rather
than an OS process crash. Earlier shared evidence also records a transport epoch
invalidation after deleteFriendByIP; that may be secondary peer cleanup and must
not be conflated with the captured reset stop. Original reports remain preserved.

## 2026-10-26: Agreed relay round handover and repeated correction heads

The common automatic1F profile is now scene-gated-round-wire:v4 (owned probev9).
Both peers must match reset entry/return signatures as well as the existing scene
and input signatures. After the startup handshake, the default opt-in path may
retire a fully confirmed terminal, acknowledge a new input generation and execute
only the validated native reset. The HLE wire-arm operation now requires authority
from that exact CPU callback, bound inbox token, acknowledged plan/session/epoch
and retired empty history. A setting or localhost address alone is insufficient.
Mismatched earlier profiles cannot negotiate this behavior. Existing reset,
controller, I/O, history and independent machine-head checks remain enforced.

A new automatic session can inherit only a completed, acknowledged online reset's
plan, manager/role and active wire generation. It checks that new relay scope
before startup and pairs consumed scenes during the inherited warmup. This fixes
v235's next-round anchor drift (123/123 versus122/122) under relay delay without
changing initial scene scheduling against stock or incompatible peers. Shutdown
clears the pending continuation. This does not implement first-frame activation:
startup still waits its existing native warmup and future negotiated origin.

Owned v234 exposes stale admission metadata after a correct earlier replay. Its
saved replacement checkpoint at sequence2829 already contains controller3510,
PDP6344 and tick58927640590, but the older admission marker says3509 and
58927632617. The previously accepted sample was scheduled at58927633380; both
GGPO and the independent literal replay proved that exact earlier crossing. A
later restore correctly has no newly replayed sample evidence, so retaining the
old marker falsely rejects it. AdmissionRebase stages both traces for checkpoints
actually replaced during correction, compares every admission mark and updates
metadata only after the full independent RAM/register/tick/thread-runtime check.
The original root is unchanged. Missing/mismatched traces, unverified heads and
partial commits are rejected by a regression using these captured values.

Owned v236 identifies another strict rejection: controller history530 was exhausted
by the next real scheduled sample35183212680 while completing a changed final
scene near replay head619. CorrectionPending is a non-restoring/non-advancing GGPO
preflight. At a live nonterminal head it allows one actual upcoming controller
sample to be recorded before sealing the retained window, with a bounded wait.
Replay still consumes only recorded samples. Frozen terminal-drain cuts are
excluded; no input, event, clock, confirmation or acknowledgement is invented.
The preflight regression checks that repeated queries do not save/load/advance.

All88 C++ and446 PSP regressions pass. Owned v237 uses only the normal network
toggle (no round probe flags), both peers changing input and FIFO relay faults.
It passes152 corrections and152 independent references, including3 due-sample
admissions on each replay path and466 changed checkpoint-admission marks. Both
peers finish rounds at1462/1461,3767/3766 and3766/3765 completed/confirmed frames;
validated native resets authorize fresh epochs3,4,5. The first two lead to new
rollback activations; the last is mode0 match cleanup. Subsequent reports wait
without error. Recorded relay deliveries include actual12..1081ms delays; this is
measured fixture/server queueing, not proof of an arbitrary1-second WAN outage.

Timing/history/transport regression risks remain material. A retained live tail
can add a sampling interval to correction work; replay performance is not broadly
qualified. Complete peer combat-state equivalence, visible result/rematch/rejoin,
long pause/disconnect recovery, public/WAN and physical Android matches remain
unqualified. No finished playable public-relay or immediate-start release claim.
All changes are host-only; saved-state serialization, game moves and ISO are unchanged.


## Countdown activation and auxiliary relay recovery (26 October)

The actual configured public relay and the user's Public + Rooms 01-20 ISO
exposed late startup in cf1340b: both owned PCs activated at native sequence301,
while combat phase4 began at169 (132 updates, about2.2 seconds, late). The new
common profile `ULUS10466:countdown-round-wire:v5` negotiates from the first
native input cut with an explicitly matched60-update lead. Bounded research
retains its120-update warmup and180-update lead. T6SO version2 binds the lead;
legacy offers and unequal leads cannot authorize a shared start. The neutral
input, measured scene and both-peer readiness checks remain mandatory.

Public trials v240 and v241 activated at60 and61 respectively, before phase4
at169. v241 completed four real corrections and independent local references.
Neither is an uninterrupted-match pass: v240 requested offline queue cleanup at
244 during combat; v241 lost its auxiliary relay TCP socket after1748 completed
frames. The latter log records WSAECONNRESET10054 on that separate connection,
followed by a controlled stop and the other peer's transport invalidation. These
are distinct failure paths; they do not establish an operating-system crash.
Trial v242 never activated and ended during setup, so it supplies no rollback
or correction qualification.

The auxiliary host-control channel can now reconnect without replacing native
PDP sockets, the opponent, room, epoch, nonce or GGPO history. A background task
performs the potentially blocking library connection attempt; unavailable data
remains empty/would-block. Failed attempts back off500ms within a10-second
recovery deadline. The old endpoint is destroyed before a replacement is used;
late task results own their handles and are released on shutdown. A configured
channel cannot be rebound while disconnected. Lost native transport, invalid
scope, mismatched state and reset fences retain their existing failure paths.
The socket regression closes just this auxiliary connection, verifies the same
MAC/port on reconnection, rejects a stale-room packet and continues the existing
agreement, while native queued-data and checkpoint tests still pass.

Automatic sessions now write the large periodic diagnostic report every120
frames rather than30; startup, transitions and errors still report immediately.
Input sampling, snapshots, correction/reference validation and game timing are
unchanged. Public v241 capture-stage measurements show page storage and memory
serialization as additional material costs; reducing report traffic alone is
not a demonstrated cure for capture or replay slowdown. Reset-fence reports now
include bounded register/stack evidence before the guarded stop.

Risks include asynchronous relay-library lifetime/locking on shutdown, public
connection churn, differing device speeds during countdown and capture latency.
No serialized state or HLE function-table layout changes. ISO/game logic is
unchanged. Public v243 with the recovery/report changes is the next live check;
no finished public PC/Android release or universal no-crash claim is made here.


### Public full-match checkpoint v245

Normal automatic play now retains per-packet native wire tracing only for an
explicit bounded core probe. Routine active reports retain128 startup trace rows;
the full bounded ring is still available on failure. These host diagnostics do
not change native network packets, input sampling, checkpoint capture or replay.
All88 C++ and446 PSP tests pass with these reductions.

Owned public-relay trial v245 completed a two-round match without a guarded stop
or emulator crash. Both PCs activated at60 before combat169, confirmed terminal
1333/1332, reset into a new round and activated at60 again before its combat350.
The final round retired at1778/1777 with terminal phase7 and mode0 cleanup;
subsequent sessions waited without error. The peers completed118 and127 actual
corrections (245 total), matching245 independent local references, with774
checkpoint admission rebases. Controls changed on both peers, no server delay
fixture was used, and this run used no CPU stepping/screenshots. Evidence is in
`work/public-relay-v245-completed/result.json` and the preserved per-process
reports/logs. This is one successful match on the configured external relay,
not broad public-service, rematch or Android qualification.

Trial v243 was interrupted by a debugger screenshot inspection; its long pause
and later transport loss cannot establish uninterrupted-match behavior. Trial
v244 instead rejected initial scene anchors60/60 versus61/61 at the same input60.
The latter identifies a pending consumed-scene race before startup; it remains
an intermittent failure to fix without ignoring scene checks or advancing a
fabricated scene. Snapshot capture still averages roughly8.5..9.2ms per peer in
v245, and correction/reference replay can visibly pause; no general lag-free
claim follows from reducing diagnostic overhead.


### Consumed-scene startup and synchronization readiness

The initial origin observer now lets the already consumed native pair finish its
scene before holding the shared start. Observation is passive before matching
peer offers; invalid ordering rejects startup rather than synthesizing a scene.
Trials v246 and v247 exercised that completion and activated before combat.

Trial v247 then stopped through the native synchronization error path. Its
bounded scene diagnostic captured counter +0x39C at 302 and error flag +0x3A8 at 1;
the native monitor treats 301 polls of missing cached readiness as a timeout.
The cached flag describes the NEXT input pair, whereas a previously consumed
GGPO pair can already own a pending simulation update. A newly signature-pinned
monitor cut now uses the same consumed-scene identity as the existing scene
readiness cut, and changes only that caller's result while its real admitted
ticket exists. The input cache, producer/consumer positions, confirmation
history and unowned waits are unchanged. The exact manager, online mode, local
slot, next paired sequence and boolean return are checked. No ticket or a real
stalled connection retains native waiting/error handling.

The common profile is `ULUS10466:scene-ready-countdown-round-wire:v8`, with
owned-round domain v13. Its hash also binds the monitor instructions. The owned
execution-cut capacity grows from 10 to 11 for the additional monitor while
retaining both reset barriers; the existing maximum-capacity and over-capacity
execution tests exercise the new limit. Relay prediction waits additionally use
the non-consuming host PDP peek and the existing bounded poll pacer. A real
relay fixture verifies repeated peeks preserve queued payload and guest state.
All 88 C++ and 446 PSP software regressions pass.

Trial v248 caught the original ten-cut capacity limit before consuming a GGPO
frame; it is not match evidence. With the capacity fix, v249 activated both
peers at 60 before combat 169, completed the first KO at frame 1161 with confirmed frame 1160 and rearmed both
for Round 2. The new monitor admitted owned scenes and avoided the earlier false
timeout. Round 2 later failed independent correction/reference verification:
registers, ticks and thread runtime matched, but three RAM float words differed
(0x08BFDED4,0x08DD1714,0x08DD1784). The comparison remains strict and stopped the
run; those addresses are not excluded or patched. Peer1 subsequently lost the
native inbox binding. The stored trial has 137 corrections and 136 matching
references across both rounds. Trial v250 is a log-only writer diagnostic,
not uninterrupted-play or performance qualification.

Snapshot and double-replay work remain expensive under host load; v249 has
visible correction pauses. The v245 completed-match binary is preserved
separately. No new general playable/no-crash claim or matching Android runtime
qualification follows from this checkpoint.

### Rejected GPU-boundary experiment v253

The independent literal replay was experimentally given the pending-drawing
flush performed by checkpoint commits. Windows built successfully, and all
88 C++ and 446 PSP tests passed. Two owned PC instances connected through the
configured external relay, activated at input 60 before combat 169, and completed
the first KO/rearm at continuous frame 1278. Round 2 still stopped: 134 corrections
and 133 matching references in total. Node2 failed at continuous frame 607;
registers and ticks matched, but one RAM word at 0x08DD1784 differed by one
floating-point representable step. Node1 subsequently lost its inbox binding.
Evidence: work/relay-correction-v253-stress.json and public-relay-v253-timing.

The extra flush did not fix the defect and was removed. Neither RAM masking nor
relaxed comparisons are justified. The next investigation must compare the
intermediate timing reads and floating-point execution that write this value.
Node2 checkpoint capture averaged about 13.4 ms; correction and reference replay
reached about 500 ms and 464 ms respectively. Long pauses remain unresolved.
The temporary v9/v14 experimental binary is not a release or Android match.

### Read-independent clock conversion

The v254 log-only writer trace identifies 0x088C0224 as the writer of
0x08DD1784: it maintains a running timing-sample sum. This diagnostic run completed
a match with 214 matching references, but the logging breakpoints alter JIT
block boundaries and are not clean-play qualification.

A separate reproducible CoreTiming defect was found: GetGlobalTimeUs rebased its
origin on the first read after UINT_MAX ticks, truncating the fractional
microsecond. A later read at the same ticks could consequently depend on which
intermediate reads had occurred. RollbackClockReadIndependence fails on the old
code at the next microsecond boundary. Conversion now splits quotient/remainder
before multiplying, retaining the existing clock-change origin and serialized
layout without mutating the origin on reads. The test also checks a tick span
beyond the old signed multiplication's safe range. All 89 C++ tests and 446 PSP
software regressions pass. This is a shared timing change; broad game and Android
runtime compatibility still require qualification.

The common profile is ULUS10466:stable-clock-countdown-round-wire:v9, with owned
round domain v14, so this build cannot negotiate with the older clock semantics.
Trial v255 never reached combat (empty native peer lists despite relay control
connections) and is not rollback evidence. Menu screenshots were taken only
after its activation check failed. A clean v256 retry is pending. The clock
regression is proven; attribution of the full live mismatch remains pending.

### Current Windows/Android relay test package 1200463

Source a1ab853 completed clean external-relay match v256: activation at 60 before
combat 169, two rounds, both KOs, final cleanup, and 176/176 correction/reference
checks. Two local PC instances were used, not separate physical PCs. Follow-up
v257 failed native matchmaking before rollback; v258 was restarted at the user's
request after disconnection. Fresh v259 completed three rounds, both next-round
restarts, final cleanup, and 348/348 correction/reference checks. No active-fight
screenshots or instruction tracing were used in v256 or v259. The subsequent
automated rematch-menu choice did not produce another activation within its
120-second deadline; the user took over manual rematch selection. No rematch pass
is claimed. The owned v259 clients remain open for that manual test.

Both universal Android 1200463 and the current Windows package contain a1ab853,
common profile stable-clock-countdown-round-wire:v9 and owned domain v14. Android
ABIs armeabi-v7a, arm64-v8a and x86_64 all passed ELF/source/profile checks; signing
certificate matches the previous test APK, ZIP CRC and 16 KiB alignment passed,
and testOnly is false. No Android was detected, so installation/runtime and
PC-Android relay qualification are pending. An incremental Android build was
needed to refresh generated revision metadata; the final APK verifies correctly.

User artifacts:
C:/TEKKEN MOD MAKER/PPSSPP-Rollback-RelayClock-1200463.apk
C:/TEKKEN MOD MAKER/PPSSPP-Rollback-RelayClock-1200463-Windows.zip
APK SHA256 26feede5e5d1ba0f6187a869cc9281b45c076f0cfe9805ee008ce8b101cef281.
Windows executable SHA256 66b432ee7d0e6e5b544686cb7c018b2c1d4d77a99038d10d540cbe99b49300d6.

The packages remain experimental. Replay pauses are material; v256 captures
average about 9-10 ms per peer and correction replay reached about 200 ms.
Long-pause/disconnect recovery and physical phone tests remain unqualified.
Raw peer fighter-state offsets 248,414,8E4,8E8 still differ without masking;
32 confirmed samples per round in v256 match all wire input pairs and the named
moveCounter/movePointer/fighterClock fields. This is not full-state equivalence.

### Replay storage profiling and zero-page experiment

Live manual-rematch reports v259 were captured read-only in
work/relay-v259-manual-rematch-profiling.json. They show new active rounds after
the earlier completed match, with one matched correction on node2 in the sampled
manual sequence. That supports reactivation after manual menu input, not a
complete rematch/recovery qualification. Capture stage costs are dominated by
page_store (about 4.4-6.2 ms) and memory serialization (about 2.6-3.8 ms).

Simple free-page pooling showed only modest synthetic gains. A separate-storage
contiguous slab experiment regressed and was discarded. Verified immutable full
zero-page sharing instead reduced the low-change 32 MiB benchmark's page-store
capture cost from 3.84-4.06 ms to 2.69-2.91 ms. Heavier change cases improved less.
The temporary benchmark compiled both old and new implementations into one
UnitTest process, alternated execution order, and verified restored bytes.
Evidence: work/replay-zero-benchmark.log. Its temporary benchmark source was
removed. Shared-zero retirement/budget/restoration tests remain in UnitTest.
All 89 C++ and 446 PSP software tests pass. No live pause reduction or Android
speed claim follows from the synthetic benchmark alone.

### Android 1200463 slowdown and activation investigation

The user's Samsung A52s (SM-A528B) is connected through authorized USB debugging.
Installed APK 1200463 contains a1ab853. Its ARM64 compile_commands show Debug with
no optimization flag; the whole game can therefore slow down before rollback
activates. This was a packaging mistake. The optimized replacement uses the
normalOptimized variant and will verify actual -O2/-DNDEBUG compile commands,
not infer performance from the APK name. Speed recovery still needs measurement.

Reports retained on the phone from process747 reject registration with 'Could
not acquire the internal execution cut', before offers or captures. The new
current process7997 is at the app menu with no game loaded, so those old reports
must not be presented as current live-fight evidence. A separate proven defect
was found in process-lifetime CPU ownership: Android may replace NativeFrame's
thread, but call_once retained the original thread ID forever. CoreCPUOwnerHandover
fails before the fix. A host-only atomic/thread-local epoch now follows the
serialized owner and revokes the retired owner's direct task path. All 90 C++
and 446 PSP tests pass. This is shared core threading code, requiring Android
lifecycle and live relay verification; it does not change the savestate format.


## 2026-10-28: Trace next-round native ingress before cleanup

The physical APK 1200475 / Windows relay rerun reproduced Android 40–45 FPS
and PC 40–50 FPS during Android input changes. Both endpoints activated 1F
rollback for the first round. It retired after 1266 frames with PC 45 correction
and independent-reference checks passing; Android performed no corrections.
This does not qualify sustained performance or multi-round stability.

In the next generation, PC remained at input sequence 0 with round-wire
`[epoch=2, sent=4, received=0, discarded=0]`, no route observations, and no
startup offers. Android received those four packets, reached sequence 6, and
sent 85 startup offers. Both eventually reported an invalid continuation
manager/generation. PC declined into native fallback; Android had already
held warmup scene work and required a safety stop. Both app processes survived.
The initiating receive failure is unresolved; the later invalid manager may be
native timeout cleanup. No transport/polling cause is asserted from these counts.

The diagnostic build records selected-socket stat/receive/peek/unwrap decisions
in host-only counters, reset for each armed wire epoch. The report includes the
last raw transport statuses and capacities, without per-poll logging, allocation,
or clock reads. It also records agreement/reset milestones and snapshots the
continuation identity before `Fail()` can take the early decline path. UTC clocks
on different devices may differ; release ordering needs clock alignment.
All packet validation, input delay, state checks, and stop decisions are unchanged.

Evidence is retained in the task workspace under
`work/activation-crash-20261027/hybrid-1200475-rerun-v277/`.
A persistent second copy worker benchmark produced about 8.0–8.6 ms versus
7.9–8.4 ms serial on the phone, with exact final restoration. The parallel
prototype remains outside application code.


## 2026-10-28: Reduce checkpoint cost and pace confirmed-input waits

APK 1200476 completed a three-round physical PC–Android relay match with
142 PC correction/reference checks (55 + 39 + 48). The user still reported
Android 45–50 FPS and PC drops during Android input changes. Rematch then
fell to 7–13 FPS and stopped. PC first logged journal status 2 (Full) at
position 19469, frame 638, with no corrections. Transport retirement began
106 ms afterward; it is downstream cleanup, not the initiating failure.
The selected receiver successfully unwrapped 1972 packets with no transport,
scope, decode, or capacity rejection. This run does not reproduce the prior
missing-ingress failure.

The confirmed-input wait could have both native ring flags present, while
PaceNativeWait refused a host yield in that case. The GGPO Waiting caller now
permits pacing with both flags present. The native-budget caller retains its
original rule. Same-PC/no-guest-time yielding, real-data wake, backlog flushing,
quiescence checks, and the 10 ms retry policy remain intact. No journal limit
was increased. Live rematch qualification is pending.

Automatic verified 64-bit sessions can use complete owned flat snapshots.
Serialization still writes every byte with JIT/replacement patches stripped;
flat snapshots never consume deferred page proofs. Ownership transfers only
after ID/count/capacity preflight. GGPO release makes one buffer recyclable,
preserving its size so reuse does not clear the full buffer again. Generic
snapshot users retain the existing paged policy. Continuous flat storage has
12 retained slots and a 512 MiB retained-capacity limit; caller scratch,
recovery head, audio/runtime clones and one spare are additional allocations.
A 40 MiB initial reserve avoids geometric buffer growth for PSP32 snapshots.
Reports expose storage policy, retained size/capacity, spare and scratch sizes.
RAM/register/runtime checks and independent reference replay remain unchanged.

The actual owned-store phone benchmark restored every final byte exactly.
Steady measurements were about 5.4–5.6 ms versus 7.8 ms paged; the first raw
repeat was 7.5 ms. This is a snapshot benchmark, not measured in-game FPS.
The new tests exercise ownership, rejected-capture atomicity, capacity budgets,
release/discard accounting, buffer reuse, and 250 capture/reuse cycles against
full retained-state oracles.

A background graph rebuild overlapped earlier PC tests and used about 5 GiB
of private host memory. It was stopped before the next live performance run;
previous PC FPS results include that resource-pressure confound. The physical
Android snapshot measurements remain separate evidence.


## 2026-10-28: Physical flat-store result and two-frame checkpoint candidate

APK 1200477 completed the reported match and rematch without the earlier
7–13 FPS collapse or stop. The confirmed-input wait pacing change remains.
The performance target was not met: the user reported 40–50 FPS, and distinct
native-report frame/timestamp pairs measured about 46 updates per second.
Phone snapshot capture still averaged about 10.5 ms, with ten retained raw
buffers consuming 400 MiB of capacity. Automatic sessions therefore return
to the paged store with the existing 16-slot, 128 MiB limit. The optional
owned-flat provider and its byte-exact tests remain available.

The next candidate saves physical GGPO checkpoints every two frames only in
automatic verified sessions. Inputs and simulation still run every frame;
local input delay stays 1F and prediction stays bounded at eight frames.
Research and terminal probes retain one checkpoint per frame. An odd rollback
target must load its exact preceding even checkpoint and replay that extra
frame, for at most nine replay updates. Empty, future or missing aligned roots
remain rejected. The returned live native queue still has the eight-frame lag
limit. The nine-frame replay allowance is explicit and limited to sparse
checkpoint sessions; full reference RAM/register/runtime validation remains.

A replacement checkpoint also owns later admission marks without a physical
snapshot. Rebase validation covers that entire suffix before publishing any
mark, retains the prefix before the first replacement snapshot, and requires
matching replay/reference marks and a verified machine head. The negotiated
profile is version 12 so older automatic builds cannot join this candidate.
This changes host checkpoint scheduling, not PSP game frame timing or inputs.
Windows and optimized arm64 Android builds succeeded. All 92 C++ tests and
446 PSP tests pass. APK 1200478 is signature-verified and installed. Physical
performance qualification is pending.

Evidence: work/activation-crash-20261027/hybrid-1200477-rerun-v279/ and
work/activation-crash-20261027/owned-flat-build-verification.json.


### Physical APK 1200478 relay qualification

The same physical PC–Samsung A52s relay pair completed a match and rematch
without restarting. The user reported near 60 FPS on Android and PC during
movement and attacks, and confirmed that both could return to Room 20 and
still see each other. Four native round retire/rearm records contain no
error or stop: PC passed four correction/reference comparisons and Android
passed one. Both report paged storage, checkpoint interval 2, and 1F delay.

Distinct report frame/mtime pairs measured PC round means of about 59.2,
56.0, 59.7 and 59.8 updates/sec; Android measured 59.3, 56.3, 59.9 and 60.0.
These means include transient stalls; the run does not demonstrate a constant
60 FPS in every interval. Retained paged storage was roughly 32–34 MiB,
instead of the preceding raw-store trial's 400 MiB retained capacity.
The graph refresh and all build work were stopped before the fight capture.

This is a successful short physical relay check on one pair, not general
qualification for other phones, long sessions, delayed/lost packets or
relay reconnect recovery. Nine-update aligned-root replay has unit coverage;
this run's longest observed correction was five replay updates.
Evidence: work/activation-crash-20261027/hybrid-1200478-rerun-v280/.


## 2026-10-29: Android pair failure report and correction-load investigation

The user reports that friends using APK 1200478 and the same ISO on two
midrange Android phones over a long-distance connection see 40–45 FPS after
activation, 13–39 FPS while both players move, followed by a stop described as
a crash. The exact models, whether either process exits, and device reports
are not yet available. This is a regression report against broader Android
qualification; the previous short PC–A52s pass does not cover this setup.

An owned Windows pair using the exact packaged 1200478 native code and TEST50
completed 74 correction/reference checks with no reported stop during injected
bidirectional native PDP delay. The fixture requests a FIFO cycle of 35–90 ms
one-way and one queued burst; sampled actual deliveries ranged 37–99 ms. No
packet loss was injected. One inspection paused the clients before injection;
there were no debugger pauses during the injected workload. A second longer
attempt did not activate within its timeout and is not counted as a pass.

At the 74-check endpoint, mean correction time was about 94 and 99 ms for the
two peers, followed by mean reference time of about 82 and 83 ms. These spans
include their nested capture/restore/fingerprint work and must not be added
again to the nested timing totals. Frequent corrections therefore carry a
substantial host-work cost even on PC, a plausible explanation for the phone
slowdown. This does not establish the cause of the reported Android stop.
No new APK or production behavior change has been made from this evidence.
Physical Android-to-Android reproduction and crash/guard reports are pending.

Evidence: work/activation-crash-20261029/android-pair-stress-preliminary.json,
work/relay-correction-v281-stress.json and the retained owned-delay-node logs.


## 2026-10-29: Retain one materialized replay root

The physical 1200478 attack-drop capture reproduced substantial correction
hitches: one Android correction took229ms followed by176ms of verification.
A later stop records transport retirement (deleteFriendByIP on Android and
relay control failure on PC), not proof of an Android process crash. These
are separate performance and connection-recovery investigations.

The next candidate retains one materialized root byte vector across the GGPO
correction and its independent verification replay. Previously the second
pass reconstructed the same full snapshot from pages into mutable capture
scratch. The root now has separate storage; subsequent replay captures cannot
overwrite it. Restart still requires the ID in the retained frame map and
still restores controller, network, runtime and audio marks. A different root
is materialized normally. End and recovery release the vector. Both replay
passes and the complete comparison remain; input delay and checkpoint cadence
are unchanged. The root vector adds one serialized snapshot of memory, about
36–38MiB for the verified PSP32 profile, outside the paged-store budget.

Windows builds and all92 C++ /446 PSP regression tests pass. Native live
correction comparison and FPS measurements remain pending. This candidate
only removes duplicate root materialization; it is not a claimed fix for all
31FPS dips or relay disconnects. Candidate artifacts are isolated from1200478.


## 2026-10-29: Confirmed live-disconnect handoff to Tekken

Automatic1F sessions previously forced Core_Stop after any failure, including
an ordinary confirmed peer retirement with no active restored replay or shadow
transaction. The native error-handler handoff had been limited to non-delayed
research sessions. The candidate now permits automatic sessions to close live
history and return control to Tekken for explicitly classified transport
failures with a confirmed retired opponent, or a verified native offline cut.
It still rejects active replay, reference replay and shadow transactions.
The consumed-scene ticket is host bookkeeping after input shadow completion;
the native game may finish that scene while unwinding its own network error.

Cleanup still must close PDP/controller history, release checkpoints/inbox,
free the owned arena and remove hooks. A caller outside the stopped CPU cut
defers cleanup until that cut. Retirement invalidates the transport epoch
before its worker finishes changing the peer list, so a bounded2s host-only
wait permits that publication without admitting another guest update at the
owned boundary. Unconfirmed retirement after that bound retains the stop.
The native-abort poll now precedes failed relay startup/readiness sends.
Subsequent automatic rearm remains tied to the native offline transition.

Windows and arm64 APK1200480 builds succeed; all92 C++ and446 PSP tests pass.
The first isolated forced-disconnect attempt still stopped because of the
extra scene-ticket restriction; that failed evidence remains in v283. The
v284 rerun killed only the non-server opponent during an active1F fight. The
survivor reported native-aborting then native-aborted, with no replay,
reference or shadow active and a scene ticket still pending. It showed the
native network-error dialog; confirming it returned to Battle Lobby, with
PPSSPP still executing and Ad Hoc control connected. Screenshots and complete
reports are retained. The observer initially missed the fast generation
rearm; its raw false-negative result is retained alongside the corrected
report-and-screen validation, not overwritten.

This is one owned Windows-pair, no-correction-at-disconnect check. Android
runtime recovery, a disconnect during active replay/shadow, and new-match
rejoin are not qualified by this run. The2s retirement-publication wait was
not needed in the successful run and remains unexercised there. FPS dips are
not fixed: APK1200479 still reached39FPS during attacks,60FPS idle, and later
7FPS was reported. Phone thermal status3 was also recorded separately; the
recorded final frame reports were stale, so that does not establish the cause
of the7FPS episode. No game moves, damage, frame timing, input delay, serialized
state format or network protocol changed.

Evidence: work/activation-crash-20261029/disconnect-native-v284/validated-result.json
and disconnect-recovery-build-verification.json. Windows packaging includes
assets; APK signatures and final native diagnostic strings were verified.
