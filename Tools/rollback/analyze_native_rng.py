#!/usr/bin/env python3
# Copyright (c) 2012- PPSSPP Project. GPL-2.0-or-later.
"""Check recorded TEST 37 RNG transitions without qualifying gameplay equality."""

import argparse
import json
from pathlib import Path
import re


MULTIPLIER = 0x5851F42D4C957F2D
MASK64 = (1 << 64) - 1
SITES = {"BEFORE": 0x08B7B618, "AFTER": 0x08B7B664, "OUTPUT": 0x08B7B678,
         "SEED": 0x08B7B5E4}
FIELDS = {"BEFORE": {"CTX", "K0", "UID", "FIGHTER", "RETURN", "LO", "HI"},
          "AFTER": {"CTX", "K0", "UID", "FIGHTER", "RETURN", "LO", "HI"},
          "OUTPUT": {"K0", "FIGHTER", "RETURN", "VALUE"},
          "SEED": {"CTX", "K0", "UID", "VALUE", "RETURN"},
          "COUNTER": {"K0", "FIGHTER", "VALUE", "RANGE", "BASE"}}
LINE = re.compile(r"BKP PC=([0-9a-fA-F]{8}): FACIALRNG (BEFORE|AFTER|OUTPUT|SEED|COUNTER) (.*)$")
WORD = re.compile(r"([A-Z0-9]+)=([0-9a-fA-F]{8})")
COUNTER_RETURNS = {0x088EEB18: 0x088EEB04, 0x088EEB90: 0x088EEB7C}


def analyze_lines(lines):
    pending, outputs, initializers = {}, {}, {}
    transitions, counters, seeds = [], [], []
    for number, line in enumerate(lines, 1):
        if "FACIALRNG" not in line:
            continue
        match = LINE.search(line.rstrip())
        if not match:
            raise ValueError(f"Malformed RNG trace at line {number}")
        pc, kind, body = int(match[1], 16), match[2], match[3]
        words = WORD.findall(body)
        if (" ".join(f"{k}={v}" for k, v in words) != body or
                len(words) != len(FIELDS[kind]) or {k for k, _ in words} != FIELDS[kind]):
            raise ValueError(f"Malformed RNG fields at line {number}")
        values = {k: int(v, 16) for k, v in words}
        if (kind == "COUNTER" and pc not in COUNTER_RETURNS or
                kind != "COUNTER" and pc != SITES[kind]):
            raise ValueError(f"Unexpected RNG instruction at line {number}")
        if kind in ("BEFORE", "AFTER"):
            if not 0x088EEA00 <= values["RETURN"] < 0x088EF000:
                raise ValueError(f"Unexpected RNG caller at line {number}")
            key = tuple(values[k] for k in ("CTX", "K0", "UID", "FIGHTER", "RETURN"))
            state = values["LO"] | values["HI"] << 32
            if kind == "BEFORE":
                if any(k[1] == values["K0"] for k in pending) or values["K0"] in outputs:
                    raise ValueError(f"Unfinished RNG call at line {number}")
                pending[key] = state
            else:
                before = pending.pop(key, None)
                if before is None or values["K0"] in outputs or state != (before * MULTIPLIER + 1) & MASK64:
                    raise ValueError(f"RNG recurrence mismatch at line {number}")
                record = dict(context=values["CTX"], k0=values["K0"], uid=values["UID"],
                              fighter=values["FIGHTER"], caller=values["RETURN"], before=f"{before:016x}", after=f"{state:016x}")
                transitions.append(record)
                outputs[values["K0"]] = (record, (state >> 32) & 0x7FFFFFFF)
        elif kind == "OUTPUT":
            saved = outputs.pop(values["K0"], None)
            if saved is None or saved[0]["caller"] != values["RETURN"] or saved[0]["fighter"] != values["FIGHTER"] or saved[1] != values["VALUE"]:
                raise ValueError(f"RNG output mismatch at line {number}")
            if values["RETURN"] in COUNTER_RETURNS.values() and values["FIGHTER"] in (0x08C07860, 0x08C08190):
                key = (values["K0"], values["FIGHTER"], values["RETURN"])
                if key in initializers:
                    raise ValueError(f"Ambiguous counter initialization at line {number}")
                initializers[key] = values["VALUE"]
        elif kind == "SEED":
            seeds.append(values)
        else:
            if values["FIGHTER"] not in (0x08C07860, 0x08C08190) or values["RANGE"] > 0x7FFFFFFF:
                raise ValueError(f"Unexpected counter target or range at line {number}")
            returned = 0
            if values["RANGE"]:
                returned = initializers.pop((values["K0"], values["FIGHTER"], COUNTER_RETURNS[pc]), None)
                if returned is None:
                    raise ValueError(f"Counter lacks its recorded RNG output at line {number}")
                returned %= values["RANGE"]
            expected = (returned + values["BASE"]) & 0xFFFFFFFF
            if values["VALUE"] != expected:
                raise ValueError(f"Counter initialization mismatch at line {number}")
            counters.append(values)
    if not transitions or pending or outputs or initializers:
        raise ValueError("No complete RNG trace, or incomplete calls remain")
    return dict(scope="Recorded native RNG arithmetic and counter initialization; no gameplay or peer-equality certification",
                status="consistent_recorded_arithmetic", transitions=len(transitions), counterWrites=len(counters),
                contexts=sorted({r["context"] for r in transitions}), seeds=seeds,
                firstTransitions=transitions[:16], counterObservations=counters[:16])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        with args.log.open(encoding="utf-8", errors="replace") as source:
            result = analyze_lines(source)
    except (OSError, ValueError) as error:
        result = dict(status="invalid", error=str(error))
    args.output.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps({k: result[k] for k in ("status", "transitions", "counterWrites", "error") if k in result}))
    raise SystemExit(0 if result["status"] == "consistent_recorded_arithmetic" else 1)
