#!/usr/bin/env python3
# Copyright (c) 2012- PPSSPP Project.
# This program is free software under the GNU GPL, version 2 or later.
"""Two-client loopback PRO discovery/PDP fault fixture (no emulator changes).

The discovery wire layout follows Core/HLE/proAdhoc.h. Only the specified game
ID and two explicitly configured locally owned MACs are accepted. Advertised loopback
aliases route actual UDP through this process; payloads are never interpreted or
changed. This is a test fixture, not a production discovery or relay server.
"""

import argparse
import asyncio
from collections import deque
from dataclasses import dataclass, field
import ipaddress
import json
from pathlib import Path
import socket
import time


@dataclass(frozen=True)
class Faults:
    delay_ms: float = 0
    jitter_ms: float = 0
    drop_every: int = 0

    def __post_init__(self):
        if not (0 <= self.delay_ms <= 5000 and 0 <= self.jitter_ms <= 1000):
            raise ValueError("Delay/jitter outside bounded fixture range")
        if not isinstance(self.drop_every, int) or not 0 <= self.drop_every <= 10000:
            raise ValueError("Invalid drop interval")

    def delay(self, sequence):
        # Deterministic jitter permits reordering; it does not promise FIFO.
        return max(0, self.delay_ms + (-1, 0, 1)[sequence % 3] * self.jitter_ms) / 1000


@dataclass
class Peer:
    writer: object
    address: str
    alias: str
    mac: bytes
    name: bytes
    group: bytes = b""
    generation: int = 0


@dataclass
class Stats:
    received: int = 0
    forwarded: int = 0
    dropped: int = 0
    rejected: int = 0
    stale: int = 0
    overflow: int = 0
    delayed: int = 0
    delay_total_ms: float = 0
    delay_max_ms: float = 0
    directions: dict = field(default_factory=dict)


class Datagram(asyncio.DatagramProtocol):
    def __init__(self, fixture, alias, port):
        self.fixture, self.alias, self.port = fixture, alias, port

    def datagram_received(self, data, source):
        self.fixture.receive(self.alias, self.port, data, source)

    def error_received(self, error):
        self.fixture.errors.append(type(error).__name__)


