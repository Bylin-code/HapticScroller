# Smooth SimpleFOC coil test

STM32G431CBT6 / DRV8311H firmware. Replaces the original 30-electrical-degree
steps every 300 ms with a roughly 1 kHz continuous field trajectory using
SimpleFOC 2.4.0 sine modulation and hardware complementary 25 kHz PWM.
Quintic easing gives zero speed and acceleration at each sweep endpoint.

This is open-loop voltage control using `BLDCMotor::setPhaseVoltage`, not
sensor-based FOC or measured-current control. The TLE5012B encoder (U5) is read
and streamed over USB for testing, but it is not used for control.

## Encoder streaming and live viewer

After the startup blinks the board enters **hand mode**: the DRV8311 is asleep
(no coil current) and the board streams the TLE5012B angle over USB CDC serial
(`/dev/cu.usbmodem*`) at 200 Hz. A sweep runs only when the host sends `s` or
the BOOT button is pressed; afterwards the board returns to hand mode. Press
BOOT only after power-up, since it is also the BOOT0 pin.

The encoder is read over SSC on SPI1 (PA4 CSQ, PA5 SCK, PA6/PA7 joined to DATA
through R21/R14) with the AVAL read command `0x8021`. PA7 is switched to input
while the sensor answers. The IIF A/B/I outputs (PB6/PB7/PB9) are not used yet.

Stream format, one CSV line per sample (lines starting with `#` are messages):
`t_ms,mode,cmd_cdeg,cmd_mv,enc_cdeg,vbus_mv,stat`, with mode `H` hand, `S`
sweep, `F` stopped on a fault; angles in centidegrees; `vbus_mv` the lowest
VBUS since the previous line; `stat` the TLE5012B safety-word status nibble
(active low, `F` = all good).

Viewer (from this directory, first time only: create the environment):

```sh
python3 -m venv tools/.venv
tools/.venv/bin/pip install pyserial matplotlib
```

Then:

```sh
tools/.venv/bin/python tools/knob_viewer.py            # window: dial + plots
tools/.venv/bin/python tools/knob_viewer.py --text     # terminal readout only
tools/.venv/bin/python tools/knob_viewer.py --csv run.csv
```

Keys in the window: `s` sweep, `z` zero the dial, `x` clear plots, `i` board
info. After each sweep the terminal prints how far the rotor moved compared
with the commanded turn and the pole-pair count that implies.

## Behavior

The original startup LED sequence remains (without the 3 s solid LED). Each
requested sweep is one round at 100% of
the selected tier amplitude. The round ramps the field up, holds for two seconds, spins one full turn forward
and back over 2.88 seconds each, then ramps down. Travel and duration are both
4x the previous version, preserving the average and peak commanded speeds. The driver sleeps when done.
Power-cycle to repeat. Eight pole pairs are inferred from the original comment
that two electrical turns move the knob 90 degrees; verify the rotor magnet
count before treating the mechanical angle as calibrated.

USB CC detection selects 0.9 V for default USB, 1.0 V for a 1.5 A source,
or 1.5 V for a 3 A source, with a hard 2.5 V software cap. The 3 A level
was 2.5 V, but VBUS sagged below 4.4 V on hardware, so it was lowered to 1.5 V
(about 0.36x the resistive power of 2.5 V). The notes below describe the old 2.5 V setting. The 2.5 V setting targets
approximately 2.5x the previous 1.0 V holding torque, with approximately
6.25x the resistive heating at standstill. This is an experimental voltage
ceiling, not an established safe continuous operating point. The legacy test
reported driver heating at 2.2 V; added driver cooling does not protect the
coils. Estimated standstill consumption at 2.5 V is 13.4–17 W, so even a
5 V / 3 A source may sag or trigger shutdown.
VBUS and NTC checks and latched nFAULT shutdown remain; runtime checks also
reject overvoltage and an open NTC. The amplitude uses nominal 5 V duty scaling,
as the original did, and is not a measured current limit.

Pins: PA8/PB13, PA9/PB14, PA10/PB15 are TIM1 complementary PWM pairs;
PB5 is nSLEEP, PB12 nFAULT, PB4 LED, PB0/PB1 CC, PB2 VBUS/2, PA3 NTC.
The Arduino core uses the internal HSI PLL at 170 MHz; ADC clock is HCLK/4.
PB8/BOOT0 is read as the sweep button after boot. USB CDC serial runs on
PA11/PA12 (`-DUSBCON -DUSBD_USE_CDC`).

The build pins STM32 Arduino core 2.12.0 because SimpleFOC 2.4.0 still uses
the core 2.x timer API.

## Build and flash

From this directory:

```sh
pio run
# Enter ROM DFU: unplug, hold BOOT, plug in, then:
pio run -t upload
```

After boot the board waits in hand mode (short heartbeat blink once a second)
and only energizes the coils when a sweep is requested.

Fault LED patterns: rapid blink = driver nFAULT; four blinks then pause = PWM
initialization failure; double blink = supply
undervoltage (VBUS < 4.4 V); five blinks then pause = supply overvoltage
(VBUS > 5.6 V); triple blink = temperature/NTC fault. Fault stops are also reported over USB
as `# STOP ...` lines, and the encoder keeps streaming.

The original bare-register version and its build configuration are preserved
in `legacy/`. Build it separately with `pio run -d legacy`.

References:
- https://docs.simplefoc.com/bldcdriver6pwm
- https://docs.simplefoc.com/foc_theory

`lib_archive = no` is required so the STM32 PWM backend overrides the weak
generic SimpleFOC stubs. Verify `_configure6PWM` is a strong (`T`) symbol in
the linked ELF when changing the build configuration.
