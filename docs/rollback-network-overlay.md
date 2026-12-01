# Rollback network statistics

Status: the shared Windows/Android display, setting, and measurement collector are
implemented. **The online rollback session is not integrated yet.** No production
code starts a metrics session, so this build does not display live online statistics
or enable online rollback. Ordinary Ad Hoc multiplayer and relay traffic are unchanged.

The display uses one centered line above the game's HUD:

`PING: <measured ms> ms | DELAY: <applied frames>F | ROLLBACK: <last correction frames>F`

Settings → Networking → **Show rollback network statistics** enables or disables
the display without changing emulation or transport. This per-game setting is saved
as `ShowRollbackStats` in the `Network` section. It defaults to enabled for an active
rollback match, and remains hidden outside such a match. English labels are shared
by Windows and Android; translations have not been added.

## Measurement contract for online integration

`Core/RollbackMetrics.h` owns host-side, thread-safe telemetry. It must not be
serialized or restored with PSP state. The online session controller must call:

1. `BeginSession(peer)` only after compatibility negotiation succeeds. Keep the
   returned local session token with every queued callback. Peer ID zero is invalid.
2. `SetGameplayActive(token, true)` at a verified gameplay transition, and `false`
   in menus, loading and lobby screens. Leaving gameplay clears frame statistics.
3. `RecordPeerPacket(token, peer)` only after validating a packet from that opponent.
4. `RecordProbeSent(token, peer, nonce)` when submitting an echo probe to the
   opponent's actual input transport. `RecordProbeReply` accepts only an outstanding
   nonce from the same session and peer. Both direct and relayed connections must
   echo at the opponent, using the same route as input packets. Do not feed server
   ping, one-way latency, or emulated PSP time into this collector. Failed sends may
   time out; they never produce a measurement. Probes and replies belong outside
   the rewindable effect stream and must not be retransmitted by resimulation.
5. `RecordAppliedLocalInput(token, sampledFrame, appliedFrame)` once when an input
   is actually applied on the live timeline. The display reports their difference,
   including zero. The configured delay limit, packet age and replayed samples are
   not substitutes. Frame IDs must remain monotonic during a gameplay segment.
6. `RecordCompletedCorrection(token, restoredFrame, resumedFrame)` only after
   catch-up succeeds. `resumedFrame` is the first unexecuted simulation frame;
   their difference is the actual number resimulated. Failed/aborted corrections
   must not call this method. Ordinary frames retain the last completed value.
7. `EndSession(token)` on disconnect, incompatible peers, fatal desync or session
   replacement. Game shutdown also resets the collector. Old callbacks cannot
   publish into a replacement session, even with the same opponent ID.

RTT uses the local monotonic host clock and rounds to the nearest millisecond.
Duplicate, unsolicited, expired and older reordered replies do not change it.
Eight outstanding probes bound storage. After five seconds without valid peer
activity the entire display hides; a stale RTT within an otherwise live session
shows `--`. An unmeasured local delay also shows `--`. Zero rollback means no
completed correction since entering this gameplay segment. Telemetry rejects
invalid frame order and differences above 120 frames rather than displaying a
clamped or fabricated value. This validation bound does not configure netcode.

The shared UI uses a small bitmap font, a translucent background, safe screen
insets and the actual game output rectangle, including letterboxing and custom
display scaling. Text is measured and shrunk if necessary to keep all fields on
one line. Toggling visibility never starts a session, probes or corrections.

## Verification scope

`RollbackMetrics` unit coverage checks dynamic values, formatting, zero/unknown
values, correction persistence, peer/session validation, duplicate/reordered/lost
probes, timeouts, frame bounds, menu transitions and concurrent UI reads. Synthetic
test timestamps are test fixtures only. No example values are initialized in the
runtime display. The separate localhost echo experiment tests real UDP RTT through
a local forwarding socket; it does not verify the production packet relay service.

Remaining integration requires the online input protocol, network-safe state
restoration and completed rollback corrections. Real Windows/Android peer tests,
production relay-path measurements and on-device layout checks remain required.
