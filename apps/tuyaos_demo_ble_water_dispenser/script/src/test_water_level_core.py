import unittest

from water_level_core import MCP1081Parser, WaterLevelAlgorithm


class ParserTests(unittest.TestCase):
    def test_verbose_frame(self):
        parser = MCP1081Parser()
        lines = [
            "T:25.6", "data_ref:30324\tfreq_ref:1.292 MHz",
            "data_ch[0]:23254\tfreq_ch[0]:1.684 MHz\tcap_ch[0]:15.337 pF",
            "data_ch[1]:24321\tfreq_ch[1]:1.610 MHz\tcap_ch[1]:16.041 pF",
            "data_ch[2]:23862\tfreq_ch[2]:1.641 MHz\tcap_ch[2]:15.738 pF",
            "data_ch[3]:21747\tfreq_ch[3]:1.801 MHz\tcap_ch[3]:14.343 pF",
            "data_ch[4]:11145\tfreq_ch[4]:3.514 MHz\tcap_ch[4]:7.310 pF",
            "data_ch[5]:10671\tfreq_ch[5]:3.671 MHz\tcap_ch[5]:6.999 pF",
            "data_ch[6]:23594\tfreq_ch[6]:1.660 MHz\tcap_ch[6]:15.475 pF",
            "data_ch[7]:26151\tfreq_ch[7]:1.498 MHz\tcap_ch[7]:17.152 pF",
            "data_ch[8]:25917\tfreq_ch[8]:1.511 MHz\tcap_ch[8]:16.998 pF",
            "data_ch[9]:24677\tfreq_ch[9]:1.587 MHz\tcap_ch[9]:16.185 pF",
        ]
        frames = [frame for line in lines if (frame := parser.feed_line(line))]
        self.assertEqual(len(frames), 1)
        self.assertEqual(frames[0].cap_pf, (15.337, 16.041, 15.738))
        self.assertEqual(frames[0].temperature_c, 25.6)
        parser.reset()
        for line in lines[:4]:
            self.assertIsNone(parser.feed_line(line))
        self.assertEqual(parser.feed_line(lines[4]).cap_pf, frames[0].cap_pf)

    def test_compact_frame(self):
        for line in (
            "S,30000,15000,18000,21000,25.5",
            "S,30000,15000,18000,21000,24000,1,2,3,4,5,6,25.5",
        ):
            with self.subTest(line=line):
                frame = MCP1081Parser().feed_line(line)
                self.assertIsNotNone(frame)
                self.assertEqual(frame.cap_pf, (10.0, 12.0, 14.0))
                self.assertEqual(frame.temperature_c, 25.5)

    def test_incomplete_frame_does_not_supply_channels_to_new_block(self):
        parser = MCP1081Parser()
        for line in ("T:25.6", "data_ref:30000", "data_ch[0]:15000", "data_ch[1]:18000",
                     "T:25.5", "data_ref:30000", "data_ch[0]:16500", "data_ch[2]:21000"):
            self.assertIsNone(parser.feed_line(line))
        self.assertEqual(parser.feed_line("data_ch[1]:19500").cap_pf, (11.0, 13.0, 14.0))


class AlgorithmTests(unittest.TestCase):
    def test_normalization_uses_signed_deltas(self):
        algorithm = WaterLevelAlgorithm(median_window=1, average_window=1)
        algorithm.set_empty((10.0, 10.0, 10.0))
        algorithm.set_full((12.0, 14.0, 8.0))
        self.assertEqual(algorithm.process((10.0, 10.0, 10.0)).level_percent, 0.0)
        half = algorithm.process((12.0, 10.0, 10.0))
        self.assertAlmostEqual(half.level_percent, 50.0)
        self.assertEqual(half.full_span, (2.0, 4.0, -2.0))
        self.assertEqual(half.full_sum, 4.0)
        full = algorithm.process((12.0, 14.0, 8.0))
        self.assertAlmostEqual(full.level_percent, 100.0)
        over = algorithm.process((13.0, 16.0, 7.0))
        self.assertAlmostEqual(over.raw_level_percent, 150.0)
        self.assertEqual(over.level_percent, 100.0)
        under = algorithm.process((9.0, 10.0, 10.0))
        self.assertEqual(under.raw_level_percent, -25.0)
        self.assertEqual(under.level_percent, 0.0)

    def test_filters_apply_to_normalized_percentage(self):
        algorithm = WaterLevelAlgorithm(median_window=3, average_window=2)
        algorithm.set_empty((10.0, 10.0, 10.0))
        algorithm.set_full((12.0, 12.0, 12.0))
        algorithm.process((10.0, 10.0, 10.0))
        algorithm.process((16.0, 10.0, 10.0))
        result = algorithm.process((10.0, 16.0, 10.0))
        self.assertEqual(result.normalized_level_percent, 100.0)
        self.assertEqual(result.median_level_percent, 100.0)
        self.assertEqual(result.raw_level_percent, 75.0)

    def test_calibration_rejects_cancelling_deltas_and_allows_negative_sum(self):
        algorithm = WaterLevelAlgorithm()
        algorithm.set_empty((10.0, 10.0, 10.0))
        with self.assertRaises(ValueError):
            algorithm.set_full((12.0, 8.0, 10.0))
        self.assertIsNone(algorithm.process((10.0, 10.0, 10.0)).raw_level_percent)
        algorithm.set_full((8.0, 8.0, 8.0))
        self.assertEqual(algorithm.process((9.0, 9.0, 9.0)).raw_level_percent, 50.0)
        algorithm.set_empty((11.0, 11.0, 11.0))
        self.assertIsNone(algorithm.process((9.0, 9.0, 9.0)).level_percent)


if __name__ == "__main__":
    unittest.main()
