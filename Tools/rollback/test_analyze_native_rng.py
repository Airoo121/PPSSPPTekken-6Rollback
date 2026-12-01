# Copyright (c) 2012- PPSSPP Project. GPL-2.0-or-later.
import unittest

from analyze_native_rng import analyze_lines


def call(before=1, after=0x5851F42D4C957F2E, output=0x5851F42D, k0=0x09FFF000,
         context=0x09FE0000, uid=0x123, caller=0x088EEEE8, fighter=0x08C07860):
    common = f"CTX={context:08x} K0={k0:08x} UID={uid:08x} FIGHTER={fighter:08x} RETURN={caller:08x}"
    return [f"BKP PC=08b7b618: FACIALRNG BEFORE {common} LO={before & 0xffffffff:08x} HI={before >> 32:08x}",
            f"BKP PC=08b7b664: FACIALRNG AFTER {common} LO={after & 0xffffffff:08x} HI={after >> 32:08x}",
            f"BKP PC=08b7b678: FACIALRNG OUTPUT K0={k0:08x} FIGHTER={fighter:08x} RETURN={caller:08x} VALUE={output:08x}"]


class NativeRngTest(unittest.TestCase):
    def test_known_transition_and_high_word_output(self):
        result = analyze_lines(call())
        self.assertEqual(result["transitions"], 1)
        self.assertEqual(result["firstTransitions"][0]["after"], "5851f42d4c957f2e")

    def test_zero_state_and_64bit_overflow(self):
        for before, after, output in ((0, 1, 0), (0xffffffffffffffff, 0xa7ae0bd2b36a80d4, 0x27ae0bd2)):
            self.assertEqual(analyze_lines(call(before, after, output))["transitions"], 1)

    def test_interleaved_contexts_are_separate(self):
        a = call()
        b = call(0, 1, 0, k0=0x09FFD000, context=0x09FD0000, uid=0x124)
        self.assertEqual(analyze_lines([a[0], b[0], b[1], a[1], b[2], a[2]])["transitions"], 2)

    def test_same_thread_cannot_hide_a_missing_output_with_another_context(self):
        first = call()
        second = call(context=0x09FD0000)
        with self.assertRaises(ValueError):
            analyze_lines([first[0], second[0], first[1], second[1], second[2]])

    def test_counter_uses_recorded_output_modulo_range_plus_base(self):
        lines = call(caller=0x088EEB04)
        # 0x5851f42d % 256 + 16 = 61.
        lines += ["BKP PC=088eeb18: FACIALRNG COUNTER K0=09fff000 FIGHTER=08c07860 VALUE=0000003d RANGE=00000100 BASE=00000010"]
        self.assertEqual(analyze_lines(lines)["counterWrites"], 1)

    def test_counter_addition_wraps_like_guest_word(self):
        lines = call(caller=0x088EEB7C, fighter=0x08C08190)
        lines += ["BKP PC=088eeb90: FACIALRNG COUNTER K0=09fff000 FIGHTER=08c08190 VALUE=0000001d RANGE=00000100 BASE=fffffff0"]
        self.assertEqual(analyze_lines(lines)["counterWrites"], 1)

    def test_bad_instruction_caller_or_field_is_rejected(self):
        for old, new in (("08b7b618", "08b7b61c"), ("088eeee8", "088e0000"),
                         ("CTX=09fe0000", "OTHER=09fe0000")):
            lines = call(); lines[0] = lines[0].replace(old, new)
            with self.assertRaises(ValueError):
                analyze_lines(lines)

    def test_bad_recurrence_or_output_is_rejected(self):
        for lines in (call(after=0), call(output=0)):
            with self.assertRaises(ValueError):
                analyze_lines(lines)

    def test_empty_truncated_or_duplicate_calls_are_rejected(self):
        full = call()
        for lines in ([], ["unrelated log"], full[:1], full[:2], [full[0], *full]):
            with self.assertRaises(ValueError):
                analyze_lines(lines)

    def test_counter_cannot_claim_an_unrelated_or_missing_output(self):
        counter = "BKP PC=088eeb18: FACIALRNG COUNTER K0=09fff000 FIGHTER=08c07860 VALUE=0000003d RANGE=00000100 BASE=00000010"
        for lines in (call() + [counter], call(caller=0x088EEB04),
                      call(caller=0x088EEB04) + [counter.replace("0000003d", "0000003e")]):
            with self.assertRaises(ValueError):
                analyze_lines(lines)

    def test_same_caller_on_other_entity_does_not_supply_fighter_output(self):
        lines = call(caller=0x088EEB04, fighter=0x09F00000) + call(caller=0x088EEB04)
        lines += ["BKP PC=088eeb18: FACIALRNG COUNTER K0=09fff000 FIGHTER=08c07860 VALUE=0000003d RANGE=00000100 BASE=00000010"]
        result = analyze_lines(lines)
        self.assertEqual(result["transitions"], 2)
        self.assertEqual(result["counterWrites"], 1)

    def test_output_and_counter_require_matching_entity_and_thread(self):
        lines = call()
        lines[2] = lines[2].replace("FIGHTER=08c07860", "FIGHTER=08c08190")
        with self.assertRaises(ValueError):
            analyze_lines(lines)
        counter = "BKP PC=088eeb18: FACIALRNG COUNTER K0=09fff001 FIGHTER=08c07860 VALUE=0000003d RANGE=00000100 BASE=00000010"
        with self.assertRaises(ValueError):
            analyze_lines(call(caller=0x088EEB04) + [counter])

    def test_malformed_trace_is_not_silently_skipped(self):
        for suffix in ("FACIALRNG BEFORE", "BKP PC=08b7b618: FACIALRNG BEFORE CTX=0"):
            with self.assertRaises(ValueError):
                analyze_lines(call() + [suffix])


if __name__ == "__main__":
    unittest.main()
