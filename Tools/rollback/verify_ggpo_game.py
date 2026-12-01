#!/usr/bin/env python3
"""GPL-2.0-or-later. Isolated GGPO callbacks -> real offline Tekken 6 replay.

Requires websocket-client, a freshly built UnitTest and PPSSPPHeadless, an owned
ULUS10466 Practice state, a copied source memstick, and captured 28-byte inputs.
Never attaches to an interactive emulator. This is not a live network test.
"""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import queue
import shutil
import struct
import subprocess
import threading
import time

import websocket


def main():
    if not __debug__:
        raise RuntimeError("Run this verification without Python -O")
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("executable", "unit-test", "iso", "initial-state", "source-memstick", "input-records", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--deferred", action="store_true", help="Execute frames between prepare/commit calls without advance callbacks")
    parser.add_argument("--input-delay", type=int, choices=(0, 1), default=0,
                        help="Verify native sample mapping with this fixed added delay")
    args = parser.parse_args()
    for name in ("executable", "unit_test", "iso", "initial_state", "input_records"):
        if not getattr(args, name).is_file():
            parser.error("Missing input file: " + str(getattr(args, name)))
    if not args.source_memstick.is_dir():
        parser.error("Source memory stick is not a directory")
    args.output.mkdir(parents=True, exist_ok=False)
    out = args.output.resolve()
    memstick = out / "memstick"
    shutil.copytree(args.source_memstick, memstick)
    config = out / "test.ini"
    config.write_text("[Network]\nEnableWlan=False\nEnableUPnP=False\n[SystemParam]\nPSPModel=0\n[CPU]\nSeparateSASThread=False\n[General]\nEnableCheats=False\n")
    exe = args.executable.resolve()
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    log = open(out / "headless.log", "w", encoding="utf-8")
    stdout = open(out / "headless-stdout.log", "w", encoding="utf-8")
    process = subprocess.Popen([str(exe), "--debugger=0", "--graphics=vulkan", "--timeout-wall=180", "--log", "--loglevel=3",
                                "--memstick=" + str(memstick), "--appendconfig=" + str(config),
                                "--state=" + str(args.initial_state.resolve()), str(args.iso.resolve())],
                               cwd=exe.parent, stdout=stdout, stderr=log, creationflags=flags)
    ws = None
    bridge = None
    bridge_lines = None
    bridge_log = open(out / "bridge.log", "w", encoding="utf-8")
    bridge_error = open(out / "bridge-stderr.log", "w", encoding="utf-8")
    ticket = 0
    captures = {}
    next_id = 1
    game_frame = 0
    first = 0
    capture_ms, restore_ms = [], []
    prepared_frame = None

    def request(event, **fields):
        nonlocal ticket
        ticket += 1
        key = "ggpo-game-" + str(ticket)
        ws.send(json.dumps(dict(fields, event=event, ticket=key)))
        while True:
            reply = json.loads(ws.recv())
            if reply.get("ticket") != key:
                continue
            if reply["event"] == "error":
                raise RuntimeError(reply.get("message"))
            return reply

    def wait_cut(pc, previous=-1):
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            status = request("cpu.status")
            if status["stepping"] and status["pc"] == pc and status["ticks"] > previous:
                return status
        raise RuntimeError("No next verified input boundary")

    def next_cut():
        previous = request("cpu.status")["ticks"]
        request("cpu.resume")
        return wait_cut(0x088AA0FC, previous)

    def configure_input():
        return request("replay.tekken6Input", action="configure", slot=1, tag=0, predictionLimit=0)

    def history(action, **fields):
        return request("replay.checkpointHistory", action=action, **fields)

    def fingerprint():
        status = request("cpu.status")
        assert status["stepping"] and status["pc"] == 0x088AA0FC
        ram = []
        for chunk in range(24):
            data = base64.b64decode(request("memory.read", address=0x08800000 + chunk * 0x100000, size=0x100000, replacements=False)["base64"])
            assert len(data) == 0x100000
            ram.append(hashlib.sha256(data).hexdigest())
        regs = request("cpu.getAllRegs")["categories"]
        fighters = []
        for address in (0x08C07860, 0x08C08190):
            data = base64.b64decode(request("memory.read", address=address, size=512, replacements=False)["base64"])
            assert len(data) == 512
            fighters.append(hashlib.sha256(data).hexdigest())
        return dict(ticks=status["ticks"], pc=status["pc"], us=status["us"], ram=ram,
                    registers=[r["uintValues"] for r in regs], fighters=fighters)

    def start_bridge():
        nonlocal bridge, bridge_lines
        bridge = subprocess.Popen([str(args.unit_test.resolve()), "--ggpo-replay-bridge"], cwd=exe.parent,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=bridge_error,
                                  text=True, bufsize=1, creationflags=flags)
        bridge_lines = queue.Queue()
        def read_bridge(pipe, messages):
            for line in pipe:
                messages.put(line)
            messages.put(None)
        threading.Thread(target=read_bridge, args=(bridge.stdout, bridge_lines), daemon=True).start()
        result = command(("INITD" if args.deferred else "INIT") + " %d 2 8 %d" % (first, args.input_delay))
        if args.input_delay:
            assert command("SEED_NATIVE")[0] == 0
        return result

    def command(text):
        nonlocal next_id, game_frame, bridge, prepared_frame
        prepared_frame = None
        bridge_log.write("> " + text + "\n")
        bridge.stdin.write(text + "\n")
        bridge.stdin.flush()
        while True:
            raw = bridge_lines.get(timeout=12)
            line = raw.strip() if raw else ""
            if not line:
                raise RuntimeError("GGPO bridge exited before response")
            bridge_log.write("< " + line + "\n")
            bridge_log.flush()
            fields = line.split()
            if fields[:2] == ["GGPO", "RESULT"]:
                result = list(map(int, fields[2:]))
                if result[0] not in (0, 1) and not (text == "PREPARE NONE" and result[0] == 2):
                    raise RuntimeError("GGPO operation failed: " + line)
                return result
            if fields[:2] == ["GGPO", "PREPARED"]:
                assert args.deferred
                prepared_frame = dict(id=int(fields[2]), frame=int(fields[3]), replay=bool(int(fields[4])),
                                      p1=bytes.fromhex(fields[5]), p2=bytes.fromhex(fields[6]))
                continue
            if line == "GGPO CLOSED":
                bridge.wait(timeout=5)
                assert bridge.returncode == 0
                bridge.stdin.close()
                bridge.stdout.close()
                bridge = None
                return None
            assert fields[0] == "GGPO", line
            action = fields[1]
            response = "OK"
            if action == "SAVE":
                assert int(fields[2]) == game_frame
                token = next_id
                next_id += 1
                reply = history("capture", frame=token)
                capture_ms.append(reply["elapsedMs"])
                captures[token] = game_frame
                response += " " + str(token)
            elif action == "LOAD":
                token = int(fields[2])
                request("replay.tekken6Input", action="clear")
                reply = history("restore", frame=token)
                restore_ms.append(reply["elapsedMs"])
                game_frame = captures[token]
                restored = configure_input()
                assert restored["nextFrame"] == first + game_frame
            elif action == "FREE":
                token = int(fields[2])
                history("release", frame=token)
                del captures[token]
            elif action == "ADVANCE":
                assert not args.deferred, "Deferred execution must not call advance"
                advance_game(bytes.fromhex(fields[3]), bytes.fromhex(fields[4]))
            else:
                raise RuntimeError("Unexpected callback: " + line)
            bridge.stdin.write(response + "\n")
            bridge.stdin.flush()

    def advance_game(p1, p2):
        nonlocal game_frame
        assert len(p1) == len(p2) == 76 and p2 == bytes(76)
        assert p1[24:72] == bytes(48) and p1[72:] in (bytes(4), b"\x01\x00\x00\x00")
        body = bytes([0, 1, p1[72], 0]) + struct.pack("<I", first + game_frame) + p1[:24]
        request("replay.tekken6Input", action="ingest", body=base64.b64encode(body).decode())
        request("replay.tekken6Input", action="apply")
        next_cut()
        game_frame += 1

    def step():
        if not args.deferred:
            return command("STEP " + bytes(76).hex())
        for _ in range(18):
            result = command("PREPARE " + bytes(76).hex())
            if result[0] == 1:
                return result
            frame = prepared_frame
            assert frame and frame["frame"] == game_frame
            advance_game(frame["p1"], frame["p2"])
            result = command("COMMIT " + str(frame["id"]))
            if not frame["replay"]:
                return result
        raise RuntimeError("Deferred correction did not converge")

    def correct():
        if not args.deferred:
            return command("CORRECT")
        for _ in range(17):
            result = command("PREPARE NONE")
            if result[0] == 2:
                result[0] = 0
                return result
            frame = prepared_frame
            assert frame and frame["replay"] and frame["frame"] == game_frame
            advance_game(frame["p1"], frame["p2"])
            command("COMMIT " + str(frame["id"]))
        raise RuntimeError("Deferred correction did not finish")

    try:
        deadline = time.monotonic() + 25
        while True:
            assert process.poll() is None, "Owned headless exited"
            contents = (out / "headless.log").read_text(errors="replace")
            match = re.search(r"[Ll]istening on port (\d+)", contents)
            if "Loaded State" in contents and match:
                break
            assert time.monotonic() < deadline, "Headless failed to load Practice state"
            time.sleep(0.05)
        ws = websocket.create_connection("ws://127.0.0.1:%s/debugger" % match[1], subprotocols=["debugger.ppsspp.org"], timeout=8)
        version = request("version")
        assert version["pid"] == process.pid, "Not the owned headless process"
        request("client.config.set", acknowledgeDeferred=True)
        if not request("cpu.status")["stepping"]:
            request("cpu.stepping")
        request("cpu.runUntil", address=0x0887F814)
        wait_cut(0x0887F814)
        request("cpu.breakpoint.add", address=0x088AA0FC, condition="s2 == 1", enabled=True, log=False)
        next_cut()
        first = int(configure_input()["nextFrame"])
        history("configure", maxSnapshots=16, pageBudgetMiB=128)
        history("capture", frame=0)  # Immutable baseline outside GGPO's ring.
        baseline = fingerprint()
        fixture = args.input_records.read_bytes()
        records = []
        total_updates = 16 + args.input_delay
        correction_end = 8 + args.input_delay
        receive = "RECEIVE_NATIVE" if args.input_delay else "RECEIVE"
        for frame in range(total_updates):
            item = fixture[(220 + frame) * 28:(221 + frame) * 28]
            assert len(item) == 28 and struct.unpack_from("<I", item, 24)[0] <= 1
            records.append(item[:24] + bytes(48) + item[24:])
        reference = {}
        start_bridge()
        for frame, record in enumerate(records):
            assert command("%s %d %s" % (receive, first + frame, record.hex()))[0] == 0
            assert step()[0] == 0
            if frame + 1 in (correction_end, total_updates):
                reference[frame + 1] = fingerprint()
        command("CLOSE")
        assert not captures
        request("replay.tekken6Input", action="clear")
        history("restore", frame=0)
        configure_input()
        game_frame = 0
        assert fingerprint() == baseline
        start_bridge()
        for _ in range(correction_end):
            assert step()[0] == 0
        wrong = fingerprint()
        assert wrong["ram"] != reference[correction_end]["ram"], "Prediction fixture did not alter gameplay RAM"
        assert wrong["fighters"] != reference[correction_end]["fighters"], "Prediction fixture did not alter fighter state"
        assert step()[0] == 1, "Prediction must stop at eight missing frames"
        for frame in reversed(range(8)):
            assert command("%s %d %s" % (receive, first + frame, records[frame].hex()))[0] == 0
        corrected = correct()
        assert corrected[2:] == [8, 1, 8], corrected
        assert fingerprint() == reference[correction_end], "GGPO correction differs from on-time execution"
        for frame in range(correction_end, total_updates):
            sample = frame - args.input_delay
            command("%s %d %s" % (receive, first + sample, records[sample].hex()))
            final = step()
            assert final[0] == 0
        assert fingerprint() == reference[total_updates], "Confirmed continuation differs"
        command("CLOSE")
        assert not captures
        history("release", frame=0)
        stats = history("status")
        assert stats["count"] == stats["pageBytes"] == stats["nativeDecoderSnapshots"] == 0
        result = dict(passed=True, scope="GGPO driving real offline Practice input updates; not a live network/Android/60fps test",
                      version=version, firstSequence=first, confirmedUpdates=total_updates, correctedFrames=8,
                      addedInputDelayFrames=args.input_delay, agreedNeutralPrefixFrames=args.input_delay,
                      deferred=args.deferred, advanceCallbacksUsed=not args.deferred,
                      ggpoFinal=final, comparedRamBytes=24 * 1024 * 1024, allRegistersPcTicksMatched=True,
                      capturesReleased=True, history=stats, captureMs=capture_ms, restoreMs=restore_ms,
                      reference=reference, wrongPrediction=wrong)
        (out / "result.json").write_text(json.dumps(result, indent=2))
        print(json.dumps({k: result[k] for k in ("passed", "correctedFrames", "confirmedUpdates", "allRegistersPcTicksMatched", "capturesReleased")}))
    except Exception as error:
        (out / "result.json").write_text(json.dumps(dict(passed=False, error=str(error)), indent=2))
        raise
    finally:
        # Only processes created by this test may be terminated here.
        if bridge and bridge.poll() is None:
            bridge.kill()
            bridge.wait(timeout=5)
        if ws:
            ws.close()
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=5)
        log.close()
        stdout.close()
        bridge_log.close()
        bridge_error.close()


if __name__ == "__main__":
    main()
