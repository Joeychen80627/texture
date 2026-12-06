# Raspberry Pi data collection

The default workflow uses a USB webcam, records pearl optical and temperature
measurements continuously, and saves still photos at 0, 2, 4, 6, 8, and 10
hours. Start it when the cooked pearls enter the syrup. The PSoC turns on the
illumination, waits five seconds for it to settle, and then signals the Pi to
mark 0H. Press Ctrl+C to stop early; the PSoC finishes its two-second light
shutdown sequence.

## Wiring checklist

The PSoC Creator pin assignment file maps the firmware signals as follows.
These are PSoC port pins, not Raspberry Pi header numbers:

| Signal | PSoC pin | Connect to |
| --- | --- | --- |
| Photoresistor 1 analog output | P3[7] (`Photo_In_1`) | ADC input through a divider if AO can exceed 1.024 V |
| Photoresistor 2 analog output | P0[7] (`Photo_In_2`) | ADC input through a divider if AO can exceed 1.024 V |
| MLX90614 SDA | P12[1] (`I2C_SDA`) | MLX90614 SDA |
| MLX90614 SCL | P12[0] (`I2C_SCL`) | MLX90614 SCL |
| LED control | P2[5] (`RGB_SIG`) | LED driver transistor/MOSFET input |
| Board status LED | P2[1] | CY8CKIT-059 blue User LED; no external wire required |
| UART TX | P12[7] (`Tx_1`) | Pi UART RX through a 5 V/3.3 V level shifter |
| UART RX | P12[6] (`Rx_1`) | Pi UART TX through a level shifter if required by the PSoC I/O voltage |

Leave P2[3] (`Trig`), P2[4] (`Echo`), and P3[0..6] (LCD pins) unwired. They
belong to the old placement display and ultrasonic circuit and are not used by
the pearl-only firmware.

On a CY8CKIT-059, firmware uses P2[1] for the onboard blue User LED. It turns
on when a capture begins, blinks with a one-second cycle while sampling, and
turns off when capture stops. The PSoC sample sequence increments every
nominal 250 ms, so sequence divided by four gives approximate elapsed seconds;
Pi timestamps remain the dataset time reference. This LED is a status
indicator and does not illuminate the pearl.

The Creator TopDesign still contains the old `Trig`, `Echo`, and `LCD_Char`
components and their pin assignments. Remove those three components in PSoC
Creator before the next final build; the binary `.cysch` file cannot be safely
edited as text. Keep the generated design and this wiring table in sync.

Connect grounds together. Power the Pi from its own regulated supply. Do not
connect a 5 V PSoC output directly to a Pi GPIO. Do not drive the LED from a
PSoC pin; use a constant-current LED driver. Check sensor breakout supply and
pull-up arrangements before connecting them. The ultrasonic sensor and LCD are
not part of the measurement setup and should remain disconnected.

Put one pearl in a fixed, opaque, matte-black holder. Keep the DC LED, pearl,
and photoresistors in a fixed geometry so the detectors measure light passing
through or around the pearl rather than room light. Use steady DC LED current;
avoid PWM dimming during data collection. The USB camera connects directly to
the Pi and is mechanically fixed above the holder. A rigid holder and camera
stand replace the old ultrasonic distance measurement.

Drive the LED from a constant-current driver with its own supply. Use the
PSoC's P2[5] only as the driver enable signal; do not power the LED from the
PSoC. If the driver has an enable input, add about 1 kΩ in series from P2[5]
and a 100 kΩ pull-down from enable to ground so the LED stays off during reset.

The ADC uses a 1.024 V reference. For a sensor module whose analog output can
reach 5 V, the existing design uses 39 kΩ in series and 10 kΩ from the ADC
node to ground, reducing 5 V to about 1.02 V. Confirm the actual AO voltage and
divider orientation before powering the PSoC. Do not install that divider
blindly if the sensor already limits its AO output.

For each ADC channel, place a 1 uF ceramic capacitor from the PSoC ADC input
node to analog ground, close to the PSoC. Keep the existing scaling divider;
the capacitor and divider make a low-pass filter for high-frequency pickup.
Route each sensor signal with its ground as a short twisted pair or shielded
pair, away from LED-current and UART wires. Connect the shield at the PSoC end
only. Return LED-driver current directly to the supply star-ground, not through
the photoresistor/PSoC analog-ground path. Join Pi, PSoC, and sensor grounds at
one common point so UART has a reference. Add 100 nF bypassing close to the
PSoC and sensor supply pins, plus local bulk capacitance on the LED-driver
rail.

The MLX90614 measures infrared object temperature. Aim it at the object whose
temperature you intend to record; it does not measure syrup temperature just
because it is near the dish. Use a rigid holder with a marked pearl position
and a fixed camera mount to reproduce the geometry without a distance sensor.

## PSoC Creator build and flash

1. Open `joeychen.cywrk` in PSoC Creator and open `TopDesign.cysch`.
2. Delete `LCD_Char`, `Trig`, and `Echo`. In the DWR Pins tab, remove their
   assignments (`LCD_Char_LCDPort` on P3[0..6], `Trig` on P2[3], and `Echo` on
   P2[4]). Keep both ADC channels, I²C, UART, and `RGB_SIG`. Keep P2[1]
   unassigned to other components for the CY8CKIT-059 onboard status LED.
