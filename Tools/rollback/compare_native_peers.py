#!/usr/bin/env python3
# Copyright (c) 2012- PPSSPP Project. GPL-2.0-or-later.
"""Compare confirmed, native-sequence-aligned fighter samples from owned peers.

Each local GGPO frame is relative to its recorded first native input sequence.
Compare the native wire sequence, never the local frame number alone.
Raw fighter blocks can contain peer-local pointers/fields. Report all differences;
never silently mask them or treat a local replay pass as a peer synchronization
pass. Matching these samples is not an exhaustive game-state checksum protocol.
"""

import argparse
from collections import Counter
import json
from pathlib import Path
import struct


PROFILE = "ULUS10466:readiness:fighter-blocks:v2"
FIGHTER_BYTES = 0x930
KNOWN_FIELDS = {0xC4: "moveCounter", 0x108: "movePointer", 0x440: "fighterClock"}
# TEST 37 native writer/binding traces associate these with the MOTA 4/5
# controller. Descriptive candidates only; they remain in raw equality checks.
NATIVE_ANIMATION_CANDIDATES = {0x414: "nativeCountdown", 0x8E4: "controllerFrame",
                               0x8E8: "controllerSelectorAndBlend"}


def samples(report):
    if (report.get("peerAuditProfile") != PROFILE or report.get("phase") != "passed" or
            report.get("passed") is not True or report.get("checkpointsReleased") is not True or
            report.get("continuousInboxBound") is not False or report.get("error") or
            report.get("cleanupError") or report.get("peerAuditRejected") != 0):
        raise ValueError("Peer has no completed, released native audit")
    if type(report.get("peerAuditOnly")) is not bool:
        raise ValueError("Missing native baseline/rollback mode")
    if (type(report.get("firstSequence")) is not int or not 0 <= report["firstSequence"] <= 0xFFFFFFFF or
            type(report.get("peerAuditCompletedFrames")) is not int or report["peerAuditCompletedFrames"] < 1 or
            type(report.get("peerAuditConfirmedFrame")) is not int or
            not -1 <= report["peerAuditConfirmedFrame"] < report["peerAuditCompletedFrames"]):
        raise ValueError("Invalid native input origin or confirmed audit window")
    if report.get("localSlot") not in (1, 2):
        raise ValueError("Invalid native player role")
    result = {}
    for sample in report["peerAuditSamples"]:
        frame, sequence = sample["frame"], sample["inputSequence"]
        if (type(frame) is not int or frame < 0 or
                type(sequence) is not int or not 0 <= sequence <= 0xFFFFFFFF or sequence % 30 != 0 or
                sequence != (report["firstSequence"] + frame) & 0xFFFFFFFF or
                frame >= report["peerAuditCompletedFrames"]):
            raise ValueError("Sample is not at its recorded native input frame")
        confirmed = frame <= report["peerAuditConfirmedFrame"]
        if sample["confirmed"] is not confirmed:
            raise ValueError("Sample confirmation contradicts the confirmed prefix")
        if not confirmed:
            continue
        if sequence in result:
            raise ValueError("Duplicate native input sequence")
        inputs = sample["inputs"]
        if (len(inputs) != 2 or any(len(slot) != 7 for slot in inputs) or
                any(type(w) is not int or not 0 <= w <= 0xFFFFFFFF for slot in inputs for w in slot) or
                any(slot[6] > 1 for slot in inputs)):
            raise ValueError("Malformed wire input projection")
        fighters = [bytes.fromhex(data) for data in sample["fighters"]]
        if len(fighters) != 2 or any(len(data) != FIGHTER_BYTES for data in fighters):
            raise ValueError("Incomplete fighter block")
        result[sequence] = dict(frame=frame, inputs=inputs, fighters=fighters)
    return result


def compare_reports(left, right, minimum=10):
    if minimum < 1:
        raise ValueError("A positive comparison count is required")
    a, b = samples(left), samples(right)
    if left["peerAuditOnly"] != right["peerAuditOnly"]:
        raise ValueError("Peers must both use native baseline or both use rollback")
    if {left["localSlot"], right["localSlot"]} != {1, 2}:
        raise ValueError("Two opposite player roles are required")
    common = sorted(a.keys() & b.keys())
    if len(common) < minimum:
        raise ValueError("Insufficient common confirmed native input sequences")
    input_mismatches, raw_mismatches, known_mismatches = [], [], []
    counts = Counter()
    examples = {}
    for sequence in common:
        if a[sequence]["inputs"] != b[sequence]["inputs"]:
            input_mismatches.append(sequence)
        different = False
        for slot in range(2):
            first, second = a[sequence]["fighters"][slot], b[sequence]["fighters"][slot]
            for offset in range(0, FIGHTER_BYTES, 4):
                x, y = struct.unpack_from("<I", first, offset)[0], struct.unpack_from("<I", second, offset)[0]
                if x == y:
                    continue
                different = True
                counts[slot + 1, offset] += 1
                examples.setdefault((slot + 1, offset), dict(sequence=sequence, left=f"{x:08x}", right=f"{y:08x}"))
                if offset in KNOWN_FIELDS:
                    known_mismatches.append(dict(sequence=sequence, slot=slot + 1, field=KNOWN_FIELDS[offset], left=x, right=y))
        if different:
            raw_mismatches.append(sequence)
    return dict(scope="Confirmed sampled fighter blocks and wire input words; not full game-state certification",
        profile=PROFILE, baseline=left["peerAuditOnly"], sequences=common, commonSamples=len(common),
        inputPairsEqual=not input_mismatches, rawFighterBlocksEqual=not raw_mismatches,
        knownFieldsEqual=not known_mismatches, inputMismatchSequences=input_mismatches,
        rawMismatchSequences=raw_mismatches, knownFieldMismatches=known_mismatches[:64],
        nativeAnimationDiagnostic=dict(
            scope="Candidate native animation fields; no presentation-only or gameplay-equality certification",
            onlyCandidateWordDifferences=bool(counts) and all(
                offset in NATIVE_ANIMATION_CANDIDATES for slot, offset in counts),
            unclassifiedWordCount=sum(offset not in NATIVE_ANIMATION_CANDIDATES for slot, offset in counts),
            candidateWords=[dict(slot=slot, offset=f"0x{offset:03x}",
                candidateMeaning=NATIVE_ANIMATION_CANDIDATES[offset], count=count,
                example=examples[slot, offset]) for (slot, offset), count in counts.most_common()
                if offset in NATIVE_ANIMATION_CANDIDATES]),
        differingWords=[dict(slot=slot, offset=f"0x{offset:03x}", count=count,
            example=examples[slot, offset]) for (slot, offset), count in counts.most_common(64)],
        status="equal_raw_samples" if not input_mismatches and not raw_mismatches else "mismatch")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("left", type=Path)
    parser.add_argument("right", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--minimum", type=int, default=10)
    args = parser.parse_args()
    try:
        comparison = compare_reports(json.loads(args.left.read_text()), json.loads(args.right.read_text()), args.minimum)
    except (OSError, ValueError, KeyError, TypeError) as error:
        comparison = dict(status="invalid", error=str(error))
    args.output.write_text(json.dumps(comparison, indent=2) + "\n")
    print(json.dumps({k: comparison[k] for k in ("status", "commonSamples", "inputPairsEqual", "rawFighterBlocksEqual", "knownFieldsEqual") if k in comparison}))
    raise SystemExit(0 if comparison["status"] == "equal_raw_samples" else 1)
