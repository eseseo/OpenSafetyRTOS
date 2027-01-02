"""Regression checks for evidence grouping. Run with unittest discovery."""
import tempfile
from pathlib import Path
import unittest

from arm_conditions import compare_profiles, outcomes
from arm_instructions import decode
from vendor_review import baseline_site


class EvidenceTest(unittest.TestCase):
    def test_profile_identity(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            fault = root / "operand-faults"
            fault.mkdir()
            file = "freertos-outcomes.csv"
            (root / file).write_text("term,covered\n0:true,0\n0:false,1\n")
            (fault / file).write_text("term,covered\n0:false,1\n0:true,1\n")
            compare_profiles(root)
            (fault / file).write_text("term,covered\n0:false,1\n1:true,1\n")
            with self.assertRaises(ValueError):
                compare_profiles(root)

    def test_thumb_decode(self):
        self.assertEqual(decode("  80b8: d123    bne.n 8102 <fail>"), (0x80b8, 2, "bne.n", 0x8102))
        self.assertEqual(decode("  1f0: b940    cbnz r0, 204 <f+0x30>"), (0x1f0, 2, "cbnz", 0x204))
        self.assertEqual(decode("  8100: f000 8040 beq.w 8184 <f>"), (0x8100, 4, "beq.w", 0x8184))
        self.assertIsNone(decode("  8120: 0000932c .word 0x0000932c"))
        self.assertIsNone(decode("  8104: f000 f800 bl 8108 <f>")[-1])
        with self.assertRaises(ValueError):
            decode("  8100: d1ff bne.n 8102 <next>")

    def test_port_declarations(self):
        with tempfile.TemporaryDirectory() as temp:
            vendor = Path(temp)
            file = "portable/GCC/ARM_CM4_MPU/port.c"
            port = vendor / file
            port.parent.mkdir(parents=True)
            source = "extern TaskHandle_t pxCurrentTCB;"
            lines = [""] * 661
            lines[528] = lines[659] = source
            port.write_text("\n".join(lines))
            first = [file, "529", "29", "misra-c2012-5.8", "style", source]
            second = [file, "660", *first[2:]]
            self.assertEqual(baseline_site(first, vendor), baseline_site(second, vendor))
            different = [file, "661", *first[2:]]
            self.assertNotEqual(baseline_site(different, vendor), first)
            lines[528] = "extern TaskHandle_t volatile pxCurrentTCB;"
            port.write_text("\n".join(lines))
            with self.assertRaises(ValueError):
                baseline_site(second, vendor)

    def test_outcomes_separate_direction_and_graph(self):
        line = dict(function_name="f", line_number=7, block_ids=[3],
                    branches=[dict(count=0, source_block_id=3, destination_block_id=4)],
                    conditions=[dict(count=4, covered=2, not_covered_true=[0],
                                     not_covered_false=[1])])
        unit = {"lines": [line]}
        first = dict(outcomes(unit))
        self.assertEqual([False, False, True, True, False], list(first.values()))
        line["branches"][0]["destination_block_id"] = 5
        self.assertTrue(first.keys().isdisjoint(dict(outcomes(unit))))
        line["conditions"][0]["covered"] = 3
        with self.assertRaises(ValueError):
            list(outcomes(unit))


if __name__ == "__main__":
    unittest.main()
