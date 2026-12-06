# Texture sensor Wokwi simulation

This project simulates the pearl optical/temperature PSoC path and the
Raspberry Pi's UART start/stop control. It does not execute the PSoC Creator
firmware, record real camera images, or model the MLX90614 SMBus device.

## Run

1. Install the Wokwi VS Code extension and a WASI SDK that provides `clang` and
   its WASI sysroot. The Makefile checks for headers under `/opt/wasi-libc` by
   default; if your SDK is elsewhere, pass `WASI_CC=/path/to/clang` and
   `WASI_SYSROOT=/path/to/wasi-sysroot` to `make`.
2. From this directory, run `make`.
3. Open this directory in VS Code and start the simulation from `diagram.json`.
4. Change the PSoC custom chip's `objectTempC` attribute to simulate object
   temperature. Adjust the photoresistor `lux` attributes to vary the optical
   readings.
5. Press **START** to turn on the simulated illumination. The camera indicator
   turns on after the five-second pre-light period. Press **STOP** to stop the
   simulated camera; the illumination remains on for two seconds, then turns
   off. No ultrasonic sensor or LCD is included in the measurement circuit.

The Wokwi model and physical PSoC firmware sample both photoresistor ADC
inputs and temperature about every 250 ms. The UART runs at 115200 baud: `?`
queries status, `S` starts, and `X` stops. Sensor records contain only the two
optical channels and temperature. The PSoC timing report implies about 115385
baud from its 923.077 kHz UART clock and 8x oversampling; confirm the UART
setting in PSoC Creator if it has been changed.

## Physical power and UART wiring

The diagram shows separate 5 V PSoC/sensor and 5.1 V Raspberry Pi rails with
common ground. Power a physical Raspberry Pi 4B from its own regulated 5.1 V,
3 A supply; do not power it from the PSoC rail. The Wokwi sources are ideal
voltage markers and do not simulate supply current limits.

The diagram includes 100 nF ceramic bypass capacitors near the PSoC and
peripheral loads, plus 22 uF bulk capacitors on both rails. On a real board,
place each 100 nF close to its IC supply and ground pins. Check modules for
existing capacitors. Use X7R/X5R 100 nF MLCCs rated at least 10 V and 22 uF
bulk capacitors rated at least 10 V, observing polarity for polarized parts.
Follow the CY8C5888LTI-LP097 hardware guide for the specific VCCD/VCCA network;
those special pins are intentionally not tied to the generic 5 V rail in this
logic-only diagram.

The UART level-shifter chip is a digital pass-through for simulation. For real
hardware, use a suitable 5 V / 3.3 V logic-level translator between the PSoC
UART and Pi GPIO; Raspberry Pi GPIO is not 5 V tolerant. The PSoC rails shown
as 5 V follow the project's generated configuration.

The photoresistor AO signals pass through 39 kΩ series / 10 kΩ-to-ground
dividers before reaching the PSoC ADC pins. This scales a 0–5 V output to at
most 1.02 V, matching the ADC's 1.024 V reference. Verify each physical sensor
module's maximum AO voltage before using these values. For a physical
MLX90614, connect SDA to P12[1] and SCL to P12[0]; check the breakout's supply
voltage and pull-ups. The Wokwi temperature attribute does not simulate that
I²C device. The diagram adds a 1 uF capacitor from each ADC node to analog
ground. Use a steady DC LED driver, keep its current return out of the sensor
ground path, and fix the pearl, LED, and detectors in a dark holder.

## Model boundaries

- The camera LED indicates recording state only; Wokwi does not capture images.
- Wokwi does not model the CY8CKIT-059 onboard status LED on P2[1]; the
  capture-status blink is implemented in the physical PSoC firmware.
- `objectTempC` is a simulator attribute, not an electrical MLX90614 model.
- The photoresistor dividers keep the modeled ADC inputs within its 1.024 V
  reference for sensor outputs up to 5 V.
- The capacitors and power sources are schematic parts; Wokwi does not model
  their real-world filtering or a Raspberry Pi's current draw.
- The standard LED models illumination enable only. It does not model a
  physical LED driver's current or noise.

The Raspberry Pi collection program stores scheduled still images, pearl
optical/temperature sensor data, an observation index, a blank quality-label
CSV, and run metadata. See [raspberry_pi/README.md](../raspberry_pi/README.md)
for the low-noise physical wiring plan, USB camera setup, pin assignments,
hardware checks, and the 10-hour capture command.

The generated `dist/` folder is build output and is not checked in.
