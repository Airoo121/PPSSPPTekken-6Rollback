# Native peer audit

The opt-in continuous Tekken 6 experiment records a bounded host-side audit at
the verified native readiness cut after completed input updates. It samples every
30th native wire sequence, retaining 32 samples. Each sample contains
the seven wire-carried input words for each player and the two raw 0x930-byte
fighter blocks at 0x08C07860/0x08C08190. Input sequence S labels the pair just
consumed; the fighter bytes are observed at the next readiness cut (S+1).

GGPO replay overwrites earlier speculative samples for the same native sequence. Reports
mark samples comparable only when their input frame belongs to the confirmed
prefix. Literal-reference replay does not change this audit; its full local RAM,
register and tick comparison remains separate. Captures read on the CPU owner,
write no guest state and request no debugger pause. Audits are not serialized into
savestates and do not add traffic to the game's network protocol.

After both owned sessions finish and release their resources:

```powershell
python Tools/rollback/compare_native_peers.py node1/native-pdp-replay.json node2/native-pdp-replay.json --output peer-comparison.json
```

The tool requires opposite native player roles, completed sessions, released
checkpoints/inboxes, no capture errors and at least ten common confirmed samples.
It aligns by native sequence, checking each sample's sequence against its local
origin plus frame. Local GGPO frame zero can differ between peers, and matching
local frame numbers alone do not identify the same consumed native inputs.
Wall time and screenshot order are never used. Both blocks use
native P1/P2 order, rather than local-player-first order. Inputs include only the
wire-carried words; peer-local analog extensions are excluded from that input
projection because the native remote record does not carry them.

For an original-networking baseline, add `--tekken6-rollback-audit-only` to the
explicit `--tekken6-rollback-core-probe=FILE` launch on each owned localhost
instance. The flag requires the report option, is not saved in settings, and
does not enable a production mode. This path installs only the verified readiness
observer, warms up 120 native inputs, reads the native pair before consumption,
and samples fighters at the next cut for 600 updates. It creates no GGPO session,
checkpoint, input inbox or shadow manager, and never overrides native readiness.
An invalid cut marks the audit failed and removes observation while allowing the
native game to continue. Both reports must use the same baseline/rollback mode.

Version 2 reports expose completed/confirmed audit frame counts independently
of GGPO counters, which remain zero for the baseline. They also record changes
in the observed fighter-clock words at 0x440 while the native input sequence is
unchanged. Replay intervals are excluded from that live-wait diagnostic. This
helps investigate whether the readiness boundary captures all fighter progress;
it is not a validated gameplay checksum or an automatic synchronization repair.

All fighter bytes are compared without masks. The report shows input mismatches,
raw block mismatches, the most frequent differing word offsets and representative
values. It additionally identifies the already inspected move counter (0xC4),
move pointer (0x108), and fighter clock (0x440). Agreement in these three fields
does not turn other differences into a pass. A raw mismatch can involve local
pointers or metadata as well as gameplay state; investigate its native readers
and writers before choosing a canonical projection. There is no automatic repair.

This is a sampled diagnostic, not an exhaustive state checksum or production
peer negotiation/desync protocol. It does not compare every input frame, unrelated
game objects or the complete shared simulation. A report of `equal_raw_samples`
establishes equality only for its listed samples and fields. `mismatch` and
`invalid` both return a failing exit code and preserve the reason in the JSON.

Checks for alignment, mismatched inputs, unmasked unknown fields, malformed or
unconfirmed samples, incomplete sessions and player roles:

```powershell
python -m unittest discover -s Tools/rollback -p test_compare_native_peers.py -v
```

The bounded correctionHeadClocks arrays contain [nativeHeadSequence,
P1BeforeRestore, P1AtCorrectedHead, P2BeforeRestore, P2AtCorrectedHead]. They
measure the observed 0x440 words at the same correction head before restoration
and after catching up, before the independent literal reference replay. Equality
only rules out a change to these words across that correction; it does not prove
cross-peer synchronization or equality of the complete simulation.

