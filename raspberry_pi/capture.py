#!/usr/bin/env python3
"""Synchronize Raspberry Pi camera recording with PSoC sensor capture."""

from __future__ import annotations

import argparse
import csv
import json
import math
import queue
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


def parse_sensor_record(line: str) -> tuple[int, int, int, int, int]:
    """Parse DATA,sequence,light1,light2,temp_centi_c,temp_valid."""
    fields = line.strip().split(",")
    if len(fields) != 6 or fields[0] != "DATA":
        raise ValueError(f"invalid sensor record: {line!r}")

    sequence, light1, light2, temperature_centi_c, temperature_valid = (
        int(value) for value in fields[1:]
    )
    if temperature_valid not in (0, 1):
        raise ValueError(f"invalid temperature-valid flag: {temperature_valid}")

    return (
        sequence,
        light1,
        light2,
        temperature_centi_c,
        temperature_valid,
    )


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


def capture(args: argparse.Namespace) -> None:
    try:
        import serial
        from picamera2 import Picamera2
        from picamera2.encoders import H264Encoder
        from picamera2.outputs import FileOutput
    except ImportError as error:
        raise SystemExit(
            "Missing Raspberry Pi packages. Install python3-picamera2 and pyserial."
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
    reader_started = False
    start_sent = False
    stop_sent = False
    stop_deadline: float | None = None
    capture_started_at: float | None = None
    capture_started_monotonic_ns: int | None = None
    capture_started_utc: str | None = None
    capture_stopped_utc: str | None = None
    session_dir: Path | None = None

    try:
        reader.start()
        reader_started = True
        _wait_for_idle(port, messages, args.ready_timeout)

        camera = Picamera2()
        session_dir = _make_output_directory(args.output)
        video_path = session_dir / "video.h264"
        camera.configure(
            camera.create_video_configuration(
                main={"size": (args.width, args.height)},
                controls={"FrameRate": args.fps},
            )
        )
        camera.start()
        camera_started = True

        with (session_dir / "sensors.csv").open(
            "w", newline="", encoding="utf-8"
        ) as sensor_file:
            writer = csv.writer(sensor_file)
            writer.writerow(CSV_COLUMNS)
            port.write(START_COMMAND)
            start_sent = True
            done = False

            while not done:
                try:
                    message = _next_message(messages, 0.05)

                    if message is not None:
                        if message.text == "CAPTURE_START" and not recording:
                            camera.start_recording(
                                H264Encoder(bitrate=args.bitrate),
                                FileOutput(str(video_path)),
                            )
                            recording = True
                            capture_started_at = time.monotonic()
                            capture_started_monotonic_ns = time.monotonic_ns()
                            capture_started_utc = _timestamp_now()
                            print(f"Recording: {session_dir}")
                        elif message.text == "CAPTURE_STOP":
                            if recording:
                                camera.stop_recording()
                                recording = False
                            capture_stopped_utc = _timestamp_now()
                        elif message.text == "DONE":
                            done = True
                        elif message.text == "BUSY":
                            print("PSoC is busy; waiting for its current operation.")
                        elif message.text.startswith("DATA,") and recording:
                            try:
                                sensor_values = parse_sensor_record(message.text)
                            except ValueError as error:
                                print(f"Skipping malformed sensor line: {error}")
                            else:
                                writer.writerow(
                                    [
                                        message.monotonic_ns,
                                        message.utc_time,
                                        *sensor_values,
                                    ]
                                )

                    if (
                        recording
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
            "capture_started_utc": capture_started_utc,
            "capture_started_monotonic_ns": capture_started_monotonic_ns,
            "capture_stopped_utc": capture_stopped_utc,
            "requested_duration_seconds": args.duration,
        }
        (session_dir / "metadata.json").write_text(
            json.dumps(metadata, indent=2) + "\n",
            encoding="utf-8",
        )
        print(f"Saved capture to {session_dir}")


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Capture synchronized PSoC sensor data and Raspberry Pi video."
    )
    parser.add_argument("--port", default="/dev/serial0")
    parser.add_argument(
        "--baudrate",
        type=int,
        default=115200,
        help="Must match the UART baud rate configured in PSoC Creator.",
    )
    parser.add_argument("--output", type=Path, default=Path("captures"))
    parser.add_argument(
        "--duration",
        type=float,
        help="Recording duration in seconds; omit to stop with Ctrl+C.",
    )
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--fps", type=int, default=30)
    parser.add_argument("--bitrate", type=int, default=8_000_000)
    parser.add_argument("--ready-timeout", type=float, default=5.0)
    parser.add_argument("--shutdown-timeout", type=float, default=5.0)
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
    capture(args)


if __name__ == "__main__":
    main()
