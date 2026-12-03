# Raspberry Pi capture

The Pi starts a capture when this program is run. It tells the PSoC to switch
on the illumination output, waits for the PSoC's five-second warm-up, then
starts video and saves sensor records until the requested duration expires or
you press Ctrl+C. The PSoC keeps the light on for a further two seconds after
the stop command.

## Hardware and setup

- Connect PSoC UART TX to Pi UART RX and PSoC UART RX to Pi UART TX, with a
  common ground. The PSoC I/O rail is 5 V and Raspberry Pi GPIO is not 5 V
  tolerant, so a suitable 5 V / 3.3 V UART level shifter is required.
- `RGB_SIG` is the project's existing digital output (P2[5]) and is used as
  an active-high illumination control. Confirm the LED driver is connected to
  this output; use a transistor/MOSFET driver rather than powering an LED
  directly from a PSoC pin.
- The script defaults to 115200 baud, matching the Wokwi model. The PSoC
  timing report's 923.077 kHz UART clock with 8x oversampling implies about
  115385 baud (roughly 0.16% from 115200). Confirm the UART setting in PSoC
  Creator and override `--baudrate` if it differs.
- The two photoresistor analog outputs need external scaling before the PSoC
  ADC: for a 0–5 V output, use 39 kΩ in series and 10 kΩ from the ADC node to
  ground. This keeps the ADC input below its 1.024 V reference; verify the
  sensor module's actual AO maximum before using this divider.
- The camera recording is saved as H.264 video; sensor readings are in a
  timestamped CSV. Each CSV timestamp is measured on the Pi when the complete
  UART record arrives. The ultrasonic distance remains on the PSoC LCD and is
  intentionally not included in the CSV.

On Raspberry Pi OS, install the camera package and Python serial dependency:

```sh
sudo apt install python3-picamera2
python3 -m venv --system-site-packages .venv
.venv/bin/pip install -r raspberry_pi/requirements.txt
```

Enable the hardware serial port in `raspi-config` (disable the login shell on
serial and enable the serial hardware), then reboot. If using a USB-to-UART
adapter instead, pass its device path, such as `/dev/ttyUSB0`.

Run a 60-second capture (omit `--duration` to record until Ctrl+C):

```sh
.venv/bin/python raspberry_pi/capture.py \
  --port /dev/serial0 \
  --baudrate 115200 \
  --duration 60 \
  --output captures
```

Each run creates a directory containing:

- `video.h264` — camera stream, recorded at 1280x720 and 30 FPS by default.
- `sensors.csv` — Pi monotonic and UTC timestamps, sequence number, both raw
  light readings, object temperature in centi-degrees Celsius, and a validity
  flag.
- `metadata.json` — camera settings, serial settings, and capture start/stop
  times.

The Pi sends one-byte commands: `?` requests status, `S` starts a capture, and
`X` stops it. The PSoC replies with line-based status messages and sensor
records in this format:

```text
DATA,sequence,light1,light2,temperature_centi_c,temperature_valid
```

