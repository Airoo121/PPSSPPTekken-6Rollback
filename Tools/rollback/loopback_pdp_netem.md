# Owned PDP network fault fixture

`loopback_pdp_netem.py` forwards real UDP datagrams between exactly two owned
local PPSSPP instances. The emulators run without debugger pauses during fault
injection. The fixture uses a small PRO discovery implementation to advertise
separate loopback aliases; it does not modify guest memory, emulator code or UDP
payloads. This is test infrastructure, not a production lobby/relay server.

Configure both disposable instances with the server `127.0.0.1`, built-in server
disabled, direct PDP mode (`AdhocServerRelayMode=2`), UPnP disabled and port offset
zero. Start the fixture before entering Network. The two expected MACs must match
`getLocalMac()`: PPSSPP assigns a generated MAC when the instance ID exceeds 1,
even if an appended configuration contains another MAC. Use the game's actual
discovery product ID, which can differ from its disc ID. The current V5 TEST 37
disc reports ULUS10466 but logs into discovery as NPJH50184.

When another local task uses the default server, isolate this fixture with
`--control-host 127.0.0.2 --aliases 127.22.0.1,127.22.0.2` and configure only the
two owned instances to use that discovery address. Both options accept loopback
addresses only; MAC, game and sender checks are unchanged.

Example for the isolated Windows pair whose instance IDs are 1 and 2:

```powershell
python Tools/rollback/loopback_pdp_netem.py --macs 02:00:00:00:00:01,00:02:02:02:02:02 --game NPJH50184 --config faults.json --report netem-report.json --stop netem.stop --seconds 600
```

Start `faults.json` with `{}`. After both peers enter the verified active fight,
atomically replace it with a policy such as:

```json
{"delay_ms":20,"jitter_ms":5,"drop_every":0}
```

Delay is one-way and applied to each accepted datagram. Jitter cycles through
negative/zero/positive offsets and permits packet reordering. `drop_every` drops
every Nth accepted datagram in each direction (zero disables loss). Neither is a
random Internet model. Host scheduling may add delay beyond the policy; the
report records actual receive-to-forward durations and per-direction counts.
Changing policy affects new arrivals; already queued packets retain their due
times. Creating the stop file shuts down the fixture and its client connections.

The fixture accepts only loopback clients with the two configured MACs and the
specified game ID. Only configured PDP ports are forwarded (1 and 2 by default,
as used by this Tekken build); source port and advertised sender identity are
preserved. There is a 4096-packet queue bound. Leaving/rejoining a discovery group
retires its queued datagrams. This prevents cross-room delivery in the fixture;
it does not test the game's handling of stale packets crossing a room boundary.
Rejected sources, stale queues, overflows and control errors have separate counts.
No packet bodies or player names are included in reports.

Run the socket checks without PPSSPP:

```powershell
python -m unittest discover -s Tools/rollback -p test_loopback_pdp_netem.py -v
```

They verify bidirectional sender/payload preservation with measured delay,
deterministic jitter/loss, stale-room retirement, unknown-source rejection,
discovery identity checks, bounds and shutdown with active clients. The checks
use OS-selected high ports. Actual game ports below 1024 may require additional
binding privileges on some operating systems.

A game-level pass requires actual faulted traffic, both rollback sessions passing,
released checkpoints/inboxes, advancing clocks, and connected peers after the
faults. Idle forwarding or a recovered native timeout alone does not demonstrate
working rollback. A finite localhost result does not establish Android crossplay,
public direct/relay behavior, full-match/rematch behavior or sustained performance.
