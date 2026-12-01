# Tekken 6 input batch receiver

`Core/Tekken6RollbackInput.h` connects ULUS10466's type-5 bodies and regular game
datagram framing to bounded host-side input history. It installs no live
game/network hook. Opponent identity and session negotiation remain separate.
Dark Resurrection requires its own verified profile; this receiver rejects its ID.

## Data and packet handling

The body has an eight-byte header and zero to eight 24-byte input records. The
codec explicitly reads/writes little-endian words and validates the exact length.
It preserves the unresolved dispatcher tag, reserved byte and unused auxiliary
bits rather than interpreting them as player identities. Active auxiliary bits
become the normalized record's final word. The six input words occupy offsets
0..23; offsets 24..71 are zeroed by receive-dispatch normalization, and offset 72
is zero or one. Normalized record import rejects nonzero omitted fields.

The codec rejects malformed bodies before changing the output. Batch ingestion
uses a tentative history copy: a conflicting later record cannot partially confirm
an earlier record or schedule a correction. Duplicate inputs are idempotent.
Out-of-order inputs are accepted inside the retained window. Wire sequences expand
to monotonic 64-bit frame IDs relative to that window, including 32-bit wrap.
An overlapping retransmission can include an already retired prefix; only its
retained suffix is ingested. Entirely retired or too-distant batches return
`OutsideWindow` without changing history. Rejected batches never advance time.

`RemoteInputs<Capacity>` must have one simulation owner. `Reset` accepts ULUS10466
only, an explicitly identified dispatcher tag, the first sequence and a bounded
prediction limit. A failed reset leaves the current stream unchanged. The caller
must use `Deactivate` on session teardown/game changes and authenticate/route
packets before ingestion. The tag and wire sequence alone cannot distinguish stale
packets from a prior match; they are not a session handshake.

## Game datagram framing

The native writer at `089C0098..089C0280` and parser at
`089BF93C..089BFAC4`, together with the live capture, establish this regular
datagram layout. All lengths and fields are little-endian:

| Location | Field |
| --- | --- |
| 0 | 32-bit total byte length |
| 4 | 16-bit format value `0x100` |
| 6 | 16-bit flags; the game rejects bit 0 on this parsing path |
| 8 | Preserved 16-bit reserved value |
| 10 | 16-bit message count |
| 12 onward | Counted messages of variable length |
| Final two bytes | `0xDEAD` delimiter |

Each message starts with five 16-bit fields: total message length, message
sequence, type, properties and flags. Its body follows those ten bytes, followed
by `0xBEAF`. The length includes the ten-byte header and two-byte delimiter.
Type 5 is the input body; its 32-bit input sequence is distinct from the outer
16-bit message sequence. The 1,024-byte parser bound matches the observed game
receive capacity. Larger or alternate-format packets require separate verification.

`WirePacket::Decode` validates the complete datagram length, format, supported
flags, message count, every message boundary and both delimiters before publishing
offset/length views. Unknown message types remain opaque. `ReceivePacket` then
feeds all type-5 bodies to a tentative input stream and commits only when all
input messages succeed. A malformed/conflicting later message commits no earlier
inputs. Other messages still belong to the normal game protocol; this parser
does not acknowledge, retire, send or suppress them.

## Prediction and correction contract

The experimental hold-last policy retains words 0 and 3 and the previous auxiliary
value while clearing transient words 1, 2, 4 and 5. This is supported by the captured
directional/combined inputs. Repeat timing, analog controls, remapping and nonzero
auxiliary behavior still need gameplay verification. No ordinary session uses it.

`TakeNext` chooses a confirmed input when available and otherwise predicts from
the immediately preceding simulated input. It stalls when the unresolved history
reaches the configured prediction limit, or when a mismatched prediction requires
correction. Zero prediction budget requires confirmed inputs. This limit is not
a ping, configured local delay or measured rollback-frame value.

`CorrectionFrame` identifies the earliest mismatched used input. The caller must
restore the corresponding real machine snapshot before `RewindAfterRestore`.
Confirmed host inputs survive rewind; subsequent calls rebuild the predicted
suffix from corrected predecessors. The caller must retain a matching machine
checkpoint before `RetireBefore`; the last retired input seeds future predictions.
These methods manage input history only and never restore guest state themselves.

