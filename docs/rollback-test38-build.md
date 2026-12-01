# Tekken 6 Rollback Test 38

Experimental Android/Windows candidate for repeated stutters after rollback.
Native engine revision: `b465c221eb00d29c587d5bbfbf794a64abcd0aaf`.

## Change

The native input-wait pacer now rebases its host-time origin after a correction
and its independent reference have agreed and returned to live I/O. Previously
it could count the host time spent replaying as fresh native timer catch-up
debt when waiting at the same input sequence.

This does not skip recorded controller samples, alter PSP clocks, bypass
verification, change gameplay inputs, or change the 1F local input delay.
Real network waits still let native timers catch up, and readable sockets wake
immediately. The report adds `nativePollReplayRebases` to confirm execution.

## Checks and limits

95 Release unit tests, 95 Debug unit tests and 446 PSP tests passed. Tests cover
a simulated 2.5-second replay pause, repeated same-sequence returns, real
network waiting after the rebase, socket wakeup, and counter wrap.
The universal APK has verified v1/v2 signatures.

Live Android-to-Android FPS benefit, round/rematch behavior and disconnect
recovery are pending for this candidate. This is not a confirmed stutter fix.
It does not remove the cost of replaying an already-recorded long wait tail.
Earlier correction disagreements and freezes remain under investigation.
The pacing change can affect native retransmission timing after a correction;
the live comparison must include continued input delivery and later rounds.

## Downloads and source

[Test 38 release](https://github.com/Airoo121/PPSSPP-Tekken-6-Rollback/releases/tag/rollback-test-38)

Android: package `org.ppsspp.ppsspp.rollbacktest`, version code `1200518`,
label **Tekken 6 Rollback Test 38**, ARM64/ARMv7/x86-64.
It updates the separate rollback test app and does not replace the official app.
Windows: x64 ZIP; extract it completely and keep assets beside the EXE.

Use matching Test 38 peers with the same ISO and relay settings; enable
Experimental Rollback and start fresh without loading a savestate.
The verified game profile remains Tekken 6 USA (ULUS10466).

For the project build setup and source provenance approach, see the
[Test 37 build guide](rollback-test37-build.md). For Android use
`./gradlew --init-script android/rollback-test38.init.gradle assembleNormalOptimized`
(or `gradlew.bat` on Windows).
