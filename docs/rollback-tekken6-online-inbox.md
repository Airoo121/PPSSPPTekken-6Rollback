# Tekken 6 native online input inbox

The native PDP receive path can now copy confirmed Tekken 6 input datagrams into
a bounded host inbox. This connects the real UDP/relay receive path to the verified
input codec. It does not enable prediction or playable online rollback. Normal
sessions do not start the inbox, and Dark Resurrection remains rejected pending
its own verified input profile.

## Ownership and receive behavior

`PacketInbox<Capacity>` is host-only and thread-safe. Matching threads may call PDP
receive too, so the queue copies its bytes and never keeps a PSP buffer pointer.
A consumer receives its own copy. The concrete inbox holds 32 packets of at most
1,024 bytes. It does not silently evict input on overflow.

Start binds one local token to a network generation, PDP socket ID, peer MAC,
logical source port and explicitly identified dispatcher tag. Start refuses pending controller requests/events or callbacks and an active
controller that is not connected. Controller admission and event enqueueing share
the controller event lock. A receive captures
the token before native I/O, preventing an operation begun in an older binding
from publishing into a replacement. Wrong socket/MAC/port traffic is ignored.
The native transport's source identity is a routing constraint, not cryptographic
authentication or a replacement for compatible-peer negotiation.

Successful native nonblocking receives and completed pending callbacks feed the
inbox. The existing PDP effect journal also feeds it during live recording;
replayed receives do not feed it again. There are no additional socket reads,
sends, acknowledgements, sleeps, emulated cycle charges or guest output writes.
Would-block, timeout and buffer-too-small results do not enter the queue.

Raw native traffic remains the default. An explicit `privateSession` (16-byte
T6GP room token) and nonzero `matchEpoch` bind the modified ISO's private-lobby
transport. The 32-byte header must have magic T6GP, version 1, header length 32,
zero reserved bytes and an exact nonempty inner length of at most 1,024 bytes.
Only matching tokens and match epochs are admitted; other room/rematch packets
are ignored without rebinding. A token is a routing/session constraint, not
cryptographic authentication. Queued copies contain the inner native datagram;
the original received wrapper remains untouched in PSP memory. Raw sessions do
not auto-detect wrappers. A future production coordinator must obtain the active
session explicitly, rather than trusting an arbitrary arriving packet.

The whole inner datagram and every type-5 body must validate before insertion. Opaque
control messages remain in the copied packet, while packets with no actual input
records are not queued. Malformed input, a wrong tag or a full queue faults and
clears this host capture. The game's original packet and result remain unchanged.
The consumer can feed copies to `RemoteInputs::ReceivePacket`; the native game
continues to process its packet normally.

The copied arrival timestamp uses the local monotonic host clock. It is not RTT,
input delay or a rollback-frame statistic and is never sent to the overlay.

## Session changes and restoration

Generation checks invalidate queued inputs after PDP create/delete, relay
reconnection, peer-route add/remove, network initialization or controller events.
Checks occur on observe, status or pop; stale data cannot be popped after the
generation changes. The invalidation is conservative and may end a diagnostic
capture when unrelated peer topology changes. It does not disconnect the game.

Ordinary network savestate reads and network shutdown reset the inbox. Authorized
PDP restoration retains it outside PSP state: confirmations received after a
checkpoint must survive a rewind. Tokens are not reused after stop/reset. Stale
owners cannot stop or drain a newer binding. All activation and socket validation
belong to the CPU thread; stop/copy operations are protected by the inbox mutex.
No lock is held across native I/O or a CPU-thread dispatch.

Native packets do not establish a new match identity: a rematch might reuse the
same socket, MAC, port and tag. The eventual session coordinator must stop/rebind
at verified match boundaries and negotiate a distinct peer session. This inbox
alone cannot distinguish an old datagram with identical native routing fields.

## Debugger command

`replay.tekken6OnlineInput` is connection-owned, explicit diagnostic capture. It
can run with the game executing; it never requests a CPU break. Start requires
booted ULUS10466, 32 MiB memory, WLAN and network libraries enabled, hardcore mode
disabled, and the native online-fight input manager active with local slot 1/2.
The caller must identify the opponent route and tag from the actual game/session.
Do not infer those from a ping, a server address or the dispatcher tag alone.

| Action | Fields and behavior |
| --- | --- |
| `start` | Required `socket`, `peer` (MAC string), `port` 1..65535 and byte `tag`. Optional `privateSession` (base64, exactly 16 bytes, not all zero) and nonzero `matchEpoch` must be supplied together for T6GP transport. Refuses an already owned active inbox or an invalid/non-PDP route. |
| `status` | Reports the owning token, active flag, fault, accepted-packet count and pending-packet count. |
| `drain` | Optional `limit` 1..32 (default 8). Returns base64 packet copies and monotonic `receivedUs` values. Counts describe the snapshot before draining; concurrent arrivals can follow it. |
| `stop` | Ends only this connection's binding. Connection destruction also stops its binding. |

Malformed/tag failures retain one bounded, owned rejected-packet sample. Status
and drain responses include `rejectedPacket` with `observedBytes`, `inputBody`
(whether the failure occurred during input-body/tag validation), monotonic
`receivedUs` and base64 bytes. Null or oversized receives retain only metadata;
no more than 1,024 bytes are copied. Rejected evidence cannot be drained as input.
Stop, reset or a new binding erase it, and a stale owner cannot retrieve it.