## Verification on October 16, 2026

The C++ codec matched four bodies emitted by the game's actual MIPS encoder in
the earlier owned headless test: batches of 0, 1, 2 and 8, including little-endian
words and auxiliary reconstruction. Re-encoding reproduced every original byte.
The native unit test includes the exact two-record game-generated fixture and
checks invalid lengths/counts, preserved header fields, normalized record layout,
atomic conflicts, duplicates, window bounds, prediction stalls, teardown,
overlapping retransmissions and sequence wraparound.

The separate C++ capture harness processed all 299 retained remote records from
the user's earlier relay session, including 40 non-neutral records. All 48
scenarios converged to the original input sequence: delays of 0/2/4/6 frames,
with/without 0..2-frame reordering, one-record batches, eight-record batches,
overlapping eight-record batches, and normal/wrapping sequence origins. Duplicate
batches were included. No game-state correction was executed in these tests.

Windows compilation uses MSVC with warnings as errors. The same harness also
cross-compiles with the Android NDK for ARM64/API 21, with warnings as errors.
This is compile coverage, not an on-device runtime test or a newly activated APK
feature. The receiver is listed in CMake, Windows and UWP header inventories.

The subsequent read-only PC/Android capture recorded 556 complete PDP payloads,
including 13 with multiple messages. Every packet passed both the independent
analysis and the C++ parser, exposing 495 type-5 bodies. All 490 separately logged
decoder-entry bodies re-encoded identically in C++; all 471 distinct bodies were
also found at actual type-5 message boundaries in the wire capture. The decoded
stream contained 876 distinct sequence records, including 278 non-neutral records,
without conflicting values for the same tag/sequence in this capture. Counts are
capture observations, not packet-delivery, gameplay-determinism or RTT guarantees.

The stock v1.20.4 debugger stopped forwarding logs to the recording after another
client connected. The successful bounded capture used one debugger connection;
initial failed/neutral-only windows are retained separately. The temporary
non-pausing logpoints were removed, and the final breakpoint list was empty.

The unit test also checks an exact captured 82-byte datagram, multiple-message
ingestion, opaque non-input messages, atomic cross-message conflicts and malformed
version/flag/length/delimiter handling. Full C++ and PSP suites are recorded in the
evidence logs; neither suite is a two-device corrected-match test.

Evidence in the parent workspace: `work/rollback-tekken-input-capture.log`,
`work/rollback-tekken-input-host-build.log`,
`work/rollback-tekken-input-android-compile.log`,
`work/verify-tekken-input-stream.cpp`, and the `rollback-tekken-input-*.log` suite
logs. The source data is `work/live-input-records.bin` and
`work/game-input-codec/body-{0,1,2,8}.bin`. The capture was a non-atomic ring read
with identical manager values before/after; it was not a captured outer packet.
The newer wire/body evidence is separate:
`work/rollback-online-packets-20261016-04/{analysis.json,captured-wire.bin,captured-bodies.bin,cleanup.json}`
and `work/rollback-tekken-input-live-bodies-04.log`.

Final validation: 69 C++ tests and 446 PSP regression tests passed. Source/header,
object and harness timestamps were checked in `work/rollback-tekken-input-build-times.json`.
The V5 TEST 37 SHA-256 remains
`4747bab861c6082ffba4b1f74571e657e998f8646ee20e219ef8a748fbaf1c93`.

## Limits and regression risks

This change adds host input parsing/bookkeeping only. It does not alter HLE syscall
tables, serialized savestate fields, guest memory, CPU execution, fighting timing,
damage or the ISO. A future caller that violates the restore/retire contracts could
apply an input to the wrong simulation frame, which is why no live hook is enabled.

Still needed: live transport dispatch and executable/frame adapter,
compatible-peer negotiation, active controller lifecycle, continuous snapshots,
changed-packet handling during corrected simulation, presentation suppression,
the production metrics publisher and Windows/Android multiplayer verification.
The strict PDP effect journal still rejects changed outgoing operations; this
receiver does not relax that rule or establish corrected-game determinism.
