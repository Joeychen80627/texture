#!/usr/bin/env python3
"""Synchronize Raspberry Pi camera recording with PSoC sensor capture."""

from __future__ import annotations

import argparse
import csv
import json
import math
import queue
import subprocess
import threading
import time
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any


START_COMMAND = b"S"
STOP_COMMAND = b"X"
STATUS_COMMAND = b"?"

CSV_COLUMNS = (
    "host_monotonic_ns",
    "host_time_utc",
    "sequence",
    "light1_raw",
    "light2_raw",
    "object_temp_centi_c",
    "temperature_valid",
)


@dataclass(frozen=True)
class SerialLine:
    monotonic_ns: int
    utc_time: str
    text: str


@dataclass(frozen=True)
class ReaderFailure:
    message: str


class UsbCamera:
    """OpenCV-backed USB camera used for scheduled still images."""

    def __init__(self, index: int, width: int, height: int, fps: int) -> None:
        try:
            import cv2
        except ImportError as error:
            raise SystemExit(
                "USB camera support needs OpenCV. On Raspberry Pi OS install "
                "it with: sudo apt install python3-opencv"
            ) from error

        self.cv2 = cv2
        self.capture = cv2.VideoCapture(index, cv2.CAP_V4L2)
        if not self.capture.isOpened():
            self.capture.release()
            raise RuntimeError(
                f"Could not open USB camera index {index}. Check `--camera-index` "
                "and that no other program is using the camera."
            )
        self.capture.set(cv2.CAP_PROP_FRAME_WIDTH, width)
        self.capture.set(cv2.CAP_PROP_FRAME_HEIGHT, height)
        self.capture.set(cv2.CAP_PROP_FPS, fps)

    def start(self) -> None:
        # Read one frame now so camera failures happen before the 10-hour run.
        ok, _frame = self.capture.read()
        if not ok:
            self.capture.release()
            raise RuntimeError("USB camera opened but did not return a frame.")

    def capture_file(self, path: str) -> None:
        ok, frame = self.capture.read()
        if not ok or not self.cv2.imwrite(path, frame):
            raise RuntimeError(f"Could not capture USB camera image: {path}")

    def stop(self) -> None:
        self.capture.release()


def parse_sensor_record(line: str) -> tuple[int, int, int, int, int, int | None]:
    """Parse sensor records, allowing the legacy format without distance."""
    fields = line.strip().split(",")
    if len(fields) not in (6, 7) or fields[0] != "DATA":
        raise ValueError(f"invalid sensor record: {line!r}")

    sequence, light1, light2, temperature_centi_c, temperature_valid = (
        int(value) for value in fields[1:6]
    )
    distance_mm = int(fields[6]) if len(fields) == 7 else None
    if temperature_valid not in (0, 1):
        raise ValueError(f"invalid temperature-valid flag: {temperature_valid}")
    if distance_mm is not None and distance_mm < -1:
        raise ValueError(f"invalid distance: {distance_mm}")

    return (
        sequence,
        light1,
        light2,
        temperature_centi_c,
        temperature_valid,
        distance_mm,
    )


def scheduled_timepoints(interval_hours: int, maximum_hours: int) -> tuple[int, ...]:
    if interval_hours <= 0 or maximum_hours <= 0:
        raise ValueError("Image interval and maximum timepoint must be positive.")
    if maximum_hours % interval_hours:
        raise ValueError("Maximum timepoint must be divisible by the image interval.")
    return tuple(range(0, maximum_hours + 1, interval_hours))


def _read_serial(
    port: Any,
    messages: queue.Queue[SerialLine | ReaderFailure],
    stop_reader: threading.Event,
    serial_exception: type[Exception],
) -> None:
    while not stop_reader.is_set():
        try:
            raw_line = port.readline()
        except serial_exception as error:
            messages.put(ReaderFailure(str(error)))
            return

        if raw_line:
            messages.put(
                SerialLine(
                    monotonic_ns=time.monotonic_ns(),
                    utc_time=datetime.now(timezone.utc).isoformat(),
                    text=raw_line.decode("ascii", errors="replace").strip(),
                )
            )


