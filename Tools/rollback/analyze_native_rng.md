# Native RNG trace analysis

This checks arithmetic in a read-only TEST 37 capture. It does not synchronize a
seed, alter an emulator, classify a field as harmless, authorize round handover,
or replace `compare_native_peers.py`. A consistent trace is not a gameplay pass.

Run against a captured log:

```text
python Tools/rollback/analyze_native_rng.py app.log --output rng-analysis.json
```

The tool accepts `FACIALRNG` log-only breakpoint records at these verified PCs:

| Event | PC | Recorded values |
| --- | --- | --- |
| BEFORE | `08B7B618` | CTX, K0, UID, FIGHTER, RETURN, LO, HI |
| AFTER | `08B7B664` | CTX, K0, UID, FIGHTER, RETURN, LO, HI |
| OUTPUT | `08B7B678` | K0, FIGHTER, RETURN, VALUE |
| SEED | `08B7B5E4` | CTX, K0, UID, VALUE, RETURN |
| COUNTER | `088EEB18` or `088EEB90` | K0, FIGHTER, VALUE, RANGE, BASE |

Values use exactly eight hexadecimal digits. FIGHTER is the inherited `s1`
value in the RNG function and the target `s1` at the counter store. K0 and UID
identify the observed thread; CTX is the pointer returned by `08B793A4`. BEFORE
and AFTER use the saved outer caller at `[sp+4]`. OUTPUT uses restored `ra`.

The selected RNG caller must lie within `088EEA00..088EF000`. For each recorded
call, the tool requires the same context, thread, entity and caller, then checks
the 64-bit recurrence `next = state * 5851F42D4C957F2D + 1` modulo `2^64` and the
returned high word with bit 31 cleared. This does not require adjacent calls to
share a state: other untraced callers can advance the generator between them.

Counter initialization for the two actual fighter addresses additionally needs
an output from that same entity/thread and exact initializer return site. It
checks `(output % range + base) mod 2^32`, with the native zero-range case handled
without an RNG output. Other entities' RNG arithmetic is still checked, but
their outputs cannot supply a fighter's counter. Seed records are observations;
they do not prove what happened during uncaptured boot code.

Malformed records, wrong sites, incomplete calls, duplicate or ambiguous pending
initializations, mismatched identities and arithmetic differences produce
`status=invalid` and a nonzero CLI exit. Positive captures produce
`status=consistent_recorded_arithmetic`; they make no peer-equality claim.
Logs without the entity/thread identity fields are rejected. Preserve their
original results and obtain a new capture rather than filling in identities.

These PCs and register roles are specific to the locally verified TEST 37 image.
The tool does not authenticate a log or establish that its binary has this
profile. The capture harness must independently verify the owned process, image,
sites and native-audit result. Full raw peer comparison remains unchanged.
