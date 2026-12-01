# Copyright (c) 2012- PPSSPP Project. GPL-2.0-or-later.
import copy
import struct
import unittest

from compare_native_peers import compare_reports, FIGHTER_BYTES, PROFILE


def report(slot=1, first=121):
    return dict(peerAuditProfile=PROFILE, phase="passed", passed=True, checkpointsReleased=True,
        continuousInboxBound=False, error="", cleanupError="", peerAuditRejected=0, localSlot=slot,
        firstSequence=first, peerAuditOnly=False,
        peerAuditCompletedFrames=600, peerAuditConfirmedFrame=599,
        peerAuditSamples=[dict(frame=sequence-first, inputSequence=sequence, confirmed=True,
            inputs=[[0]*7, [0]*7], fighters=[bytes(FIGHTER_BYTES).hex()]*2)
            for sequence in range(((first+29)//30)*30, first+600, 30)])


class ComparisonTest(unittest.TestCase):
    def test_same_native_origin(self):
        self.assertEqual(compare_reports(report(), report(2))["status"], "equal_raw_samples")

    def test_native_sequence_aligns_despite_different_local_frame_zero(self):
        for first in (122, 144):
            self.assertEqual(compare_reports(report(), report(2, first))["status"], "equal_raw_samples")

    def test_rejects_mixed_baseline_and_rollback(self):
        other = report(2); other["peerAuditOnly"] = True
        with self.assertRaises(ValueError):
            compare_reports(report(), other)

    def test_baseline_with_matching_samples(self):
        a, b = report(), report(2)
        a["peerAuditOnly"] = b["peerAuditOnly"] = True
        result = compare_reports(a, b)
        self.assertEqual(result["status"], "equal_raw_samples")
        self.assertTrue(result["baseline"])

    def test_rejects_invalid_confirmation_window(self):
        for key, value in (("peerAuditConfirmedFrame", 600), ("peerAuditCompletedFrames", 0),
                           ("firstSequence", -1), ("peerAuditOnly", "false")):
            other = report(2); other[key] = value
            with self.assertRaises(ValueError):
                compare_reports(report(), other)

    def test_only_confirmed_native_prefix_is_compared(self):
        other = report(2); other["peerAuditConfirmedFrame"] = 300
        for sample in other["peerAuditSamples"]:
            sample["confirmed"] = sample["frame"] <= 300
            if not sample["confirmed"]:
                sample["inputs"][0][0] = 1
        result = compare_reports(report(), other, minimum=5)
        self.assertEqual(result["status"], "equal_raw_samples")
        self.assertEqual(result["commonSamples"], 10)

    def test_unknown_fighter_difference_is_never_masked(self):
        other = report(2)
        data = bytearray(FIGHTER_BYTES)
        struct.pack_into("<I", data, 0x500, 0x12345678)
        other["peerAuditSamples"][0]["fighters"][1] = data.hex()
        result = compare_reports(report(), other)
        self.assertEqual(result["status"], "mismatch")
        self.assertTrue(result["knownFieldsEqual"])
        self.assertFalse(result["rawFighterBlocksEqual"])
        self.assertEqual(result["differingWords"][0]["slot"], 2)

    def test_equal_state_with_different_inputs_is_not_a_pass(self):
        other = report(2)
        other["peerAuditSamples"][2]["inputs"][0][0] = 1
        result = compare_reports(report(), other)
        self.assertEqual(result["status"], "mismatch")
        self.assertFalse(result["inputPairsEqual"])

    def test_native_animation_candidates_remain_raw_mismatches(self):
        other = report(2)
        data = bytearray(FIGHTER_BYTES)
        for offset in (0x414, 0x8E4, 0x8E8):
            struct.pack_into("<I", data, offset, 1)
        other["peerAuditSamples"][0]["fighters"][0] = data.hex()
        result = compare_reports(report(), other)
        self.assertEqual(result["status"], "mismatch")
        self.assertFalse(result["rawFighterBlocksEqual"])
        diagnostic = result["nativeAnimationDiagnostic"]
        self.assertTrue(diagnostic["onlyCandidateWordDifferences"])
        self.assertEqual(diagnostic["unclassifiedWordCount"], 0)
        self.assertEqual(len(diagnostic["candidateWords"]), 3)
        other["peerAuditSamples"][0]["inputs"][0][0] = 1
        self.assertFalse(compare_reports(report(), other)["inputPairsEqual"])
        self.assertEqual(compare_reports(report(), other)["status"], "mismatch")

    def test_native_animation_diagnostic_uses_untruncated_differences(self):
        other = report(2)
        data = bytearray(FIGHTER_BYTES)
        # The candidate is below all 64 displayed unknown differences by count.
        for offset in range(0x500, 0x600, 4):
            struct.pack_into("<I", data, offset, 1)
        for sample in other["peerAuditSamples"]:
            sample["fighters"][0] = data.hex()
        struct.pack_into("<I", data, 0x414, 1)
        other["peerAuditSamples"][0]["fighters"][0] = data.hex()
        result = compare_reports(report(), other)
        self.assertEqual(len(result["differingWords"]), 64)
        diagnostic = result["nativeAnimationDiagnostic"]
        self.assertFalse(diagnostic["onlyCandidateWordDifferences"])
        self.assertEqual(diagnostic["unclassifiedWordCount"], 64)
        self.assertEqual(diagnostic["candidateWords"][0]["offset"], "0x414")
        self.assertEqual(result["status"], "mismatch")

    def test_equal_raw_state_is_not_reported_as_candidate_difference(self):
        diagnostic = compare_reports(report(), report(2))["nativeAnimationDiagnostic"]
        self.assertFalse(diagnostic["onlyCandidateWordDifferences"])
        self.assertEqual(diagnostic["candidateWords"], [])
        self.assertEqual(diagnostic["unclassifiedWordCount"], 0)

    def test_rejects_wrong_frame_unconfirmed_state_and_duplicate(self):
        original = report(2)
        variants = []
        wrong = copy.deepcopy(original); wrong["peerAuditSamples"][0]["frame"] += 1; variants.append(wrong)
        wrong = copy.deepcopy(original); wrong["peerAuditSamples"][0]["inputSequence"] += 1; variants.append(wrong)
        wrong = copy.deepcopy(original); wrong["peerAuditSamples"][0]["confirmed"] = False; variants.append(wrong)
        wrong = copy.deepcopy(original); wrong["peerAuditSamples"].append(wrong["peerAuditSamples"][0]); variants.append(wrong)
        wrong = copy.deepcopy(original); wrong["peerAuditSamples"][0]["fighters"][0] = "00"; variants.append(wrong)
        for other in variants:
            with self.assertRaises(ValueError):
                compare_reports(report(), other)

    def test_rejects_missing_samples_failed_session_and_same_role(self):
        for key, value in (("phase", "failed"), ("localSlot", 1), ("peerAuditSamples", []), ("continuousInboxBound", True)):
            other = report(2); other[key] = value
            with self.assertRaises(ValueError):
                compare_reports(report(), other)


if __name__ == "__main__":
    unittest.main()
