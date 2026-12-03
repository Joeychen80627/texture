import unittest

from capture import parse_sensor_record


class ParseSensorRecordTests(unittest.TestCase):
    def test_parses_valid_record(self) -> None:
        self.assertEqual(
            parse_sensor_record("DATA,12,101,202,2345,1\r\n"),
            (12, 101, 202, 2345, 1),
        )

    def test_rejects_invalid_record_or_temperature_flag(self) -> None:
        for line in (
            "DATA,1,2,3,4",
            "DATA,one,2,3,4,1",
            "DATA,1,2,3,4,2",
        ):
            with self.subTest(line=line):
                with self.assertRaises(ValueError):
                    parse_sensor_record(line)


if __name__ == "__main__":
    unittest.main()
