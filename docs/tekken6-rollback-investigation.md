# Tekken 6 rollback investigation

Status: Windows x64 and Android ARM64 research builds pass. Bounded offline checkpoint history and the network statistics display are implemented; online rollback and its live metrics integration remain unfinished. See [October 15 validation](rollback-oct15-validation.md).

Baseline: upstream hrydgard/ppsspp commit 3c6c7f548b1582956478779952e424e2e3ed8ddd, local branch tekken6-rollback-research. User selected the V5 ISO as the game baseline after reporting V6 did not work. Stage expansion repair is deferred to this new request.

## Confirmed source findings

- Core/SaveState.cpp: SaveToRam and LoadFromRam use SaveStart serialization. Saving waits for utility I/O, SAS mixing and asynchronous I/O, flushes GPU drawing, and temporarily removes JIT memory replacements. Per-frame cost needs measurement; these calls are not a verified rollback API.
- Core/HLE/sceNetAdhoc.cpp: __NetAdhocDoState on MODE_READ clears event queues and socket requests, clears send targets, deletes Ad Hoc sockets and discards matching events. Ordinary save-state restoration cannot be dropped into an online match unchanged.
- The Ad Hoc implementation uses host sockets and wall-clock timestamps. Restoring PSP RAM does not restore external packet arrival history or retract packets already sent.
- Core/Replay.h and Core/HLE/sceCtrl.cpp provide controller replay at emulated-time latch points. Their replay event enum covers controller and filesystem events, not an Ad Hoc packet timeline.
- Core/SaveStateRewind.cpp wraps the same save-state system with compression and thread synchronization. Existing rewind is not evidence of online rollback support.
- The PSP controller API supplies local console input. Feeding a remote controller into that API alone does not supply Tekken 6's network opponent input. A game-specific adapter or deterministic virtual Ad Hoc layer must be established.

## Implementation sequence and acceptance gates

1. Build unchanged Windows and Android targets and run the existing suites. Record toolchain versions and commit. No networking modifications until the baseline is reproducible.
2. Add an opt-in offline determinism experiment using the existing replay facilities: restore an initial state, replay identical inputs, compare gameplay state at identical emulated boundaries. Exclude changing serialization bookkeeping from hashes. Repeat on x64 and Android arm64. A pass on one device is not a cross-device pass.
3. Identify the fight-frame boundary and map the multiplayer input packet protocol for ULUS10466/V5. Record local and remote input frame numbers and round transitions. Do not predict arbitrary Ad Hoc bytes.
4. Design a rollback snapshot path that separates rewindable emulated network state from live host transport. Capture deterministic receive delivery, suppress duplicate outbound effects during replay, and address audio/GPU/I/O side effects. Merely skipping deleteAllAdhocSockets is not sufficient.
5. Implement bounded input and snapshot histories, prediction, late-input correction, replay without presentation, and a session handshake for matching executable/profile/build/settings. Keep the feature disabled by default and reject unsupported sessions.
6. Test delay, jitter, reordering, duplication, packet loss, too-old inputs, reconnect, round transitions, rematches and lobby returns. Measure frame time and memory on Android before enabling larger rollback windows.

The public lobby and Rooms 01-20 remain in the V5 ISO. Transport/session work must preserve those entry and exit flows. Existing unmodified PPSSPP peers cannot be assumed compatible with a new rollback protocol.

## Build setup

The cloned Android project requests compileSdk 37, NDK 29.0.14206865, Android Gradle Plugin 9.4.1 and Gradle 9.7.1. Resolve and build these declared versions before changing them. The Windows solution is Windows/PPSSPP.sln; use MSBuild per AGENTS.md.

Windows C++ tools were subsequently installed by the user. MSBuild x64 Debug builds of UnitTest, PPSSPPHeadless and PPSSPPWindows completed with a command-local `_CL_=/Z7` override to avoid the PDB-manager failure in this environment. `git-version.cmake` generated the missing version source. The output app is a baseline build, not rollback-enabled.

Unit tests: 60 passed and 2 failed when launched from the repository; the two filesystem tests (ZipSlip and TextureReplacer) both passed when rerun from the writable parent workspace. The PSP autotest suite completed: 446 passed, 0 failed, 0 missing (test.py -g --graphics=software). Log: ../work/rollback-pspautotests.log.

Android: Java/SDK/NDK/CMake are installed. The daemon JVM criteria were adjusted locally to the installed Microsoft Java 21 because the upstream JetBrains download URL returned HTTP 400. Explicit local debug version properties avoid versionCode=0 in the shallow checkout. Gradle then stopped because protoc 3.25.3 could not execute (Windows error 623, Illegal System DLL Relocation), including a direct --version attempt. This restricted-session attempt did not build an APK. The subsequent user-run build succeeded; its ARM64 APK was verified and copied to outputs/PPSSPP-Android-ARM64-BASELINE-NO-ROLLBACK.apk. Device execution remains untested. Original JVM criteria are backed up at ../work/gradle-daemon-jvm.original.properties.

