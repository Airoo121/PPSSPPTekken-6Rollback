# Copyright (c) 2012- PPSSPP Project. GPL-2.0-or-later.
import unittest

from analyze_perf_events import merge_events, parse_events, summarize


def report(rows, host_now=10_000_000, unix_now=1_700_000_010_000_000, **extra):
    text = "".join(",".join(str(v) for v in row) + ";" for row in rows)
    return dict(performanceEvents=text, performanceEventClock=[host_now, unix_now], **extra)


class PerfEventsTest(unittest.TestCase):
    def test_parse_maps_host_clock_to_unix(self):
        events = parse_events(report([(9_000_000, 4, 100, 3, 0, 90_000)]))
        self.assertEqual(events[0]["kind"], "correctionEnd")
        self.assertEqual(events[0]["unixUs"], 1_700_000_009_000_000)

    def test_guest_time_column_is_optional(self):
        old, new = parse_events(report([(1, 5, 7, 2, 1, 300)])), parse_events(report([(1, 5, 7, 2, 1, 300, 75)]))
        self.assertIsNone(old[0]["guestUs"])
        self.assertEqual(new[0]["guestUs"], 75)
        result = summarize(new, [report([])])
        self.assertEqual(result["predictionWaitGuest"]["count"], 1)

    def test_missing_fields_yield_no_events(self):
        self.assertEqual(parse_events({}), [])

    def test_overlapping_snapshots_are_deduplicated(self):
        first = report([(1, 3, 10, 0, 0, 15_000), (2, 4, 11, 2, 0, 80_000)])
        second = report([(2, 4, 11, 2, 0, 80_000), (3, 4, 12, 3, 1, 120_000)], host_now=20, unix_now=30)
        events = merge_events([first, second])
        self.assertEqual([e["frame"] for e in events], [10, 11, 12])

    def test_summary_counts_and_dip_matching(self):
        rows = [(9_000_000, 2, 100, 0, 0, 36_000), (9_100_000, 4, 100, 2, 1, 95_000),
                (9_200_000, 3, 101, 1, 0, 16_000), (9_300_000, 6, 0, 0, 0, 8_000),
                (9_400_000, 5, 77, 4, 2, 6_000)]
        reports = [report(rows, predictionWaitPolls=12, hostSleeps=5, deferredReplayReports=1)]
        fps = [dict(time=1_700_000_009.2, fps=48), dict(time=1_700_000_005.0, fps=50), dict(time=1_700_000_009.5, fps=60)]
        result = summarize(merge_events(reports), reports, fps)
        self.assertEqual(result["corrections"], 1)
        self.assertEqual(result["replayedFrames"], 2)
        self.assertEqual(result["correction"]["maxMs"], 95.0)
        self.assertEqual(result["captureDuringReplay"], 1)
        self.assertEqual(result["predictionWaitSleeps"], 2)
        self.assertEqual(result["hostSleeps"], 5)
        self.assertEqual(result["fpsDips"], 2)
        self.assertEqual(result["fpsDipsNearCorrection"], 1)


if __name__ == "__main__":
    unittest.main()
