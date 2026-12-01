#!/usr/bin/env python3
# Copyright (c) 2012- PPSSPP Project. GPL-2.0-or-later.
"""Summarize rollback performance events and match FPS dips to corrections.

Inputs are rollback reports (single JSON files, or a recorder's reports.ndjson
whose lines hold {"report": {...}}) and optionally a gpu.ndjson FPS log with
{"time": unixSeconds, "fps": {"actual": N}} lines. Reports are overwritten in
place, so events from overlapping snapshots are de-duplicated.
"""

import argparse
import json
from pathlib import Path

KINDS = {1: "correctionStart", 2: "restore", 3: "capture", 4: "correctionEnd",
         5: "predictionWait", 6: "reportBuild", 7: "fps"}


def parse_events(report):
    """Return events as dicts with unixUs, using the report's clock anchor."""
    text = report.get("performanceEvents")
    clock = report.get("performanceEventClock")
    if text is None or not clock or len(clock) != 2:
        return []
    offset = clock[1] - clock[0]
    events = []
    for row in text.split(";"):
        if not row:
            continue
        values = [int(v) for v in row.split(",")]
        host, kind, frame, a, b, duration = values[:6]
        guest = values[6] if len(values) > 6 else None  # Test 66+ adds PSP time.
        events.append(dict(hostUs=host, unixUs=host + offset, kind=KINDS.get(kind, str(kind)),
                           frame=frame, a=a, b=b, durationUs=duration, guestUs=guest))
    return events


def load_reports(paths):
    reports = []
    for path in paths:
        path = Path(path)
        if path.suffix == ".ndjson":
            for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
                if line.strip():
                    entry = json.loads(line)
                    if isinstance(entry.get("report"), dict):
                        reports.append(entry["report"])
        else:
            reports.append(json.loads(path.read_text(encoding="utf-8", errors="replace")))
    return reports


def merge_events(reports):
    seen, merged = set(), []
    for report in reports:
        for event in parse_events(report):
            # The clock anchor is per report, so key on the host clock only.
            key = (event["hostUs"], event["kind"], event["frame"], event["a"])
            if key not in seen:
                seen.add(key)
                merged.append(event)
    merged.sort(key=lambda e: e["hostUs"])
    return merged


def stats(values):
    if not values:
        return dict(count=0, meanMs=0.0, maxMs=0.0)
    return dict(count=len(values), meanMs=round(sum(values) / len(values) / 1000, 2), maxMs=round(max(values) / 1000, 2))


def summarize(events, reports, fps_samples=None, dip_fps=55, window_s=1.0):
    by = lambda kind: [e for e in events if e["kind"] == kind]
    ends = by("correctionEnd")
    last = reports[-1] if reports else {}
    summary = dict(
        events=len(events),
        corrections=len(ends),
        replayedFrames=sum(e["a"] for e in ends),
        correction=stats([e["durationUs"] for e in ends]),
        restore=stats([e["durationUs"] for e in by("restore")]),
        capture=stats([e["durationUs"] for e in by("capture")]),
        captureDuringReplay=sum(1 for e in by("capture") if e["a"]),
        predictionWaitEpisodes=len(by("predictionWait")),
        predictionWaitSleeps=sum(e["b"] for e in by("predictionWait")),
        predictionWait=stats([e["durationUs"] for e in by("predictionWait")]),
        predictionWaitGuest=stats([e["guestUs"] for e in by("predictionWait") if e["guestUs"] is not None]),
        correctionReplayGuest=stats([e["guestUs"] for e in ends if e["guestUs"] is not None]),
        reportBuild=stats([e["durationUs"] for e in by("reportBuild")]),
        reportBuildsDuringReplay=sum(1 for e in by("reportBuild") if e["a"]),
        predictionWaitPolls=last.get("predictionWaitPolls"),
        hostSleeps=last.get("hostSleeps"),
        deferredReplayReports=last.get("deferredReplayReports"),
    )
    if fps_samples is not None:
        dips = [s for s in fps_samples if s["fps"] < dip_fps]
        matched = []
        for dip in dips:
            near = [e for e in ends if abs(e["unixUs"] / 1e6 - dip["time"]) <= window_s]
            matched.append(dict(time=dip["time"], fps=dip["fps"], corrections=len(near),
                                worstCorrectionMs=round(max((e["durationUs"] for e in near), default=0) / 1000, 1)))
        summary["fpsSamples"] = len(fps_samples)
        summary["fpsDips"] = len(dips)
        summary["fpsDipsNearCorrection"] = sum(1 for m in matched if m["corrections"])
        summary["dips"] = matched
    return summary


def load_fps(path):
    samples = []
    for line in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        if line.strip():
            entry = json.loads(line)
            samples.append(dict(time=entry["time"], fps=entry["fps"]["actual"]))
    return samples


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reports", nargs="+")
    parser.add_argument("--fps", help="gpu.ndjson FPS log")
    parser.add_argument("--dip", type=float, default=55)
    parser.add_argument("--window", type=float, default=1.0, help="seconds between a dip and a correction end")
    args = parser.parse_args()
    reports = load_reports(args.reports)
    events = merge_events(reports)
    fps = load_fps(args.fps) if args.fps else None
    print(json.dumps(summarize(events, reports, fps, args.dip, args.window), indent=2))


if __name__ == "__main__":
    main()
