# PDP checkpoint component

This is a restricted in-process component for separating logical PSP network state
from live host sockets. **It does not enable online rollback.** It is not connected
to ordinary savestates, the offline history API, a running match, or the overlay.

`Core/HLE/sceNetAdhoc.cpp` now provides:

- `__NetAdhocFreezePdpRequest`: converts a pending send/receive's borrowed host RAM
  pointers into checked PSP addresses, recording capacity, timeout and elapsed time.
- `__NetAdhocThawPdpRequest`: rebuilds pointers from the current PSP memory mapping
  and rebases the timeout's start time without changing its elapsed duration.
- `__NetAdhocCapturePdpCheckpoint`: captures logical PDP socket flags, nonblocking
  state, timeout fields, cached receive statistics, request metadata and send targets.
- `__NetAdhocRestorePdpCheckpoint`: validates transport identity, emulated time,
  guest memory capacities and kernel network waits before replacing logical state.

Capture and restore must run on the CPU thread while it is stopped at the intended
boundary. A future caller must first restore the matching PSP RAM, timing and kernel
state. No public debugger endpoint or user setting bypasses this requirement.

## Ownership and rejection rules

The opaque checkpoint retains no borrowed guest-memory pointers. Native socket
identities are validation tokens only; no native descriptor, relay handle or thread
is closed, duplicated, serialized or recreated by capture/restore. New incoming
datagrams remain in the live OS queue. This component does not consume or resend them.

PDP create/delete attempts and bulk socket cleanup advance a host-side checkpoint
generation, including ordinary saved-state cleanup. Therefore even a close/recreate
that reuses both the PSP slot and native descriptor cannot make an old checkpoint
valid. Generation exhaustion permanently rejects captures. The generation is never
rewound or written to a saved-state file.

Restore validates every socket and prepares all request maps before changing any
logical field. A wrong capacity, missing kernel wait, changed socket topology or
different emulated tick rejects the operation. A current live network wait absent
from the checkpoint also rejects instead of silently deleting its host request.
Failed capture retains the caller's previous checkpoint; failed validation leaves
current logical socket state and request maps unchanged.

This component accepts direct and relay PDP sockets with the Ad Hoc controller
and matching system inactive. Active controller sessions, PTP sockets, socket-poll waits,
orphan send targets and excessive request/target counts reject. Request maps are
limited to 256 entries and each pending send to 255 targets. Buffer ranges are
validated against actual mapped PSP memory, including zero-length sends and receive
capacities of 64 KiB or more. Checkpoints remain local to this process and build.

## Remaining integration

Ordinary `__NetAdhocDoState` still deletes sockets and requests. Its serialization
version and all HLE syscall table indices are unchanged. Using its normal restore
path invalidates these checkpoints and cannot be used for live rollback.

Controller and matching thread lifetimes, PTP streams and polling
need explicit support before this component can be used in a Tekken match. Control
state cannot simply be read while host networking threads continue to mutate it.
The current rejection prevents treating that race as a supported snapshot.

Host timeout rebasing preserves a duration; deterministic replay still needs a
recorded delivery/timeout timeline. Inbound packets, buffer-too-small outcomes,
peer metadata, emulated syscall costs and changed outgoing packets require journal
integration. No live I/O may resume after a correction until all those effects and
the pre-replay recovery path are coordinated. Retaining sockets is only one part
of the restore contract.

## Tests

`AdhocPdpCheckpoint` in the C++ suite exercises the real HLE conversion functions
against mapped PSP RAM and the real PDP creation/deletion functions against local
UDP sockets. It checks address/capacity validation, timeout rebasing, logical flag
restoration, preservation of newly queued datagrams and rejection after slot reuse.
It also checks pending-request rebinding against kernel network waits.

The kernel-wait fixture exposed a stale-ID case: `getWaitID()` can retain the old
ID after `resumeFromWait()` clears the waiting status. Checkpoint validation now
uses `PSPThread::isWaitingFor()` and also verifies that every active kernel network
wait has a represented PDP request. Resumed and unrepresented waits reject.

Validation on October 15, 2026:

- Windows x64 Release app/headless and Debug unit-test targets built successfully.
- All 68 C++ tests passed, including the new checkpoint test.
- All 446 PSP regressions passed, with 0 failed and 0 missing, using the updated
  Release headless build and `test.py -g --graphics=software`.
- Android ARM64 normalDebug built successfully, version
  `rollback-pdp-research-20261015` / 1200402. APK signatures v1 and v2 verified.

The wait fixture creates real kernel thread/wait state and supplies pending-request
metadata directly. It validates rebinding and rejection, not execution of scheduled
socket callbacks after a full-machine restore. The UDP check uses the real HLE PDP
creator/deleter and confirms a packet is readable before restore and remains readable
afterward. That initial validation did not run prediction, correction replay or
an actual relay connection. The relay extension below adds local TCP coverage.

