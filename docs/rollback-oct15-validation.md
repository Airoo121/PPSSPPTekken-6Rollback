# Rollback research validation, October 15, 2026

This branch still does **not** provide playable online rollback. The changes below
add bounded offline restoration and the requested network statistics display.
Existing Ad Hoc packet relay code and the V5 ISO are unchanged.

## Implemented

- Frame-indexed in-process snapshot storage with exact 4096-byte page sharing,
  bounded retained payload/count, independent restore, and explicit branch discard.
- Offline `replay.checkpointHistory` debugger API with stopped/headless/WLAN-off/
  hardcore-off guards, reusable scratch storage and failed-restore rejection.
- Supplementary native ATRAC3/ATRAC3+ decoder checkpoints. Ordinary savestates
  recreate decoders without their synthesis history; the offline history path now
  restores independent decoder copies after loading the serialized state.
- Shared Windows/Android one-line `PING | DELAY | ROLLBACK` display and per-game
  **Show rollback network statistics** setting under Networking.
- Host-side metrics with monotonic peer echo RTT, applied local input frame
  differences and completed correction depths. Stale, duplicate and wrong-session
  data cannot overwrite a current measurement. No production session publishes
  these metrics yet. See [integration contract](rollback-network-overlay.md).

No game moves, frame timing, damage, ISO patches or native Ad Hoc transport behavior
are changed. Saved-state serialization versions and ordinary audio restore
semantics remain unchanged.

## Verification

| Check | Result | Scope |
|---|---|---|
| Windows x64 Release app and headless builds | Passed | MSBuild, Windows/PPSSPP.sln |
| Windows x64 Debug C++ suite | 67 passed | Includes snapshot, audio clone, metrics, input history and effect journal tests |
| PSP regression suite | 446 passed, 0 failed, 0 missing | `test.py -g --graphics=software`, Release headless |
| Android normalDebug ARM64 build | Passed | APK signatures v1/v2 verified; version rollback-research-20261015 |
| Native audio clone tests | Passed | AT3+ mono/stereo and AT3 mono fixture PCM remains identical after independent clone/restore and destruction of original objects |
| Local UDP forwarding experiment | Passed | Peer echo RTT 53 ms and 109 ms with two different injected forwarding delays; includes both legs and peer processing |
| Windows offline Practice correction | Passed | 9 retained states restored in nonsequential order; 8 deliberately wrong updates replaced by recorded correct inputs |

The final Practice experiment compared all 24 MiB of user RAM, with JIT replacements
removed for reads, plus PC, emulated ticks and time at each sampled battle boundary.
The earlier audio mismatch was an 8192-byte `AtracDecode` buffer at 0x092D1A30;
it now matches without excluding or masking that memory. The run used a copied
preexisting Practice savestate with WLAN/cheats/SAS threading disabled and an
isolated headless process. It is **not** a fresh-boot validation of every TEST 37
feature or every emulator subsystem.

Evidence is in the parent workspace:

- `work/rollback-snapshot-20261015-200816/result.json`
- `work/rollback-metrics-all-tests.log`
- `work/rollback-metrics-psp-tests.log`
- `work/rollback-metrics-udp-result.log`
- `work/rollback-metrics-windows-release.log`
- `work/rollback-metrics-windows-debug-retry.log`
- `work/rollback-metrics-android.log`
- Reproduction scripts `work/verify-rollback-snapshot-history.ps1` and
  `work/verify-rollback-metrics-udp.cpp`.

## Memory and timing limits

Nine retained states contained 323,107,503 serialized bytes in total. Their shared
page payload used 41,377,792 bytes (39.46 MiB), plus 1,262,192 bytes of page tables,
53,861,700 bytes of scratch capacity, allocator overhead and native decoder copies.
The 128 MiB page budget does not cap the whole process or those extra allocations.

Observed captures took 11.20–61.06 ms (mean 26.16 ms); restores took
20.30–110.71 ms (mean 40.74 ms). These are diagnostic wall times on this Windows
machine under other build/test load. They exceed a reliable 60 FPS rollback budget
and are not an Android benchmark or proof of real-time correction performance.

## Remaining work and regression risks

Online integration still needs restorable logical Ad Hoc sockets and pending kernel
waits, host transport lifetime separation, deterministic effect delivery, verified
game input/frame integration, prediction/catch-up scheduling, compatibility handshake,
desync recovery and presentation/audio suppression. Ordinary Ad Hoc savestate
loading still tears down sockets and must not be used in a live rollback match.

The overlay cannot display real online values until that session controller calls
its measurement APIs. The localhost forwarder is not the production relay service.
No Android device was connected for runtime testing, so Windows/Android deterministic
parity, crossplay, online RTT accuracy, layout on a phone, rematches and disconnect
recovery remain unverified.

The new native audio copy path touches decoder internals and may need more coverage
for other formats or games. It is called only by the guarded offline history API;
unsupported decoders reject capture. The shared UI/config additions are inactive
without an explicit, live rollback metrics session. These limits must remain in
place until the remaining acceptance gates pass.
