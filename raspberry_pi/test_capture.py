import csv
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from capture import _record_observation, parse_sensor_record, scheduled_timepoints


class ParseSensorRecordTests(unittest.TestCase):
    def test_parses_valid_record(self) -> None:
        self.assertEqual(
            parse_sensor_record("DATA,12,101,202,2345,1,345\r\n"),
            (12, 101, 202, 2345, 1, 345),
        )

    def test_parses_legacy_record_without_distance(self) -> None:
        self.assertEqual(
            parse_sensor_record("DATA,12,101,202,2345,1\r\n"),
            (12, 101, 202, 2345, 1, None),
        )

    def test_parses_no_echo_distance(self) -> None:
        self.assertEqual(
            parse_sensor_record("DATA,12,101,202,2345,1,-1"),
            (12, 101, 202, 2345, 1, -1),
        )

    def test_rejects_invalid_record_or_temperature_flag(self) -> None:
        for line in (
            "DATA,1,2,3,4",
            "DATA,one,2,3,4,1",
            "DATA,1,2,3,4,2",
            "DATA,1,2,3,4,1,not-a-distance",
            "DATA,1,2,3,4,1,-2",
        ):
            with self.subTest(line=line):
                with self.assertRaises(ValueError):
                    parse_sensor_record(line)


class ScheduledTimepointsTests(unittest.TestCase):
    def test_includes_start_and_end_timepoints(self) -> None:
        self.assertEqual(scheduled_timepoints(2, 10), (0, 2, 4, 6, 8, 10))

    def test_rejects_unaligned_schedule(self) -> None:
        with self.assertRaises(ValueError):
            scheduled_timepoints(3, 10)


class RecordObservationTests(unittest.TestCase):
    def test_saves_image_and_writes_timepoint_index(self) -> None:
        class FakeCamera:
            def capture_file(self, path: str) -> None:
                Path(path).write_bytes(b"jpeg")

        with TemporaryDirectory() as temporary_directory:
            session_dir = Path(temporary_directory)
            (session_dir / "images").mkdir()
            observations_path = session_dir / "observations.csv"

            with observations_path.open("w", newline="", encoding="utf-8") as file:
                writer = csv.writer(file)
                _record_observation(
                    FakeCamera(),
                    session_dir,
                    writer,
                    2,
                    1,
                )

            image_path = session_dir / "images" / "timepoint_02h.jpg"
            self.assertEqual(image_path.read_bytes(), b"jpeg")
            with observations_path.open(newline="", encoding="utf-8") as file:
                row = next(csv.reader(file))
            self.assertEqual(row[0], "2")
            self.assertEqual(row[4], "images/timepoint_02h.jpg")
            self.assertEqual(row[5], "captured")


if __name__ == "__main__":
    unittest.main()
