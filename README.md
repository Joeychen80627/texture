# Pearl texture study

This project collects synchronized pearl optical readings, object temperature,
and scheduled camera images during a 0–10 hour syrup soak.

## Measurement path

- Two photoresistor channels connect to the PSoC ADC. Their AO signals are
  divided to fit the 1.024 V ADC reference and filtered with 1 uF capacitors.
- A steady DC LED illuminates the fixed pearl holder. PSoC pin P2[5] controls
  the LED driver's enable input; the PSoC pin does not power the LED.
- The MLX90614 connects to the PSoC I²C bus. Temperature readings with invalid
  SMBus PEC are marked invalid.
- PSoC UART sends sequence, both raw ADC readings, object temperature, and its
  validity flag to the Raspberry Pi. The Pi timestamps received records and
  saves USB camera images at 0, 2, 4, 6, 8, and 10 hours.
- On a CY8CKIT-059, the blue User LED on P2[1] turns on at capture start and
  blinks once per second while readings are collected. The sample sequence
  advances every nominal 250 ms, so it also serves as an approximate elapsed
  time counter (sequence ÷ 4 = seconds); the Raspberry Pi timestamps remain
  the dataset's time reference.

The ultrasonic sensor and LCD have been removed from the runtime firmware and
Wokwi diagram. Their old component definitions and pin assignments still
remain in the PSoC Creator design; remove them from `TopDesign.cysch` and the
DWR Pins tab before the next final build. The two KiCad projects in `circuit/`
are placeholders, not manufacturing schematics or PCB layouts. Use the wiring
table and noise-control details in [raspberry_pi/README.md](raspberry_pi/README.md)
for physical hookup.

## Implementation sequence

1. In PSoC Creator, open `joeychen.cywrk`, remove `LCD_Char`, `Trig`, and `Echo`,
   remove their pin assignments, then build and program the
   `CY8C5888LTI-LP097` target.
2. With power off, wire the ADC channels, MLX90614, P2[5] LED-driver enable,
   and level-shifted UART as listed in the Raspberry Pi wiring guide. Leave
   P2[1] for the CY8CKIT-059 onboard User LED, and leave P2[3], P2[4], and
   P3[0..6] disconnected.
3. On Raspberry Pi OS, install OpenCV and `rsync`, create the Python virtual
   environment, and install `raspberry_pi/requirements.txt`.
4. Run `python raspberry_pi/capture.py --check-only`, then make a 30-second
   capture and inspect its CSV and first image.
5. Start a 36,000-second run with a unique `--batch-id`. Set `--sync-target` to
   copy the completed dataset to the research computer.
6. After each scheduled timepoint, enter measured texture or sensory ground
   truth in that run's `labels.csv`.

See [raspberry_pi/README.md](raspberry_pi/README.md) for complete wiring,
installation, and capture commands. See [texture/README.md](texture/README.md)
for the Wokwi simulation.

## Current limits

- PSoC Creator has not yet been used to save/build the design after removing
  the old display and ultrasonic components.
- The KiCad schematic and PCB files are empty placeholders.
- The capture pipeline stores data and label templates; image feature
  extraction and model training are not implemented. Start with calibrated
  image measurements plus a tabular model, and split validation by cooking
  batch.
- Wokwi builds require a WASI SDK. Set `WASI_CC` and `WASI_SYSROOT` when its
  sysroot is not under `/opt/wasi-libc`.