Fault codes are 0 none, 1 changed session, 2 malformed input, 3 wrong dispatcher
tag and 4 queue full. A fault requires a fresh explicit binding; draining cannot
recover discarded history. Capture must be drained promptly by an automated
consumer. Revalidate session ownership before using data for a correction.

## Verification on October 16, 2026

The new inbox test uses the actual previously captured 82-byte datagram and checks
source filtering, codec handoff, hard capacity, sticky fault behavior, old-token
rejection, lifecycle changes, malformed data, wrong tags, opaque controls and
concurrent FIFO production/consumption of 256 packets.

The extended `AdhocPdpCheckpoint` fixture exercises actual native HLE receive
paths (captured framing with distinct non-neutral test input words) with local UDP and two production relay clients behind an ephemeral local
wire forwarder. For each transport it verifies:

- The original 82-byte guest payload and source metadata remain available.
- A nonblocking successful receive has the existing 50-microsecond emulated cost.
- The host packet decodes into the expected two confirmed input records.
- A live pending-handler receive during journal recording appends exactly once.
- Logical guest/request restoration and replay preserve the host queue without a
  duplicate receive copy, native socket close or new transport read.
- A changed generation clears pending input; subsequent native game receives
  continue normally after host capture ends.

This fixture invokes pending handlers directly. It is not a live lobby/fight,
public relay-service test or a new complete-machine gameplay correction. The
separate full-machine loopback diagnostic still passes with retained sockets,
queued future packets, real restored waits, scheduled callbacks, no duplicate
sends, and exact 24 MiB RAM/GPR/PC/tick agreement. The earlier eight-update real
offline gameplay correction also still passes on the changed build.

Windows Release application/headless and Debug unit/headless builds pass. All
70 C++ tests and 446 PSP regression tests pass. Android ARM64 normal debug builds
successfully (version code 1200408); no Android runtime verification is claimed.
Evidence is in the parent workspace's `work/rollback-online-inbox-*.log`,
`work/rollback-online-inbox-machine-verified/result.json` and
`work/rollback-online-inbox-game-verified/result.json`.

## Live private-lobby investigation on October 16, 2026

A non-pausing PC/Android fight trace identified a transport-layer mismatch:
HLE receives T6GP-wrapped packets, while the ISO strips the wrapper before its
native parser. The earlier inbox tried to parse the wrapper as game input and
faulted. A preserved 258-byte rejection contains the 32-byte header followed by
a valid 226-byte, eight-input datagram. The ISO source at the parent workspace's
`work/lobby-system/native/transport.c` independently specifies the same fields.
The compatibility fix binds the wrapper's full token and match epoch explicitly.

Before the fix, 12 complete post-wrapper packet traces contained 28 distinct
records; 25 recent records matched the native remote-slot-2 ring exactly, with
zero mismatches. Both fighters were idle, so all matched button words were zero.
The live memory reads were not atomic: the remote producer advanced from 2155 to
2158 while reading. This is useful queue-mapping evidence, not a deterministic
online replay test or proof of non-neutral remote-player gameplay.

The extended tests cover normalized wrapped input, wrong room/match rejection,
no implicit raw/wrapped switching, rejected-packet ownership, null/oversized
samples and real native UDP/relay delivery. Native guest buffers retain their
original wrapped bytes while host copies decode to inner confirmed inputs.
No ISO source or contents were changed for this compatibility fix.

After the fix, the live PC receiver admitted 36 packets containing 73 distinct
idle input records. All 73 matched the native remote-slot-2 ring, with no
conflicts or capture fault and no CPU pause. A second movement recording admitted
1,143 packets containing 2,160 distinct records, including 370 non-neutral
records, with no conflicts or inbox fault. Its final non-atomic ring read found
298 byte-exact matches; 297 retained the present flag and one had a cleared flag.
That one record is reported as unavailable, not as a successful present-input
validation. The non-neutral records had aged out of the ring before the final
snapshot; non-neutral gameplay application was not independently checked here.
Temporary breakpoints and the owned capture binding were removed afterward.

Windows Release app/headless, Debug unit/headless, and Android ARM64 debug APK
1200410 build successfully. All 70 C++ tests and 446 PSP regression tests pass.
The APK passes signature verification; Android runtime behavior for this new APK
has not been tested. Source/object freshness and unchanged V5 SHA-256 were checked.
Local evidence is under `work/online-inbox-live-20261016-11` and `-12`, with build
logs and `work/rollback-private-envelope-audit.json` in the parent workspace.

## Risks and remaining integration

Receive hooks add a disabled fast-path check to normal PDP handling. Explicitly
enabled capture adds bounded validation, copies and short mutex sections, which
can affect host wall-clock performance. It adds no guest cycle cost. Lifecycle
invalidation can also reject an in-flight research checkpoint conservatively.
The input codec's message-capacity constant was renamed to avoid an existing
`MAX_MESSAGES` macro exposed by additional HLE includes; its value is unchanged.

HLE syscall tables/ordering, savestate versions and serialized fields, game input
application, damage, moves, hitboxes, frame timing and V5 ISO contents are unchanged.
Active-controller restoration is still rejected by the snapshot API. Keep that
guard until controller callbacks and live protocol state are handled safely.
Still needed: verified online consumer/frame adapter, local input history,
continuous network-safe snapshots, compatible-peer negotiation, corrected outgoing
packet policy, presentation/audio suppression, completed-correction metrics and
two-device Windows/Android verification. This receiver does not relax strict PDP
journal divergence checks or activate a metrics session.