def _next_message(
    messages: queue.Queue[SerialLine | ReaderFailure],
    timeout: float,
) -> SerialLine | None:
    try:
        message = messages.get(timeout=timeout)
    except queue.Empty:
        return None

    if isinstance(message, ReaderFailure):
        raise RuntimeError(f"UART reader failed: {message.message}")
    return message


def _wait_for_idle(
    port: Any,
    messages: queue.Queue[SerialLine | ReaderFailure],
    timeout: float,
) -> None:
    port.write(STATUS_COMMAND)
    deadline = time.monotonic() + timeout

    while time.monotonic() < deadline:
        message = _next_message(messages, min(0.2, deadline - time.monotonic()))
        if message is None:
            continue
        if message.text == "IDLE":
            return
        if message.text == "BUSY":
            raise RuntimeError("PSoC is already capturing; send STOP before retrying.")

    raise TimeoutError("No IDLE response from PSoC; check UART wiring and baud rate.")


def _timestamp_now() -> str:
    return datetime.now(timezone.utc).isoformat()


def _make_output_directory(root: Path) -> Path:
    root.mkdir(parents=True, exist_ok=True)
    session_dir = root / datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
    session_dir.mkdir()
    return session_dir


def _record_observation(
    camera: Any,
    session_dir: Path,
    writer: csv.writer,
    timepoint_hours: int,
    capture_started_monotonic_ns: int,
) -> None:
    captured_monotonic_ns = time.monotonic_ns()
    captured_utc = _timestamp_now()
    elapsed_seconds = (
        captured_monotonic_ns - capture_started_monotonic_ns
    ) / 1_000_000_000
    image_path = Path("images") / f"timepoint_{timepoint_hours:02d}h.jpg"
    camera.capture_file(str(session_dir / image_path))
    writer.writerow(
        [
            timepoint_hours,
            f"{elapsed_seconds:.3f}",
            captured_monotonic_ns,
            captured_utc,
            image_path.as_posix(),
            "captured",
        ]
    )


def _mark_observation_unavailable(
    writer: csv.writer,
    timepoint_hours: int,
    capture_started_monotonic_ns: int,
    status: str,
) -> None:
    captured_monotonic_ns = time.monotonic_ns()
    elapsed_seconds = (
        captured_monotonic_ns - capture_started_monotonic_ns
    ) / 1_000_000_000
    writer.writerow(
        [
            timepoint_hours,
            f"{elapsed_seconds:.3f}",
            captured_monotonic_ns,
            _timestamp_now(),
            "",
            status,
        ]
    )


