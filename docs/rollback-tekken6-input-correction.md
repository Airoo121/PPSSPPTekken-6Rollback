# Tekken 6 input-consumer correction experiment

`replay.tekken6Input` connects the verified remote-input history to the real
ULUS10466 input consumer in an explicitly requested offline debugger experiment.
It installs no automatic CPU hook and does not activate online rollback.
Dark Resurrection is rejected until its own input adapter is verified.

## Verified application boundary

The native getter at `089B7F48` returns to `088AA0FC`, immediately before the
game copies the selected 76-byte input record into its controller state. Here
`s1` is the input manager, `s2` is player slot 1/2 and `v0` is the record.
The eight checked instructions beginning at `088AA0F4` match the locally
identified original and V5 executable. JIT/replacement instructions are resolved
before comparison. The manager must match the global at `08C19CCC`.

The shared [native consumer adapter](rollback-tekken6-consumer.md) validates both
60-record offline queues and 300-record online-layout queues. `configure` defaults
to offline, and optional `mode: "online"` enables only isolated offline tests of
the online layout; WLAN and initialized networking remain forbidden. The experiment validates its
enabled flag, offline mode, both ring bounds, producer/consumer distance and the
selected record's produced/consumed flags. All ranges must be in 32 MiB user RAM.
It changes only the returned record; native code still copies and consumes it,
advances its counters and executes the original fight simulation. It changes no
move tables, damage, hitboxes or simulation timing.

## Debugger contract

All actions require a booted, stopped ULUS10466 headless process, 32 MiB memory,
WLAN disabled, uninitialized networking, no pending immediate HLE work and
hardcore mode disabled. Mutations execute on the CPU thread. State belongs to
one debugger connection and is destroyed when it closes.

| Action | Parameters and effect |
| --- | --- |
| `configure` | Required `slot` 1/2 and byte `tag`; optional `predictionLimit` 0..16 (default 8) and `mode` offline/online (default offline). Must stop at the verified return for that slot. Starts the timeline at the native consumer sequence with a neutral seed. Requires clear before reconfiguration. |
| `ingest` | Exactly one base64 `body` or `packet`, within the verified codec bounds. Uses atomic input validation. Conflicts, malformed data, wrong tags and inputs outside the retained window are rejected. |
| `apply` | At the next verified native consumer boundary, chooses confirmed input or bounded hold-last prediction and writes its normalized 76-byte representation. A duplicate application, pending correction or exhausted prediction budget rejects without advancing the host timeline. |
| `capture` | At the next consumer boundary, retains one immutable full-machine baseline and native ATRAC decoder clones. A second capture is rejected. |
| `restore` | Restores the retained machine and decoder state, verifies the restored consumer identity, and rewinds used inputs while preserving host confirmations. Any partial failure makes the experiment unusable; discard the owned process. |
| `status` | Reports host timeline/checkpoint status without applying input. |
| `clear` | Deactivates the input history and clears the retained checkpoint/decoder references. This cannot recover a partially failed restore. |

Responses contain `active`, `slot`, `nextFrame`, `confirmedEnd`, nullable
`correctionFrame`, `snapshotBytes` and `capturedFrame`. Frame IDs are input-manager
sequences, not display flips. `correctionFrame` identifies a mismatch, not a
completed rollback measurement. No overlay statistics are published by this API.

## Real-game verification, October 16, 2026

An owned Windows Release headless instance loaded the user's existing offline
Practice state and V5 TEST 37. Slot 1 consumed 16 records from the earlier relay
capture, first with every record confirmed on time. A separate experimental
timeline then predicted eight neutral records from the exact same baseline.
Both user RAM and fighter records differed from the reference, proving the wrong
future affected gameplay state rather than only the input buffer.

Late arrival scheduled correction at the first predicted record. Restore retained
the confirmations, replayed the eight corrected updates, and continued for eight
more confirmed updates. At the baseline, correction endpoint and continuation
endpoint, all 24 MiB of user RAM (JIT replacements removed), all reported CPU
register categories, PC, ticks and emulated microseconds matched the on-time run.
The baseline also retained/restored native ATRAC history. No RAM masks were used.

Negative checks cover wrong-PC configure, apply before configure, restore before
capture, malformed ingestion, immutable recapture, duplicate application,
prediction exhaustion and application while correction is pending.

The initial slot-2 Practice attempt changed input RAM but not the inspected
fighter records. It is not counted as gameplay validation of the remote player.
An earlier slot-1 attempt passed state comparisons but failed JSON evidence
serialization; the complete successful evidence is
`work/tekken-input-correction-03/result.json` in the parent workspace.
Its restore request took approximately 26 ms including debugger round trip.
That is neither a core-only benchmark nor acceptable proof of a 60 FPS budget.

The reusable driver passed again in `work/tekken-input-correction-04/result.json`.
The final packet-path run, `work/tekken-input-correction-05/result.json`, used one
complete regular datagram containing two eight-record type-5 messages for the
on-time reference, then separate late bodies for correction. All comparisons
passed. These are constructed packet envelopes around captured input records,
not a new live transport capture.

Windows Release application/headless and Debug unit/headless builds passed.
All 69 C++ tests and all 446 PSP regression tests passed. Android ARM64 normal
debug APK version code 1200407 built successfully and passed APK signature
verification; its native object is newer than the changed source. No Android
device was attached for runtime verification. Logs are
`work/rollback-input-correction-{release,debug-build,debug-headless,unit,psp,android-build,apk-verify}.log`.
The V5 ISO SHA-256 remains
`4747bab861c6082ffba4b1f74571e657e998f8646ee20e219ef8a748fbaf1c93`.

The reproducible PowerShell 7 driver is
`Tools/rollback/verify_tekken_input_correction.ps1`. It requires user-owned ISO,
Practice savestate, isolated source memstick and captured 28-byte input records;
none of those game assets or saves are included in the repository. It launches
and terminates only its own process. The source memstick and ISO are not written.

## Limits and regression risks

The test checks two state endpoints for one 16-update trace on Windows, slot 1,
offline Practice. It does not compare every frame or every serialized subsystem,
rendered output, cross-process/Windows-Android determinism, other characters,
stages, online mode or Dark Resurrection. The online layout can now be tested only in a constructed isolated manager; see
the consumer adapter evidence. No live online application is enabled.

This code performs CPU-thread memory writes and full serializer restoration when
explicitly called. Incorrect boundaries or incomplete native decoder restoration
could corrupt CPU, timing, HLE/kernel waits, audio or gameplay state; guards and
the exact-state test constrain this experiment, not future online integration.
Ordinary savestate versions/fields, syscall numbering and normal execution are
unchanged. Saved states are private to the debugger connection and must not be
used to restore an active network session.

Still required for online play: active controller/transport-safe continuous
snapshots, verified remote-slot application in online mode, local input history,
peer negotiation/session identity, changed outgoing packet handling during
corrected execution, presentation/audio suppression, desync/timeout handling,
real metrics publication and two-device Windows/Android verification.
The existing strict PDP effect journal must not be relaxed merely to make a
corrected run pass. It currently rejects changed outgoing operations.
