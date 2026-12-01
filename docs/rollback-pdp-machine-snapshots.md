# In-process PDP machine snapshots

This restricted component connects the PDP effect journal to the full RAM,
CPU, timing, HLE, kernel, GPU and filesystem serializer, with supplementary native
ATRAC decoder checkpoints. It retains the live PDP transports during restoration.
It does not enable online input prediction, corrected resimulation or live matches.

## Game scope

The new entry point accepts the user's locally identified releases only:

| Disc ID | Game | Current scope |
| --- | --- | --- |
| ULUS10466 | Tekken 6 | Eligibility for isolated restoration research |
| UCES00356 | Tekken: Dark Resurrection | Eligibility for isolated restoration research |

The Dark Resurrection ID was read from the supplied extracted `PSP_GAME/PARAM.SFO`.
Eligibility is not a verified input profile or a claim of working online rollback.
Each game still needs its own input/frame adapter and multiplayer verification.
Other releases require executable/input verification before joining the allowlist.
Other games retain ordinary networking. No game/session starts the research API.

## Ownership and restoration

`SaveState::CapturePdpRollbackSnapshot` requires a complete, stopped headless core,
WLAN enabled, hardcore mode disabled, a supported disc ID and a clean HLE boundary.
The Ad Hoc controller/matching system must be inactive. Internet sockets, access
point networking, resolver handles and pending access-point events reject capture.
The caller receives an opaque in-process snapshot bound to one active journal.
There is one baseline per window. Continuous frame history and a correction
coordinator are not implemented by this API.

Capture starts effect recording and retains the complete serializer output plus
native audio decoder clones. The serialized bytes are private; they must never be
saved to disk, sent to a peer, or loaded through ordinary savestate APIs.

After recording, `SealPdpRollbackSnapshot` captures the logical live network head.
`RestorePdpRollbackSnapshot` first validates the same native socket topology,
connection generation and idle relay identity, without requiring the baseline
guest time or waits to have been restored yet. Rejection leaves guest state alone.
The logical Ad Hoc group mode must also remain unchanged.

Successful preflight authorizes exactly the active journal's `Restoring` phase.
The serializer restores guest RAM, timing, CPU and real kernel objects/waits while
the network modules retain native sockets, receive queues and resolver lifetime.
It then restores native ATRAC decoders and rebinds baseline PDP request metadata to
the restored RAM and kernel waits before entering effect replay.

The caller repeats the recorded operations. `FinishPdpRollbackSnapshot` requires
all effects consumed at the live head tick, restores logical head metadata and
releases the journal. It does not compare the complete resimulated game state for
the caller. State fingerprints/desync policy remain the coordinator's responsibility.

`CancelPdpRollbackSnapshot` is safe only before guest rewind, or after a completed
replay. A failure after preflight may leave partial guest state and requires
discarding the isolated emulator process. Clearing a snapshot is not recovery.

Ordinary state reads still reject while a journal is active. The serializer's
private path needs the active window token and `Restoring` phase to retain sockets.
Ordinary save-state versions, fields, cleanup and syscall numbering are unchanged.

## Complete-machine diagnostic

`replay.pdpMachineTest` runs synchronously on the CPU thread in a fresh, stopped,
32 MiB supported Tekken headless process with WLAN enabled and no initialized
network libraries. It creates its own PSP network allocations and loopback-only
UDP pair; it uses no lobby or external server. UPnP is disabled for the fixture.
The fixture temporarily supplies normal group mode with the controller inactive,
uses an offset of zero and binds to loopback. It restores those host settings on exit.

The diagnostic records actual registered PDP syscalls, seals, queues a new packet,
restores the complete machine snapshot and replays the same sequence. It checks:

- Empty receive and buffer-too-small outcomes.
- Equality of all 24 MiB user RAM, with JIT/replacement opcodes normalized.
- Equality of all GPRs, PC and emulated ticks at the replay head.
- The native socket identity remains unchanged.
- No duplicate outgoing packet and the new arrival remains available afterward.

A second phase starts a genuine blocking PDP receive before capture, restores the
resulting PSP `WAIT_NET`, and replays its actual scheduled notification callbacks
through `CoreTiming`. Recorded empty callbacks must leave the thread waiting even
when a new native packet is queued. The recorded successful callback must resume
the restored thread at the same tick. User RAM, GPRs and PC are compared again.

The response reports snapshot size and separate capture/restore durations. These
are research measurements, not evidence of meeting the 60 FPS performance budget.
The diagnostic executes network callbacks without running PSP game instructions
between capture and replay. It does not execute a real fight correction or verify active controller state,
deployed relay service, Android runtime, crossplay, or Dark Resurrection inputs.
Use the parent workspace's `work/verify-pdp-machine.ps1` for an owned V5 test process.

## Regression risks

The changes touch full-machine memory/CPU/kernel restoration, native decoder
history and host transport lifetime. The new restore path remains isolated from
ordinary gameplay. Its strict failure handling is necessary because a failed
multi-module load is not atomic. Normal savestate behavior must remain covered by
the C++ and PSP regression suites in addition to the new machine diagnostic.

## Validation on October 16, 2026

The final V5 Practice diagnostic passed both phases. Each compared all 24 MiB user
RAM, GPRs, PC and emulated ticks. Native socket identity and queued arrivals were
preserved; no duplicate send reached the peer. A genuine waiting PSP thread and
scheduled empty/successful network callbacks were restored and replayed correctly.

The nonblocking snapshot contained 35,908,137 bytes and measured 7.08 ms capture /
16.15 ms restore in the final desktop run. The pending-wait snapshot contained
35,908,154 bytes and measured 8.29 ms capture / 14.38 ms restore. These samples do
not establish real-time performance: capture plus restore already exceeds one
60 FPS frame, before game resimulation. Android runtime performance is untested.

Windows x64 Debug unit tests, Release app/headless and Android ARM64 normalDebug
built. All 68 C++ tests and 446 PSP regression tests passed; focused PDP/game-gate
tests also passed. APK version 1200406 / `rollback-pdp-machine-research-20261016`
has verified v1/v2 signatures. Source/object timestamps were checked.

Evidence in the parent workspace: `work/rollback-pdp-machine-game-check-07/result.json`,
`work/rollback-pdp-machine-focused.log`, `work/rollback-pdp-machine-all-tests.log`,
`work/rollback-pdp-machine-psp.log`, the corresponding `debug.log`, `release.log`,
`android.log`, `apk-signature.log`, `apk-badging.log` and `build-times.json` files.

The V5 TEST 37 ISO remains unchanged:
`4747bab861c6082ffba4b1f74571e657e998f8646ee20e219ef8a748fbaf1c93`.
Dark Resurrection has an eligibility gate but no verified input/frame adapter or
runtime rollback test. Full-machine relay restoration, active controllers,
continuous history, input prediction/corrections, presentation suppression,
live HUD publishing and Windows/Android crossplay remain unverified or unfinished.