## Additional requested features

The user requested a top-center horizontal status line for both players and rollback frames, then ISO Find Match / Ranked Match integrated with rollback and relay.

- Display real session metrics only. Unknown ping must be unavailable, not zero. A peer round-trip time is one path measurement; do not fabricate distinct one-way P1/P2 delays. If both sides are shown, each must be labeled as that peer's measured/reported RTT, with freshness handling. Relay RTT and peer RTT are different measurements.
- Show the actual number of simulation frames replayed during a correction. Distinguish prediction depth, configured rollback limit, and correction count. They are not interchangeable statistics.
- The emulator overlay should live in shared UI code for Windows/Android and remain absent outside an enabled compatible session. Do not draw pretend metrics before a session implementation exists.
- Find Match needs a versioned service contract: build/profile/ISO compatibility, queue entry/cancel, pair assignment, session token, relay endpoint, disconnect and timeout handling.
- Ranked play additionally requires player identity, rating persistence and authoritative result handling. Client-reported results are not inherently trustworthy. A relay alone does not provide a ranked ladder.
- An ISO menu bridge needs a deliberately implemented communication channel to the modified emulator. Merely replacing Battle Lobby text would not implement matchmaking. Preserve public lobby and Rooms 01-20 and reject unsupported clients cleanly.
- No server deployment, accounts, credentials, or hosting costs have been authorized. Implement local test services first; confirm a real deployment target before publishing anything.

## October 8 scope and offline experiment

Order requested: rollback and online features first, multiplayer stage loading repairs afterward. V5 remains the ISO baseline; preserve public BTLLOBBY and Rooms 01-20.

Ranked UI: add a Tekken 7-style progress bar within the current rank. Promotion Match means the next validated win can reach the next rank threshold; Demotion Match means the next validated loss can cross the lower threshold. Compute these from versioned rating rules and a server-issued match/rating snapshot, not lifetime win percentage or the existing Ghost Battle rank. Unknown/stale rating data must not display a fabricated meter. No claim of using Tekken 7's exact proprietary rating formula. The ladder, identities, disconnect policy and validated results are still unimplemented.

Offline diagnostic scripts are in ../work/capture-offline-repeatability.ps1 and ../work/run-offline-repeatability.ps1. They use separate headless instances, a copied Practice state and isolated memory sticks with WLAN/cheats disabled. Inputs are issued at stopped emulated-time boundaries. Sampled hashes cover 24 MiB of user RAM with JIT replacements disabled for the reads, plus CPU time/PC. This is a preliminary repeatability check: it does not establish authoritative state coverage, recorded-controller replay, online safety, per-frame rollback cost or Android parity. Any divergence must be investigated, not hidden with arbitrary exclusions.

## In-process checkpoint prototype

Later October 8 validation: a direct live ring read captured 40 non-neutral remote records among 299 retained inputs during relay multiplayer (local slot 1 neutral, remote slot 2 non-neutral). The manager was identical before/after the non-atomic reads. The neutral-only trace limitation is therefore superseded for retained-input mapping, although a raw live serializer body has not been captured.

Controlled offline invocation of the game's real encoder/decoder passed batches 0/1/2/8, and its remote insertion function passed duplicate, wrap, out-of-order and local-slot rejection checks. The captured input sequence also passed eight delay/reordering scenarios in both a Python reference and the actual C++ `RollbackInputHistory` component. These exercise input bookkeeping, not live game-state rollback. See `../outputs/rollback-live-input-validation.md` for evidence. The next major blocker is network-safe state restoration; ordinary Ad Hoc savestate restoration destroys sockets and pending operations.

Latest research update (October 8): `Core/RollbackInputHistory.h` adds bounded input bookkeeping with earliest-mismatch detection, immutable confirmations, duplicate/conflict handling and rewind/discard checks. It is single-owner-thread code and has no live integration. All 63 C++ tests passed, including the new history test. Existing Release headless PSP regression coverage passed 446/446 tests; the new header is not used by that runtime.

An offline three-pass Practice test now demonstrates deliberately wrong local input diverging at samples 4–12, followed by checkpoint restoration and correct replay matching all 13 reference samples. It uses ordinary full savestates with WLAN disabled. This is not network-safe restoration or online rollback. The final duration includes the last input release because the generic replay stream falls back to current controller input when exhausted.

The live remote-input path is statically mapped through `089C4548 -> 089B86E0`; the normalized record is 76 bytes and the type-5 serializer body contains 24 bytes per input plus an eight-byte batch header. The two-minute trace captured 29,172 remote insertion calls, all with neutral records, so Android button correlation and real-body decoder validation remain unresolved. All trace breakpoints were removed. See `../outputs/rollback-correction-and-history-result.md` and `../outputs/tekken6-online-input-map.md` for evidence and limitations.

