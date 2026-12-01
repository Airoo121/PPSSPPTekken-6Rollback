# PDP callback and immediate syscall replay

This restricted headless research component connects the bounded effect journal to
the real `DoBlockingPdpRecv` / `DoBlockingPdpSend` handlers and the registered
nonblocking PDP send/receive syscalls. Normal multiplayer
does not start it. **It does not implement playable online rollback.**

## What is recorded

Each handler attempt records the guest request addresses, capacity, timeout,
emulated tick, initial result, socket alert flags, initial buffer/output contents
and remaining send destinations. Requests contain values and checked PSP addresses,
without borrowed host pointers. Elapsed host time is excluded from request equality:
the handler's recorded timeout decision is replayed instead of being recalculated.

Results retain the return/retry decision, syscall result, receive bytes/length,
source MAC/port, alerted flags, nonblocking mode and remaining send targets. Replay restores those
logical outputs without calling the live handler. This includes an empty receive,
a timeout, a buffer-too-small response and a completed or partially completed send.
Host peer-liveness timestamps are not rolled back or refreshed by replay.

Immediate syscalls also record their nonzero flag, mapped destination MAC address,
entry HLE log depth and exact emulated cycle cost. Replay applies the recorded cost
and any return-macro log-stack unwind without repeating native I/O. Calls with
deferred HLE work (including a GE split), initial blocking calls, broadcasts and
unmapped arguments are unsupported and stop before invoking the live body. A build
using `PDP_DIRTY_MAGIC` rejects immediate syscall journaling because that mode may
turn a nonblocking call into a kernel wait. Normal calls outside the window retain
their existing behavior.

The window has 4,096 entries, with at most 2,048 buffer bytes and 16 send destinations
per call. This leaves room for repeated WOULD_BLOCK polls during a long wait before
the first rollback snapshot is cut. Full history or oversized inputs reject before
another native operation. No entry is silently evicted. These research bounds are
not a production netcode configuration or a statement that all game packets have
these sizes.

## Lifecycle

All APIs and handler calls belong to the CPU thread. Start/seal/replay/finish/stop
require stopped emulation. The caller owns any complete guest-state checkpoint.

1. `__NetAdhocStartPdpEffects` requires an isolated headless core, an inactive
   controller/matching system, no control events/requests or game-mode traffic,
   and a valid PDP checkpoint. Only one window can be active.
2. Pending handlers and supported nonblocking syscalls run normally while recording,
   preserving their ordinary timing and completion behavior.
3. `__NetAdhocSealPdpEffects` captures the logical live head and closes the live-I/O
   phase. Further handler calls cannot silently fall through to native sockets.
4. After the caller has restored matching guest RAM/timing/kernel state,
   `__NetAdhocReplayPdpEffects` restores baseline request metadata and starts replay.
5. Handler calls must match the recorded request sequence and inputs. Replay emits
   no sends, consumes no new arrivals and performs no host-timeout checks.
6. `__NetAdhocFinishPdpEffects` requires all effects consumed at the recorded head
   tick. It does not authorize further I/O by itself. `__NetAdhocStopPdpEffects`
   then validates/restores live-head logical metadata and releases the active owner.

A mismatch, exhausted history, changed connection or unsupported operation latches
failure and requests a CPU break. Later matching calls cannot conceal the failure.
Once replay has started, unsuccessful replay requires teardown of the isolated
emulator process; complete live-head recovery is not implemented here. A failed
recording which never rewound guest state can be stopped and discarded.

Socket create/delete, polling and receive-stat queries are blocked
while a window is active. It does not journal initial blocking calls, broadcast
syscalls, PTP or controller
operations. Callers must not introduce unsupported network/control work into a
window. No game/session/debugger endpoint currently creates one.

Ordinary `__NetAdhocDoState` reads reject before network deserialization when a
window is active. They must not close native sockets behind the journal. Other
parts of an ordinary load may already have changed, so this rejection is not an
atomic full-machine restore or a recovery path. Outside the research window,
ordinary savestate serialization and cleanup are unchanged. Core shutdown clears
the active window before normal network teardown.

## Verification scope

The extended `AdhocPdpCheckpoint` fixture uses real local UDP sockets, two
production relay clients and an ephemeral TCP wire forwarder. It calls the actual
HLE pending handlers while using real PSP memory, kernel waits and logical
socket/request checkpoints. The UDP fixture supplies the same 64 KiB scratch
receive buffer normally allocated by network initialization and a loopback mapping.

The fixture checks recorded empty/timeout/buffer-too-small/successful receives,
source metadata, remaining send targets, and matching replay without a duplicate
packet, on both direct UDP and relay paths. A newly queued packet must stay available
until live processing resumes.
It also checks bounded history exhaustion, owner exclusion, early-finish rejection,
ordinary-state-load rejection, changed-payload divergence and a failure which stays
latched until shutdown.

The immediate-call sequence goes through `CallSyscall` and the registered PDP
wrappers with guest register arguments. It compares exact CPU downcount before
and after matching replay, including the existing 50-microsecond send and receive
costs. A nested socket-alert error checks that replay unwinds the inner HLE log
entry once. UDP's buffer-too-small prefix copy and the relay client's unchanged
buffer are each compared to their own recorded results. New packets stay queued
and replayed sends must not reach the peer again. The fixture supplies a temporary
peer mapping with the controller inactive; it does not test live lobby discovery.

The fixture supplies pending requests and invokes the handlers directly; it does
not run scheduled notification events or restore a complete game machine state.
It does not test a real relay server, online Tekken gameplay, Android runtime,
prediction, corrections, crossplay or the live overlay publisher.

Regression risk is concentrated in the optional handler/syscall dispatch, guest
output restoration, emulated cycle accounting, HLE log-stack unwind and lifecycle
guards. The active owner defaults to absent, so
normal networking continues through the existing live bodies. There are no new
public HLE entries, serialized state fields, packet-format changes, gameplay timing
changes or ISO modifications.

This journal validates identical recorded calls. It is not a strategy for sending
changed packets produced by corrected predictions. That requires the session/input
protocol and a coordinated full-machine restoration path before live gameplay can
use this component.

## Validation on October 16, 2026

Windows x64 Release app/headless, Debug unit tests and Android ARM64 normalDebug
built successfully. All 68 C++ tests and 446 PSP regression tests passed, including
an independent run of the extended pending-handler and immediate-syscall fixture.
Android version is `rollback-pdp-syscalls-research-20261016` / 1200405;
APK v1/v2 signatures verified.
Final source/object timestamps were checked. TEST 37 ISO SHA256 is unchanged:
`4747bab861c6082ffba4b1f74571e657e998f8646ee20e219ef8a748fbaf1c93`.

Evidence in the parent workspace: `work/rollback-pdp-syscalls-focused.log`,
`work/rollback-pdp-syscalls-all-tests.log`, `work/rollback-pdp-syscalls-psp.log`,
`work/rollback-pdp-syscalls-debug.log`, `work/rollback-pdp-syscalls-release.log`,
`work/rollback-pdp-syscalls-android.log`,
`work/rollback-pdp-syscalls-apk-signature.log`,
`work/rollback-pdp-syscalls-apk-badging.log`, and
`work/rollback-pdp-syscalls-build-times.json`.