Writer audit: the signature-checked execution observer at 0x088D2444 records
visits before the nested fighter counter increment. Static instructions establish
S5 = S4 + 0x3D4 and a load/increment/store at S5 + 0x6C, hence fighter +0x440.
The observer additionally requires S4 to equal a known player block and verifies
S5 at runtime. It never changes registers, memory or the branch outcome.
fighterWriterVisits contains live/replay visit counts. fighterWriterSamples is
bounded to 128 rows: [P1NativeSequence, P2NativeSequence, fighterAddress,
counterBeforeIncrement, cachedNativeReady, cumulativeHoldCalls]. Rollback rows
are the first live visit after the hold-call count changes; baseline rows are
ordinary live visits. Association with a previous hold is not alone proof that
an update was forbidden: inspect readiness and sequence transitions as well.

The continuous research report now marks simulationCompletionRequired and records
simulationAdmitted, simulationDeferred, simulationZeroArguments and the
[live, replay] simulationLiveReplay counts. A zero argument is not itself an
online wait. A staged scene ticket permits one complete scene call; frame commit
waits for its use. These counters help detect skipped or repeated scene updates.
They do not establish prediction, correction correctness or a full match pass.
Existing comparison still requires completed proof reports and compares all bytes.
The v124/v125 simulation-prefix-diagnostic.json files are explicitly incomplete
field diagnostics; they do not bypass the strict comparator's completion guard.

The continuous input wait diagnostics count readiness polls, not elapsed frames
or milliseconds. `continuousInputAvailabilityPolls` has four bins: neither input,
local only, remote only, both. It observes live cuts after timeline creation;
replay cuts are excluded. `continuousSceneWaitPolls` counts pending scene tickets,
and the commit/prepare lease wait counters distinguish host lock contention.
`continuousNetworkWaitPolls` counts non-quiescent native PDP requests before new
frame preparation. Its `continuousNetworkWaitWithLocalOnlyPolls` subset identifies
polls where a real local record exists but native network activity prevents
preparation while the remote record is absent. These observations help choose
between earlier input capture and checkpoint/I/O changes; none proves prediction.

`sceneOrder` is a bounded live event trace (at most 256 rows), armed by the first
pending scene ticket with local input available and remote input absent. Each row
contains [event, P1Sequence, P2Sequence, preparedFrame, pendingSceneTicket,
nativeReady, P1Producer, P2Producer, PC, RA, activeShadowTransaction]. Events are
1 for readiness inspection, 2 after successful shadow consumption, 3 before
scene admission, and 4 at the online caller's consumed-pair readiness check.
Repeated readiness polls with unchanged sequence/readiness are
collapsed. Replay is excluded. This trace records ordering without changing
guest instructions, registers or scheduling; scene admission remains experimental.

`consumedSceneReadyBypasses` counts zero branch results changed to one at the
signature-checked online scene caller, only while a pending ticket's pair has
been consumed by both players. The input manager's cached readiness is unchanged.
This is an experimental scheduling change and requires correction/replay testing.

On a continuous literal-reference mismatch, `differentRamWords` counts every
differing 32-bit word in the compared 24 MiB region. `ramDifferences` retains its
first 64 entries with address, recorded and replayed values: `recorded` is the corrected GGPO
head and `replayed` is the independent literal-input reference at the same head.
These fields diagnose a failed equality check; all bytes remain part of that check.

`recoverySendSelections` counts experimental selections of an older retained
native send window at the prediction limit. The continuous probe uses the former
fighter-writer observer slot for this signature-checked sender cut; its
`fighterClockWriterObserver` flag is false. The pure native baseline still has
the writer observer enabled. Sampled fighter blocks and clock fields are retained
in both modes. Sender selection is based on guest queue/counter state so replay
must reproduce it under the same strict reference checks.

`nativeAnimationDiagnostic` describes the TEST 37 native countdown/controller
candidate words (+0x414, +0x8E4 and +0x8E8) identified by native-only writer and
MOTA 4/5 binding traces. Its `candidateWords` list labels these differences;
`unclassifiedWordCount` counts distinct player/offset pairs outside that set.
Both use the complete difference collection, including words below the 64-row
display limit. `onlyCandidateWordDifferences` is false when there are no
differences or any unclassified word. This is diagnostic metadata: every word
still participates in raw equality, input mismatches remain failures, and the
CLI still returns failure for any raw mismatch. It certifies neither
presentation-only behavior nor complete gameplay state equality.