An experimental `replay.checkpoint` debugger command is implemented in ReplaySubscriber.cpp. It keeps one in-memory checkpoint per debugger connection and reports serialized bytes plus capture/restore wall time. The command requires stopped headless emulation with WLAN and hardcore mode disabled. Restore explicitly aborts replay cursor state; the caller resubmits the recorded segment. It is deliberately an offline diagnostic using ordinary SaveToRam/LoadFromRam, not a network-safe rollback path.

Validation with work/run-checkpoint-replay.ps1 passed all six sampled boundaries over five seconds after an in-process restore. The checkpoint was 35,899,169 bytes; one debug run measured capture 12.31 ms and restore 478.34 ms (not an optimized benchmark). Headless appended config is now applied correctly. Windows build, 62 C++ tests and 446 PSP tests passed; missing appended config fails explicitly. Android and online behavior are untested. The same process records a five-second segment, restores the checkpoint and replays it. Existing Windows unit and PSP regression suites passed. No changes to the V5 ISO, live Ad Hoc behavior, matchmaking or rank display are included in this prototype.

## October 9 network effect journal

`Core/RollbackEffectJournal.h` adds bounded recording and replay of external-operation results, with explicit completion, request mismatch rejection, capacity limits, and journal/generation-bound positions. It is not connected to HLE or live matches. A real localhost UDP test verified no duplicate sends, no consumption of newly queued input during replay, recorded WOULD_BLOCK results, and usable sockets afterward. See `../outputs/rollback-network-restoration.md` and `../work/effect-journal-udp-result.log`.

Ordinary Ad Hoc restoration also deletes pending requests and matching events; preserving sockets alone cannot recover restored kernel waits. Any online integration must coordinate logical socket state, wait callbacks, effect history and live transport lifetime. Changed predicted outgoing packets require an explicit protocol strategy. The offline WLAN guard remains enabled.

## October 15 checkpoint history and statistics

The new offline history retains nine independently restorable states with bounded
page sharing. Full 24 MiB user-RAM comparisons passed for all nine restores and
eight corrected updates after restoring supplemental native ATRAC decoder history.
This resolves the decoded-audio-buffer mismatch without masking memory, but does
not make restoration network-safe or meet a real-time performance budget.

Windows and Android ARM64 builds succeeded; 67 C++ tests and 446 PSP regressions
passed. The shared top-center PING / DELAY / ROLLBACK line and per-game setting use
validated host telemetry. The online session is not integrated, so production
multiplayer does not activate this display yet. Relay code and the V5 ISO remain
unchanged. See [validation and remaining gates](rollback-oct15-validation.md) and
the [measurement integration contract](rollback-network-overlay.md).

## Direct PDP request checkpoint component

The next restricted component converts pending PDP requests to guest addresses,
rebinds them to the current RAM map, preserves timeout duration, and restores logical
socket/request fields while retaining native sockets. It rejects changed socket
generations and mismatched or unrepresented kernel waits. Tests caught and fixed
a stale wait-ID case by checking actual waiting status as well as the ID.

Windows and Android ARM64 builds passed; all 68 C++ tests and 446 PSP regressions
passed. A local UDP packet remained queued across logical restore, and a closed/
recreated socket rejected the old checkpoint. Pending receive/send metadata was
tested with real kernel wait state. Full restore/callback execution is still untested.

This API is not integrated with savestates or gameplay and rejects active controllers,
relay and PTP. Online rollback and live HUD measurements remain unfinished. See
[component contract, evidence and remaining work](rollback-pdp-checkpoints.md).

## Relay PDP checkpoint extension

The private logical PDP checkpoint now accepts idle relay connections while the
controller and matching system remain inactive. It retains the relay client's ring
and native TCP queue, validates handle/descriptor lifetime, and invalidates old
checkpoints on relay recovery, retirement and initialization. Relay-created socket
records are now initialized consistently, including timeout/alert fields, capacity
and the requested nonblocking flag.

Two production relay clients and a local TCP forwarding fixture verified complete
and partially arriving packets, buffer-too-small behavior, ordered delivery,
receive-wait rebinding and reconnect rejection. A peer echo's measured RTT matched
elapsed host time including delays on both forwarding legs. This is fixture-local
telemetry; no production overlay publisher was enabled.

Windows x64 and Android ARM64 builds passed, along with 68 C++ tests and 446 PSP
regressions. V5 TEST 37 is unchanged. Active controller/matching support, full-machine
network restoration, effect replay and online prediction/correction remain pending.
No playable online rollback or Windows/Android crossplay has been established.

## Pending PDP callback effect replay