def capture(args: argparse.Namespace) -> None:
    try:
        import serial
    except ImportError as error:
        raise SystemExit(
            "Missing serial package. Install pyserial from "
            "raspberry_pi/requirements.txt."
        ) from error

    port = serial.Serial(args.port, args.baudrate, timeout=0.2)
    messages: queue.Queue[SerialLine | ReaderFailure] = queue.Queue()
    stop_reader = threading.Event()
    reader = threading.Thread(
        target=_read_serial,
        args=(port, messages, stop_reader, serial.SerialException),
        daemon=True,
    )
    camera: Any | None = None
    camera_started = False
    recording = False
    capture_active = False
    reader_started = False
    start_sent = False
    stop_sent = False
    stop_deadline: float | None = None
    capture_started_at: float | None = None
    capture_started_monotonic_ns: int | None = None
    capture_started_utc: str | None = None
    capture_stopped_utc: str | None = None
    session_dir: Path | None = None
    timepoints = scheduled_timepoints(
        args.image_interval_hours,
        args.max_timepoint_hours,
    )
    next_timepoint_index = 0

    try:
        reader.start()
        reader_started = True
        _wait_for_idle(port, messages, args.ready_timeout)

        if args.camera_backend == "usb":
            camera = UsbCamera(
                args.camera_index, args.width, args.height, args.fps
            )
            if not args.still_only:
                raise SystemExit(
                    "USB camera mode currently records scheduled still images. "
                    "Use --still-only."
                )
        else:
            try:
                from picamera2 import Picamera2
            except ImportError as error:
                raise SystemExit(
                    "Pi camera mode needs python3-picamera2; use "
                    "--camera-backend usb for a USB webcam."
                ) from error
            camera = Picamera2()
        if args.camera_backend == "picamera2":
            camera.configure(
                camera.create_video_configuration(
                    main={"size": (args.width, args.height)},
                    controls={"FrameRate": args.fps},
                )
            )
        camera.start()
        camera_started = True
        if args.check_only:
            port.write(START_COMMAND)
            start_sent = True
            check_deadline = time.monotonic() + 15.0
            check_started_at: float | None = None
            check_records = 0
            check_temperature_valid = 0
            check_done = False
            while time.monotonic() < check_deadline:
                message = _next_message(messages, 0.1)
                if message is not None and message.text == "CAPTURE_START":
                    check_started_at = time.monotonic()
                elif message is not None and message.text.startswith("DATA,"):
                    try:
                        values = parse_sensor_record(message.text)
                    except ValueError as error:
                        print(f"Skipping malformed sensor line: {error}")
                    else:
                        check_records += 1
                        check_temperature_valid += values[4]
                elif message is not None and message.text == "DONE":
                    check_done = True
                    break

                if (
                    check_started_at is not None
                    and not stop_sent
                    and time.monotonic() - check_started_at >= 3.0
                ):
                    port.write(STOP_COMMAND)
                    stop_sent = True

            if not check_done:
                raise TimeoutError("PSoC did not finish the hardware check.")
            if check_records == 0:
                raise TimeoutError(
                    "No PSoC sensor records received during hardware check."
                )
            if check_temperature_valid == 0:
                raise RuntimeError(
                    "PSoC sent sensor records, but none had a valid temperature. "
                    "Check the MLX90614 I2C wiring and supply."
                )
            print(
                "Hardware check received "
                f"{check_records} sensor records; valid temperatures: "
                f"{check_temperature_valid}. Camera ({args.camera_backend}) "
                "returned a frame."
            )
            return

        session_dir = _make_output_directory(args.output)
        image_dir = session_dir / "images"
        image_dir.mkdir()
        observations_path = session_dir / "observations.csv"
        labels_path = session_dir / "labels.csv"
        with labels_path.open("w", newline="", encoding="utf-8") as labels_file:
            labels_writer = csv.writer(labels_file)
            labels_writer.writerow(
                [
                    "timepoint_hours",
                    "quality_metric",
                    "quality_value",
                    "quality_unit",
                    "sensory_score",
                    "notes",
                ]
            )
            for timepoint_hours in timepoints:
                labels_writer.writerow([timepoint_hours, "", "", "", "", ""])

        video_path = session_dir / "video.h264"

        with (
            (session_dir / "sensors.csv").open(
                "w", newline="", encoding="utf-8"
            ) as sensor_file,
            observations_path.open("w", newline="", encoding="utf-8") as observation_file,
        ):
            writer = csv.writer(sensor_file)
            writer.writerow(CSV_COLUMNS)
            observations_writer = csv.writer(observation_file)
            observations_writer.writerow(
                [
                    "timepoint_hours",
                    "actual_elapsed_seconds",
                    "host_event_monotonic_ns",
                    "host_event_time_utc",
                    "image_path",
                    "status",
                ]
            )
            port.write(START_COMMAND)
            start_sent = True
            done = False

            while not done:
                try:
                    message = _next_message(messages, 0.05)

                    if message is not None:
                        if message.text == "CAPTURE_START" and not capture_active:
                            if not args.still_only:
                                from picamera2.encoders import H264Encoder
                                from picamera2.outputs import FileOutput

                                camera.start_recording(
                                    H264Encoder(bitrate=args.bitrate),
                                    FileOutput(str(video_path)),
                                )
                                recording = True
                            capture_active = True
                            capture_started_at = time.monotonic()
                            capture_started_monotonic_ns = time.monotonic_ns()
                            capture_started_utc = _timestamp_now()
                            _record_observation(
                                camera,
                                session_dir,
                                observations_writer,
                                timepoints[next_timepoint_index],
                                capture_started_monotonic_ns,
                            )
                            observation_file.flush()
                            next_timepoint_index += 1
                            print(f"Capturing: {session_dir}")
                        elif message.text == "CAPTURE_STOP":
                            if capture_started_monotonic_ns is not None:
                                while next_timepoint_index < len(timepoints):
                                    _mark_observation_unavailable(
                                        observations_writer,
                                        timepoints[next_timepoint_index],
                                        capture_started_monotonic_ns,
                                        "not_reached",
                                    )
                                    observation_file.flush()
                                    next_timepoint_index += 1
                            capture_active = False
                            if recording:
                                camera.stop_recording()
                                recording = False
                            capture_stopped_utc = _timestamp_now()
                        elif message.text == "DONE":
                            done = True
                        elif message.text == "BUSY":
                            print("PSoC is busy; waiting for its current operation.")
                        elif message.text.startswith("DATA,") and capture_active:
                            try:
                                sensor_values = parse_sensor_record(message.text)
                            except ValueError as error:
                                print(f"Skipping malformed sensor line: {error}")
                            else:
                                writer.writerow(
                                    [
                                        message.monotonic_ns,
                                        message.utc_time,
                                        *sensor_values[:5],
                                    ]
                                )
                                sensor_file.flush()

                    if (
                        capture_active
                        and capture_started_monotonic_ns is not None
                        and next_timepoint_index < len(timepoints)
                    ):
                        elapsed_seconds = (
                            time.monotonic_ns() - capture_started_monotonic_ns
                        ) / 1_000_000_000
                        while (
                            next_timepoint_index < len(timepoints) - 1
                            and elapsed_seconds
                            >= timepoints[next_timepoint_index + 1] * 3600
                        ):
                            _mark_observation_unavailable(
                                observations_writer,
                                timepoints[next_timepoint_index],
                                capture_started_monotonic_ns,
                                "missed",
                            )
                            observation_file.flush()
                            next_timepoint_index += 1
                        if (
                            next_timepoint_index < len(timepoints)
                            and elapsed_seconds
                            >= timepoints[next_timepoint_index] * 3600
                        ):
                            _record_observation(
                                camera,
                                session_dir,
                                observations_writer,
                                timepoints[next_timepoint_index],
                                capture_started_monotonic_ns,
                            )
                            observation_file.flush()
                            next_timepoint_index += 1

                    if (
                        capture_active
                        and args.duration is not None
                        and capture_started_at is not None
                        and not stop_sent
                        and time.monotonic() - capture_started_at >= args.duration
                    ):
                        port.write(STOP_COMMAND)
                        stop_sent = True
                        stop_deadline = time.monotonic() + args.shutdown_timeout

                    if (
                        stop_deadline is not None
                        and time.monotonic() >= stop_deadline
                        and not done
                    ):
                        raise TimeoutError("PSoC did not finish the stop sequence.")
                except KeyboardInterrupt:
                    print("Stopping capture...")
                    if not stop_sent:
                        port.write(STOP_COMMAND)
                        stop_sent = True
                        stop_deadline = time.monotonic() + args.shutdown_timeout

    except KeyboardInterrupt:
        print("Stopping capture...")
        if start_sent and not stop_sent:
            port.write(STOP_COMMAND)
            stop_sent = True

    finally:
        if start_sent and not stop_sent:
            port.write(STOP_COMMAND)
        if recording:
            assert camera is not None
            camera.stop_recording()
        if camera_started and camera is not None:
            camera.stop()
        if reader_started:
            stop_reader.set()
            reader.join(timeout=1.0)
        port.close()

    if session_dir is not None:
        metadata = {
            "serial_port": args.port,
            "baudrate": args.baudrate,
            "camera_resolution": [args.width, args.height],
            "camera_fps": args.fps,
            "camera_backend": args.camera_backend,
            "camera_index": args.camera_index if args.camera_backend == "usb" else None,
            "capture_started_utc": capture_started_utc,
            "capture_started_monotonic_ns": capture_started_monotonic_ns,
            "capture_stopped_utc": capture_stopped_utc,
            "requested_duration_seconds": args.duration,
            "video_recorded": not args.still_only,
            "experiment_id": args.experiment_id,
            "batch_id": args.batch_id or session_dir.name,
            "image_interval_hours": args.image_interval_hours,
            "max_timepoint_hours": args.max_timepoint_hours,
            "scheduled_timepoints_hours": list(timepoints),
            "sync_target": args.sync_target,
        }
        (session_dir / "metadata.json").write_text(
            json.dumps(metadata, indent=2) + "\n",
            encoding="utf-8",
        )
        print(f"Saved capture to {session_dir}")
        if args.sync_target:
            destination = (
                f"{args.sync_target.rstrip('/')}/{session_dir.name}/"
            )
            subprocess.run(
                ["rsync", "-a", "--", f"{session_dir}/", destination],
                check=True,
            )
            print(f"Synchronized capture to {destination}")


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Capture pearl optical/temperature data and Raspberry Pi images."
    )
    parser.add_argument("--port", default="/dev/serial0")
    parser.add_argument(
        "--baudrate",
        type=int,
        default=115200,
        help="Must match the UART baud rate configured in PSoC Creator.",
    )
    parser.add_argument("--output", type=Path, default=Path("captures"))
    parser.add_argument("--experiment-id", default="")
    parser.add_argument(
        "--batch-id",
        help="Identifier shared by samples from the same pearl-cooking batch.",
    )
    parser.add_argument(
        "--sync-target",
        help="Optional rsync destination base, e.g. user@computer:/data/texture",
    )
    parser.add_argument(
        "--duration",
        type=float,
        help="Recording duration in seconds; omit to stop with Ctrl+C.",
    )
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument(
        "--camera-backend",
        choices=("usb", "picamera2"),
        default="usb",
        help="Use a USB webcam (default) or the Pi CSI camera.",
    )
    parser.add_argument(
        "--camera-index",
        type=int,
        default=0,
        help="OpenCV camera index for --camera-backend usb.",
    )
    parser.add_argument("--bitrate", type=int, default=8_000_000)
    camera_mode = parser.add_mutually_exclusive_group()
    camera_mode.add_argument(
        "--still-only",
        dest="still_only",
        action="store_true",
        default=True,
        help="Save scheduled still images without a continuous video stream.",
    )
    camera_mode.add_argument(
        "--record-video",
        dest="still_only",
        action="store_false",
        help="Record continuous H.264 video (Pi CSI camera only).",
    )
    parser.add_argument("--image-interval-hours", type=int, default=2)
    parser.add_argument("--max-timepoint-hours", type=int, default=10)
    parser.add_argument("--ready-timeout", type=float, default=5.0)
    parser.add_argument("--shutdown-timeout", type=float, default=5.0)
    parser.add_argument(
        "--check-only",
        action="store_true",
        help="Run a short sensor/camera check, then stop without saving a dataset.",
    )
    return parser


def main() -> None:
    args = _build_parser().parse_args()
    if args.duration is not None and (
        not math.isfinite(args.duration) or args.duration <= 0
    ):
        raise SystemExit("--duration must be a finite number greater than zero.")
    if min(args.width, args.height, args.fps, args.bitrate) <= 0:
        raise SystemExit("Camera dimensions, FPS, and bitrate must be positive.")
    if args.baudrate <= 0 or args.ready_timeout <= 0 or args.shutdown_timeout <= 0:
        raise SystemExit("Baud rate and timeouts must be positive.")
    try:
        scheduled_timepoints(args.image_interval_hours, args.max_timepoint_hours)
    except ValueError as error:
        raise SystemExit(str(error)) from error
    capture(args)


if __name__ == "__main__":
    main()
