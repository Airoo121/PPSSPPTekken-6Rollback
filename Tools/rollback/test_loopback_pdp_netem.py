#!/usr/bin/env python3
# Copyright (c) 2012- PPSSPP Project.
# This program is free software under the GNU GPL, version 2 or later.
"""Real loopback socket checks for the isolated UDP fault fixture."""

import asyncio
import socket
import time
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

from loopback_pdp_netem import Faults, Fixture, publish


class FixtureTest(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.macs = (bytes.fromhex("020000000001"), bytes.fromhex("020000000002"))
        self.sockets = []
        # Let the OS choose a port, then bind the second peer and proxy aliases
        # to the same number on their distinct loopback addresses.
        for address in ("127.21.0.1", "127.21.0.2"):
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.setblocking(False)
            sock.bind((address, 0 if not self.sockets else self.port))
            self.sockets.append(sock)
            self.port = sock.getsockname()[1]
        self.fixture = Fixture(self.macs, (self.port,))
        self.control_host = "127.0.0.2"
        await self.fixture.start(0, self.control_host)
        self.readers, self.writers = [], []
        control_port = self.fixture.server.sockets[0].getsockname()[1]
        for index, address in enumerate(("127.21.0.1", "127.21.0.2")):
            reader, writer = await asyncio.open_connection(self.control_host, control_port, local_addr=(address, 0))
            self.readers.append(reader)
            self.writers.append(writer)
            login = b"\1" + self.macs[index] + bytes(128) + b"ULUS10466"
            writer.write(login[:8]); await writer.drain()
            await asyncio.sleep(.005)
            writer.write(login[8:]); await writer.drain()
        await asyncio.sleep(.02)
        await self.join_pair()

    async def join_pair(self):
        for index in range(2):
            self.writers[index].write(b"\2BTLOBBY\0")
            await self.writers[index].drain()
            if index == 0:
                self.assertEqual(await self.readers[0].readexactly(7), b"\6" + self.macs[0])
            else:
                connection = await self.readers[0].readexactly(139)
                self.assertEqual(connection[-4:], socket.inet_aton(self.fixture.aliases[1]))
                await self.readers[1].readexactly(139)
                self.assertEqual(await self.readers[1].readexactly(7), b"\6" + self.macs[0])

    async def asyncTearDown(self):
        for writer in self.writers:
            writer.close()
            await writer.wait_closed()
        await asyncio.sleep(.01)
        await self.fixture.close()
        for sock in self.sockets:
            sock.close()

    async def send(self, index, payload):
        target = (self.fixture.aliases[1-index], self.port)
        await asyncio.get_running_loop().sock_sendto(self.sockets[index], payload, target)

    async def receive(self, index, timeout=.3):
        return await asyncio.wait_for(asyncio.get_running_loop().sock_recvfrom(self.sockets[index], 65535), timeout)

    async def test_delayed_payload_and_sender_both_directions(self):
        self.fixture.faults = Faults(delay_ms=40)
        for origin in range(2):
            payload = bytes(range(256)) + b"\0unchanged"
            started = time.monotonic()
            await self.send(origin, payload)
            data, source = await self.receive(1-origin)
            self.assertGreaterEqual(time.monotonic() - started, .035)
            self.assertEqual(data, payload)
            self.assertEqual(source, (self.fixture.aliases[origin], self.port))
        self.assertEqual(self.fixture.stats.forwarded, 2)
        self.assertEqual(self.fixture.stats.delayed, 2)
        self.assertEqual(len(self.fixture.stats.directions), 2)

    async def test_loss_and_jitter_are_observed(self):
        self.fixture.faults = Faults(delay_ms=30, jitter_ms=10, drop_every=2)
        for payload in (b"one", b"drop", b"three"):
            await self.send(0, payload)
        received = {(await self.receive(1))[0], (await self.receive(1))[0]}
        self.assertEqual(received, {b"one", b"three"})
        with self.assertRaises(TimeoutError):
            await self.receive(1, .06)
        self.assertEqual(self.fixture.stats.dropped, 1)
        self.assertEqual(self.fixture.stats.forwarded, 2)

    async def test_old_group_queue_is_retired(self):
        self.fixture.faults = Faults(delay_ms=70)
        await self.send(0, b"old-room")
        await asyncio.sleep(.01)
        self.writers[0].write(b"\3")
        await self.writers[0].drain()
        self.assertEqual((await self.readers[1].readexactly(5))[0], 3)
        self.writers[0].write(b"\2BTLOBBY\0")
        await self.writers[0].drain()
        await self.readers[1].readexactly(139)
        await self.readers[0].readexactly(146)
        with self.assertRaises(TimeoutError):
            await self.receive(1, .12)
        self.assertEqual(self.fixture.stats.stale, 1)
        await self.send(0, b"fresh-room")
        self.assertEqual((await self.receive(1))[0], b"fresh-room")

    async def test_unregistered_source_cannot_forward(self):
        alien = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            alien.bind(("127.21.0.3", 0))
            alien.sendto(b"unowned", (self.fixture.aliases[1], self.port))
            with self.assertRaises(TimeoutError):
                await self.receive(1, .06)
            self.assertEqual(self.fixture.stats.rejected, 1)
        finally:
            alien.close()

    async def test_discovery_rejects_wrong_game_or_mac(self):
        port = self.fixture.server.sockets[0].getsockname()[1]
        for mac, game in ((self.macs[0], b"ULUS00000"), (bytes(6), b"ULUS10466")):
            reader, writer = await asyncio.open_connection(self.control_host, port, local_addr=("127.21.0.3", 0))
            try:
                writer.write(b"\1" + mac + bytes(128) + game)
                await writer.drain()
                self.assertEqual(await asyncio.wait_for(reader.read(1), .3), b"")
            finally:
                writer.close()
                await writer.wait_closed()
        self.assertEqual(len(self.fixture.peers), 2)
        self.assertEqual(len(self.fixture.errors), 2)

    async def test_shutdown_closes_live_clients(self):
        await asyncio.wait_for(self.fixture.close(), .5)
        self.assertTrue(all(writer.is_closing() for writer in self.writers) or not self.fixture.peers)

    async def test_control_timeout_is_recorded_separately_from_identity_errors(self):
        self.fixture.CONTROL_TIMEOUT_SECONDS = .05
        for writer in self.writers:
            writer.write(b"\0")
            await writer.drain()
        await asyncio.sleep(.15)
        report = self.fixture.report()
        timed_out = [e for e in report['controlHistory'] if e['kind'] == 'disconnect']
        self.assertEqual(len(timed_out), 2)
        self.assertTrue(all(e['reason'] == 'TimeoutError' and e['idleSeconds'] >= .045 for e in timed_out))
        self.assertEqual(report['controlCounts'], {1: {2: 1, 0: 1}, 2: {2: 1, 0: 1}})
        self.assertEqual(report['errors'], [])


class PublicationTest(unittest.IsolatedAsyncioTestCase):
    async def test_invalid_control_host_opens_no_sockets(self):
        fixture = Fixture((bytes(6), bytes([1])*6))
        for host in ("192.168.1.1", fixture.aliases[0]):
            with self.assertRaises(ValueError):
                await fixture.start(0, host)
            self.assertIsNone(fixture.server)
            self.assertFalse(fixture.udp)

    async def test_transient_lock_recovers_and_yields(self):
        with TemporaryDirectory() as directory:
            destination = Path(directory) / "report.json"
            destination.write_text('{"old": true}')
            replace = Path.replace
            yielded = asyncio.Event()
            async def companion():
                await asyncio.sleep(.01)
                yielded.set()
            def locked_then_replace(path, target):
                if not yielded.is_set():
                    self.assertIn("old", destination.read_text())
                    raise PermissionError("Reader holds the old report")
                return replace(path, target)
            with patch.object(Path, "replace", locked_then_replace):
                result, _ = await asyncio.gather(publish(destination, {"new": True}), companion())
            self.assertTrue(result)
            self.assertIn("new", destination.read_text())
            self.assertFalse(destination.with_suffix(".tmp").exists())

    async def test_persistent_lock_keeps_previous_report(self):
        with TemporaryDirectory() as directory:
            destination = Path(directory) / "report.json"
            destination.write_text('{"old": true}')
            with patch.object(Path, "replace", side_effect=PermissionError("Locked")):
                self.assertFalse(await publish(destination, {"new": True}))
            self.assertEqual(destination.read_text(), '{"old": true}')
            self.assertTrue(await publish(destination, {"recovered": True}))
            self.assertIn("recovered", destination.read_text())


class BoundsTest(unittest.TestCase):
    def test_external_alias_and_unbounded_faults_rejected(self):
        macs = (bytes(6), bytes([1])*6)
        with self.assertRaises(ValueError):
            Fixture(macs, aliases=("192.168.1.1", "127.20.0.2"))
        for kwargs in (dict(delay_ms=-1), dict(delay_ms=5001), dict(jitter_ms=float("nan")), dict(drop_every=1.5)):
            with self.assertRaises(ValueError):
                Faults(**kwargs)


if __name__ == "__main__":
    unittest.main()