The real pending PDP send/receive handlers now have an optional bounded recording
and replay path. Controlled UDP and relay tests verified recorded retry, timeout,
buffer-too-small and successful receives; source metadata and remaining send
destinations; preservation of new arrivals; and no duplicate sends during replay.
Mismatch/exhaustion stops I/O and unsuccessful replay requires isolated teardown.

Windows x64 and Android ARM64 builds passed, with 68 C++ and 446 PSP tests passing.
This headless-only component handles already pending callbacks. It does not yet
journal regular nonblocking/initial blocking syscalls or perform full-machine
restoration. No live session or overlay publisher starts it. See
[scope, lifecycle and validation](rollback-pdp-effects.md).

## Nonblocking PDP syscall effect replay

The same restricted journal now covers mapped, nonblocking unicast PDP send and
receive calls. Replay preserves return values, full receive-buffer effects,
source metadata, socket nonblocking/alert state, exact emulated cycle costs and
nested HLE return-macro stack unwinding. Deferred HLE work, initial blocking calls
and broadcast syscalls reject before live I/O. Ordinary networking still uses the
existing live bodies when no research window is active.

The fixture now exercises the registered PSP syscall wrappers as well as pending
handlers on both UDP and production relay clients. It checks no duplicate send,
no consumption of new arrivals, buffer-too-small behavior, exact downcount match,
nested socket-alert errors and rejection of initial blocking calls. A local peer
mapping is supplied with the controller inactive. It does not simulate a lobby.

Windows x64 app/headless and Android ARM64 builds succeeded; 68 C++ tests and 446
PSP regressions passed. Android 1200405 has verified v1/v2 signatures, and source /
object timestamps were checked. V5 TEST 37 is unchanged. Full-machine restoration,
controller/matching support, changed packets from corrected predictions, session
negotiation and actual online rollback remain unfinished. The overlay still has
no production measurement publisher. Android runtime and crossplay are untested.

## Full-machine PDP restoration and Tekken-only scope

The new opaque in-process machine snapshot combines the existing serializer,
native ATRAC decoder clones and PDP effect journal. Preflight checks transport
lifetime before guest mutation. An authorized restore phase retains native PDP
sockets/queues while restoring real RAM, CPU, timing and kernel objects/waits,
then rebinds logical PDP requests before replay. Ordinary savestate cleanup remains
unchanged. Logical group mode is now included in transport validation.

The user's scope is Tekken 6 and PSP Tekken: Dark Resurrection. Entry points accept
the locally identified ULUS10466 and UCES00356 IDs and reject unrelated games.
These are eligibility gates; both games still need verified production input/frame
adapters and online integration. Dark Resurrection's ID was read from the supplied SFO.

An owned V5 Practice process passed nonblocking and scheduled pending-receive
restoration tests. All 24 MiB user RAM, GPRs, PC and ticks matched after replay;
the waiting thread and its actual callbacks recovered correctly. The native socket
and new arrivals survived, and no duplicate packet was sent. Final captures measured
7.08/8.29 ms and restores 16.15/14.38 ms on PC, without game resimulation. This does
not meet the complete real-time rollback budget or establish Android performance.

Windows and Android ARM64 builds passed, with 68 C++ and 446 PSP tests passing.
V5 is unchanged. No active-controller match, corrected game simulation, deployed
relay restoration, Dark Resurrection input path or crossplay has been verified.
See [ownership, gates, evidence and remaining work](rollback-pdp-machine-snapshots.md).

## Tekken 6 input batch receiver

The new game-specific host component decodes the researched type-5 body and
ingests complete batches atomically into bounded prediction/correction history.
It handles duplicates, out-of-order arrivals, overlapping retired prefixes and
32-bit sequence wrap, and stalls when the prediction budget is exhausted. It
accepts ULUS10466 only; Dark Resurrection still needs its own input profile.

The C++ codec matched four bodies emitted by the game's MIPS encoder. All 48
delayed/reordered/batched scenarios using 299 captured remote inputs converged to
the original input sequence, including 40 non-neutral records. This exercises
input bookkeeping rather than corrected gameplay. MSVC and Android ARM64 NDK
compilation passed with warnings treated as errors.

The subsequent read-only PC/Android session captured 556 complete PDP payloads,
including 13 with multiple messages. The C++ parser and independent analysis
accepted all framing and extracted 495 input bodies. C++ re-encoding matched all
490 logged decoder-entry bodies; all 471 distinct bodies matched actual type-5
message boundaries. The decoded capture included 278 non-neutral sequence records.
The temporary non-pausing logpoints were removed, leaving no breakpoints.

No live hook or overlay publisher is enabled. Transport dispatch, negotiated
session, frame/ring adapter and corrected outgoing effects remain unresolved.
The V5 ISO and ordinary emulation behavior are unchanged. See
[data contract, correction ownership and verification](rollback-tekken6-input-stream.md).