Evidence in the parent workspace:

- `work/rollback-pdp-checkpoint-focused-final.log`
- `work/rollback-pdp-checkpoint-all-tests.log`
- `work/rollback-pdp-checkpoint-psp-final.log`
- `work/rollback-pdp-checkpoint-debug-final.log`
- `work/rollback-pdp-checkpoint-release-final.log`
- `work/rollback-pdp-checkpoint-android-verified.log`
- `work/rollback-pdp-checkpoint-apk-signature.log`

These tests cover this component only. They do not establish corrected online
gameplay, controller/relay restoration, Android runtime parity, real peer RTT or
an active rollback overlay. See the validation log for each build's result.

Regression risk is concentrated in the new private network checkpoint API and its
generation invalidation calls. Normal networking does not call capture or restore;
the create/delete additions only invalidate experimental checkpoint tokens. The
existing relay routing, wire protocol, normal cleanup, saved-state format and game
ISO are preserved.

## Relay PDP transport lifetime

Relay capture records both the HLE socket identity and the relay client's session
slot/native TCP descriptor. A session must be allocated, idle, and neither dead nor
aborted. Capture and restore read the pinned dependency's `postoffice_mem.h` flags;
they do not call `pdp_is_dead`, peek, drain, reconnect, or copy the receive ring.
This dependency on its internal layout needs review when updating the submodule.

The relay receive ring, partial header/payload state and native TCP queue stay on
the live timeline. Restoring logical PSP state must not restore already consumed
packets or overwrite newly arrived packets. A future replay effect journal must
supply prior receives during resimulation; this component alone does not do so.

Every production PDP relay recovery attempt and session retirement now invalidates
checkpoint generations. Relay client initialization also invalidates them. Thus
reusing a fixed relay slot, handle pointer, or OS descriptor cannot revive an old
checkpoint. A failed recovery attempt invalidates conservatively as well.

Capture/restore also reject `friendFinderRunning` and initialized matching state,
including cases where the controller's initialized flag is already false. These
guards do not implement thread suspension or authorize online use.

The normal relay PDP creator now zero-initializes its internal socket record and
sets the buffer capacity, requested nonblocking flag and automatic-port flag,
matching the direct creator. Previously those fields and several timeout/alert
fields were uninitialized. Packet routing and the relay wire protocol are unchanged.

The extended `AdhocPdpCheckpoint` test uses two production relay PDP clients and an
ephemeral loopback TCP fixture which forwards the dependency's wire headers and
payloads. The HLE socket metadata is supplied by the test; it does not override the
production relay endpoint or exercise the full deployed relay server. Coverage:

- Already buffered and newly arriving packets survive logical restoration in order.
- A partial header stays in the OS queue, and a partial payload stays in the client
  receive ring with its cursor/counters unchanged.
- Buffer-too-small keeps the packet available; restoring again after consumption
  does not resurrect it.
- A pending receive rebinds to a real kernel wait with the same guest addresses.
- Busy, absent, dead, reconnected and unsupported background-thread states reject.
- An actual echo passes through both relay clients and the TCP forwarding fixture.
  Its measured RTT equals elapsed monotonic time and includes the fixture's 10 ms
  outbound and 15 ms return delays. No local input delay is fabricated. These
  metrics belong to a test-local collector, not the live gameplay overlay.

Normal savestate cleanup is unchanged. These checks do not cover a complete online
machine restore, scheduled callback replay, real server deployment, Android runtime
networking, prediction/corrections, or a live overlay publisher.

Relay extension validation on October 15, 2026: Windows x64 app/headless and Android
ARM64 normalDebug built; all 68 C++ tests and 446 PSP regressions passed. The focused
relay/checkpoint test also passed independently. Android version is
`rollback-relay-research-20261015` / 1200403; APK signatures v1 and v2 verified.
Object timestamps were checked against the final source, including the extended
peer-echo test. The V5 TEST 37 ISO hash still matches
`4747bab861c6082ffba4b1f74571e657e998f8646ee20e219ef8a748fbaf1c93`.

Evidence in the parent workspace: `work/rollback-relay-checkpoint-focused.log`,
`work/rollback-relay-checkpoint-all-tests.log`, `work/rollback-relay-checkpoint-psp.log`,
`work/rollback-relay-checkpoint-debug.log`, `work/rollback-relay-checkpoint-release.log`,
`work/rollback-relay-checkpoint-android.log`,
`work/rollback-relay-checkpoint-apk-signature.log`, and
`work/rollback-relay-checkpoint-build-times.json`.

The normal-networking regression risk in this extension is the relay PDP socket
initialization change. Generation invalidation affects only private experimental
checkpoints. Their relay validation depends on the pinned client's internal flags.
No public HLE entry, state-file format, game frame timing or combat data changed.