class Fixture:
    CONTROL_TIMEOUT_SECONDS = 30

    def __init__(self, macs, ports=(1, 2), aliases=("127.20.0.1", "127.20.0.2"), game=b"ULUS10466"):
        if len(macs) != 2 or len(set(macs)) != 2 or any(len(m) != 6 for m in macs):
            raise ValueError("Exactly two distinct owned MACs are required")
        if len(aliases) != 2 or len(set(aliases)) != 2:
            raise ValueError("Two distinct aliases are required")
        for alias in aliases:
            if not ipaddress.IPv4Address(alias).is_loopback:
                raise ValueError("Only loopback aliases are allowed")
        if not ports or len(set(ports)) != len(ports) or any(not 0 < p <= 65535 for p in ports):
            raise ValueError("Invalid PDP port set")
        if len(game) != 9 or not game.isalnum() or not game.isascii():
            raise ValueError("Expected a nine-byte ASCII discovery game ID")
        self.macs, self.ports, self.aliases = macs, ports, aliases
        self.game = game
        self.peers = {}
        self.udp = {}
        self.pending = set()
        self.faults = Faults()
        self.fault_generation = 0
        self.stats = Stats()
        self.errors = []
        self.server = None
        self.control_history = deque(maxlen=64)
        self.control_counts = {}

    def control_event(self, peer, kind, **detail):
        self.control_history.append(dict(time=round(time.monotonic(), 3),
            peer=self.macs.index(peer.mac) + 1, kind=kind, **detail))

    async def start(self, control_port=27312, control_host="127.0.0.1"):
        if not ipaddress.IPv4Address(control_host).is_loopback or control_host in self.aliases:
            raise ValueError("Control host must be a separate loopback address")
        loop = asyncio.get_running_loop()
        try:
            for alias in self.aliases:
                for port in self.ports:
                    transport, _ = await loop.create_datagram_endpoint(
                        lambda a=alias, p=port: Datagram(self, a, p), local_addr=(alias, port))
                    self.udp[alias, port] = transport
            self.server = await asyncio.start_server(self.control, control_host, control_port)
        except BaseException:
            await self.close()
            raise

    def join(self, peer, group):
        if peer.group or not group.rstrip(b"\0").isalnum():
            raise ValueError("Invalid group transition")
        members = [p for p in self.peers.values() if p.group == group]
        for other in members:
            other.writer.write(b"\2" + peer.name + peer.mac + socket.inet_aton(peer.alias))
            peer.writer.write(b"\2" + other.name + other.mac + socket.inet_aton(other.alias))
        peer.group = group
        peer.generation += 1
        peer.writer.write(b"\6" + (members[0].mac if members else peer.mac))

    def leave(self, peer):
        if peer.group:
            for other in self.peers.values():
                if other is not peer and other.group == peer.group:
                    other.writer.write(b"\3" + socket.inet_aton(peer.alias))
        peer.group = b""
        peer.generation += 1

    async def control(self, reader, writer):
        peer = None
        reason = "closed"
        last_control = time.monotonic()
        try:
            address = writer.get_extra_info("peername")[0]
            if not ipaddress.IPv4Address(address).is_loopback or address in self.aliases:
                raise ValueError("Unexpected client address")
            login = await asyncio.wait_for(reader.readexactly(144), 10)
            mac = login[1:7]
            if login[0] != 1 or mac not in self.macs or login[135:144] != self.game:
                raise ValueError(f"Unexpected login: opcode={login[0]}, mac={mac.hex(':')}, ownedMAC={mac in self.macs}, game={login[135:144]!r}")
            if mac in self.peers or any(p.address == address for p in self.peers.values()):
                raise ValueError("Duplicate client")
            peer = Peer(writer, address, self.aliases[self.macs.index(mac)], mac, login[7:135])
            self.peers[mac] = peer
            self.control_counts[self.macs.index(mac) + 1] = {}
            self.control_event(peer, "login")
            while True:
                opcode = (await asyncio.wait_for(reader.readexactly(1), self.CONTROL_TIMEOUT_SECONDS))[0]
                last_control = time.monotonic()
                counts = self.control_counts[self.macs.index(mac) + 1]
                counts[opcode] = counts.get(opcode, 0) + 1
                if opcode == 0:
                    continue
                if opcode == 2:
                    self.join(peer, await reader.readexactly(8))
                    self.control_event(peer, "join")
                elif opcode == 3:
                    self.leave(peer)
                    self.control_event(peer, "leave")
                elif opcode == 4 and not peer.group:
                    groups = {}
                    for other in self.peers.values():
                        if other.group:
                            groups.setdefault(other.group, other.mac)
                    for group, founder in groups.items():
                        writer.write(b"\4" + group + founder)
                    writer.write(b"\5")
                elif opcode == 7:
                    await reader.readexactly(64)  # Chat has no bearing on this fixture.
                else:
                    raise ValueError("Unsupported control transition")
                await writer.drain()
        except (asyncio.IncompleteReadError, ConnectionError, TimeoutError) as error:
            reason = type(error).__name__
        except ValueError as error:
            self.errors.append(str(error))
        finally:
            if peer:
                self.control_event(peer, "disconnect", reason=reason,
                    idleSeconds=round(time.monotonic() - last_control, 3))
                self.leave(peer)
                self.peers.pop(peer.mac, None)
            writer.close()
            await writer.wait_closed()

    def receive(self, alias, port, data, source):
        origin = next((p for p in self.peers.values() if p.address == source[0]), None)
        target = next((p for p in self.peers.values() if p.alias == alias), None)
        if (not origin or not target or origin is target or not origin.group or
                origin.group != target.group or source[1] not in self.ports):
            self.stats.rejected += 1
            return
        self.stats.received += 1
        key = f"{self.macs.index(origin.mac) + 1}->{self.macs.index(target.mac) + 1}"
        direction = self.stats.directions.setdefault(key, dict(received=0, forwarded=0, dropped=0))
        direction["received"] += 1
        sequence = direction["received"]
        faults = self.faults
        if faults.drop_every and sequence % faults.drop_every == 0:
            self.stats.dropped += 1
            direction["dropped"] += 1
            return
        if len(self.pending) >= 4096:
            self.stats.overflow += 1
            return
        accepted = time.monotonic()
        delay = faults.delay(sequence)
        token = (origin.generation, target.generation)
        handle = None

        def forward():
            self.pending.discard(handle)
            if (self.peers.get(origin.mac) is not origin or self.peers.get(target.mac) is not target or
                    token != (origin.generation, target.generation) or not origin.group or origin.group != target.group):
                self.stats.stale += 1
                return
            self.udp[origin.alias, source[1]].sendto(data, (target.address, port))
            elapsed = (time.monotonic() - accepted) * 1000
            self.stats.forwarded += 1
            direction["forwarded"] += 1
            self.stats.delayed += int(delay > 0)
            self.stats.delay_total_ms += elapsed
            self.stats.delay_max_ms = max(self.stats.delay_max_ms, elapsed)

        handle = asyncio.get_running_loop().call_later(delay, forward)
        self.pending.add(handle)

    def report(self):
        return dict(scope="Owned two-client loopback UDP fault fixture", faults=vars(self.faults),
            faultGeneration=self.fault_generation, stats=vars(self.stats), pending=len(self.pending),
            connected=len(self.peers), errors=self.errors[-20:],
            controlCounts=self.control_counts, controlHistory=list(self.control_history))

    async def close(self):
        if self.server:
            self.server.close()
        for handle in self.pending:
            handle.cancel()
        self.pending.clear()
        for peer in list(self.peers.values()):
            peer.writer.close()
        for transport in self.udp.values():
            transport.close()
        self.udp.clear()
        # Python 3.12 also waits for active clients. Close their writers first.
        if self.server:
            await self.server.wait_closed()