3. Save, then run **Build > Build Project**. Resolve any pin or component errors
   before programming.
4. Connect the supported programmer/debugger for your PSoC board and choose
   **Debug > Program**. Confirm Creator identifies the target as
   `CY8C5888LTI-LP097`.

The firmware now sends `DATA,sequence,light1,light2,temperature_centi_c,temperature_valid`.
Only connect the measurement wiring after programming, with the board powered
off.

## Raspberry Pi setup

On Raspberry Pi OS, install the USB camera and serial packages:

```sh
sudo apt update
sudo apt install python3-opencv rsync
python3 -m venv --system-site-packages .venv
.venv/bin/pip install -r raspberry_pi/requirements.txt
```

The default USB camera is `/dev/video0` (OpenCV index 0). Check camera devices
with `v4l2-ctl --list-devices` if installed; select another with
`--camera-index`. The CSI camera remains available with
`--camera-backend picamera2` after installing `python3-picamera2`.

Enable hardware serial in `sudo raspi-config`: enable the serial port and
disable the login shell over it, then reboot. The default PSoC link is
115200 baud. Use `/dev/serial0` for the Pi header UART or pass the USB-UART
device, such as `/dev/ttyUSB0`, with `--port`.

Before placing food or starting a long run, check that both connections work.
The check briefly turns on the PSoC illumination, waits for its five-second
warm-up, collects three seconds of sensor records, then stops without saving a
dataset. The PSoC LED driver will be active during this check:

```sh
.venv/bin/python raspberry_pi/capture.py --check-only
```

Then run a 30-second capture to verify the image and sensor files, framing,
scale, focus, illumination, and optical sensor response:

```sh
.venv/bin/python raspberry_pi/capture.py \
  --duration 30 \
  --experiment-id wiring-check \
  --batch-id wiring-check-01 \
  --output captures
```

When those look right, start the 10-hour experiment:

```sh
.venv/bin/python raspberry_pi/capture.py \
  --port /dev/serial0 \
  --camera-backend usb \
  --duration 36000 \
  --experiment-id syrup-soak-study \
  --batch-id cook-YYYY-MM-DD-01 \
  --sync-target researcher@computer:/data/texture \
  --output captures
```

USB capture is still-image-only by design, avoiding a very large video file.
The default scheduled images are at 0H through 10H every two hours. Change
them with `--image-interval-hours` and `--max-timepoint-hours`. To use a CSI
camera and also save video, select `--camera-backend picamera2 --record-video`.

Replace `researcher@computer:/data/texture` with the receiving computer's SSH
login and destination directory. Create that directory and configure SSH key
login from the Pi first. `rsync` copies the completed run after capture stops;
the Pi keeps its local copy under `captures/` as well. If you do not want
automatic transfer, omit `--sync-target` and copy the run directory later.

Each run creates a directory containing:

- `video.h264` — optional CSI camera stream, recorded at 1280x720 and 30 FPS
  when `--camera-backend picamera2 --record-video` is selected.
- `sensors.csv` — Pi monotonic and UTC timestamps, sequence number, both raw
  photoresistor readings, object temperature in centi-degrees Celsius, and
  temperature validity. Distance and unrelated room measurements are omitted.
- `images/` — JPEG stills at the configured timepoints, including 0H.
- `observations.csv` — scheduled timepoint, actual elapsed time, host event
  timestamp (capture request for captured images), image path, and status. A
  missed timepoint is marked `missed`; it is not silently represented by a
  late image. Timepoints after an early stop are marked `not_reached`.
- `labels.csv` — blank rows for recording measured texture metrics and sensory
  scores at each planned timepoint, including metric units.
- `metadata.json` — camera and serial settings, experiment and batch IDs,
  schedule, and capture start/stop times.

The Pi sends one-byte commands: `?` requests status, `S` starts a capture, and
`X` stops it. The PSoC replies with line-based status messages and only the
pearl optical/temperature measurements in this format:

```text
DATA,sequence,light1,light2,temperature_centi_c,temperature_valid
```

The capture software can still parse older records with a trailing distance
field for compatibility, but it does not save that unrelated value.

## Dataset and model preparation

The capture pipeline records synchronized observations but does not yet train a
predictor: that requires measured quality labels. Fill in `labels.csv` for each
timepoint with a consistent instrument metric (for example, texture-analyzer
hardness) and/or a sensory score, and record the metric name and units.

For an initial small dataset, derive image features (pearl size distribution
and a calibrated edge-translucency measure) and combine them with sensor
readings, elapsed time, and batch conditions in a CatBoost or LightGBM model.
Keep all observations from a cooking batch together when splitting training
and test data. Consider a CNN-plus-sensor fusion model only after collecting
enough independent batches; six timepoints from one batch are not six
independent experiments.

Keep camera-to-dish distance, scale, illumination, exposure, and white balance
fixed. The MLX90614 reports infrared object temperature; confirm it measures
the temperature relevant to the experiment rather than assuming it is the
syrup temperature.