async def run(args):
    macs = tuple(bytes.fromhex(m.replace(":", "")) for m in args.macs.split(","))
    fixture = Fixture(macs, tuple(map(int, args.ports.split(","))),
        aliases=tuple(args.aliases.split(",")), game=args.game.encode("ascii"))
    await fixture.start(control_host=args.control_host)
    started = time.monotonic()
    last_config = None
    publication_skips = 0
    try:
        while time.monotonic() - started < args.seconds:
            if args.config and args.config.exists():
                # Atomic rename by the driver prevents partially applied fault policies.
                try:
                    raw = args.config.read_text()
                except PermissionError:
                    await asyncio.sleep(.005)
                    continue
                if raw != last_config:
                    fixture.faults = Faults(**json.loads(raw))
                    fixture.fault_generation += 1
                    last_config = raw
            report = fixture.report()
            report["publicationSkips"] = publication_skips
            if not await publish(args.report, report):
                publication_skips += 1
            if args.stop and args.stop.exists():
                break
            await asyncio.sleep(.05)
    finally:
        await fixture.close()
        report = fixture.report()
        report["publicationSkips"] = publication_skips
        if not await publish(args.report, report):
            raise PermissionError("Final fixture report remained locked after retrying publication")


async def publish(destination, report):
    temporary = destination.with_suffix(".tmp")
    temporary.write_text(json.dumps(report, indent=2) + "\n")
    for attempt in range(50):
        try:
            temporary.replace(destination)
            return True
        except PermissionError:
            # Windows readers may briefly hold a handle without FILE_SHARE_DELETE.
            # Yield so UDP delivery continues while retrying the atomic publication.
            if attempt == 49:
                # Continue forwarding; the next report replaces this temporary file.
                # Final publication is required by run().
                return False
            await asyncio.sleep(.02)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--macs", required=True, help="Two owned MACs, comma separated")
    parser.add_argument("--game", required=True, help="Exact nine-byte discovery game ID")
    parser.add_argument("--ports", default="1,2")
    parser.add_argument("--control-host", default="127.0.0.1", help="Loopback discovery bind address")
    parser.add_argument("--aliases", default="127.20.0.1,127.20.0.2", help="Two separate loopback PDP aliases")
    parser.add_argument("--config", type=Path)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--stop", type=Path)
    parser.add_argument("--seconds", type=int, default=600)
    arguments = parser.parse_args()
    if not 1 <= arguments.seconds <= 1800:
        parser.error("Fixture duration must be 1..1800 seconds")
    asyncio.run(run(arguments))
