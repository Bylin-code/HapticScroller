# knob_control: closed-loop firmware and laptop dashboard

STM32G431CBT6 + DRV8311H + TLE5012B E1000. SimpleFOC 2.4.0 field-oriented
control with the TLE5012B as the sensor, driven from a local web dashboard over
USB serial. The open-loop test firmware is still in `../coil_step_test`.

## Run it

1. **Flash** (from this directory). Unplug the board, hold BOOT, plug it in, then:
   ```sh
   ~/.platformio/penv/bin/pio run -t upload
   ```
   The upload always ends with `dfu-util: Error during download get_status` /
   `Error 74` after "File downloaded successfully". That is harmless: the chip
   resets as soon as it leaves the bootloader.
2. **Replug normally** (no BOOT). D1 blinks 3 times, then gives a short blink once
   a second: ready, motor off.
3. **Start the dashboard.** It only needs `pyserial`; PlatformIO's Python already
   has it, or use the venv from `../coil_step_test/tools/.venv`:
   ```sh
   ~/.platformio/penv/bin/python tools/knob_dashboard.py
   ```
   Open <http://127.0.0.1:8765>.
4. **Calibrate** (hands off; the knob turns about 45 degrees each way), or press
   **Use saved** once a calibration has been saved. Then pick a mode.

**Stopping:** the STOP button, Esc, Space, the BOOT button on the board, closing
the dashboard tab, or quitting the script all turn the motor off (the last two
through the 1 s host watchdog).

## Modes

| Mode | Target | What runs |
|---|---|---|
| off | | driver asleep (no coil current); encoder still streams |
| torque | current, A | estimated current: voltage = current x phase resistance; above `vel_lim` only braking torque is applied |
| velocity | rad/s | velocity PID; target changes ramp at `prof_a` |
| position | rad from the user zero | trapezoidal profile (`prof_v`, `prof_a`) feeding the angle P loop with velocity feed-forward, then the velocity PID |
| haptic | none | torque from angle and speed: detents + spring + end stops + damping + friction compensation, all added |

The dashboard also has position routines (a list of angles visited in turn,
with a dwell and optional loop) and built-in haptic presets.

## Settings per tab

Each mode tab owns its own copy of the settings shown in the right sidebar
(the sidebar only shows that tab's settings). Clicking a tab sends that tab's
values to the board, then switches mode, so for example the velocity PID can
differ between Velocity and Position. Torque and velocity targets always
restart at 0 when a tab is opened; the position entry and routine fields are
remembered.

- **Save as preset…** stores the current tab's settings under a name;
  **Load** / **Delete** act on the selected preset. Presets are per tab.
- **Reset to defaults** puts the tab back to the firmware startup values
  (haptic effects all 0).
- Values the board limits (for example the current cap) are written back as
  the limited value, with a note in the log.
- Tab settings and presets are saved by the server in
  `tools/dashboard_settings.json`, so they survive reloads and restarts.
- The Off tab holds the settings shared by every mode (calibration voltage,
  telemetry period).

"Current" is an estimate from the phase resistance (`phase_r`, default 0.5 ohm).
There is no current sensing yet, so real current differs with temperature and
back-EMF at speed. The torque readout uses the design value of 18.3 mN.m/A.

## Safety limits (firmware side; the dashboard cannot exceed them)

- Current limit capped by the USB-C level read on CC: 1 A (default USB),
  2 A (1.5 A source), 3 A (3 A source). Default 1 A at startup.
- Voltage amplitude capped at 2.0 V (motor) and 2.5 V (driver).
- While the motor is on: VBUS under 4.4 V for 3 ms, any reading over 5.6 V,
  NTC over about 60 C or open, driver nFAULT, or no host message for 1 s turns
  the motor off and latches a fault. The next mode command (or Clear fault)
  clears it if the condition has gone.
- Calibration runs at `cal_v` (default 0.6 V, about 1.1 A).

## Starting gains (untuned)

| Parameter | Default |
|---|---|
| velocity PID P / I / D | 0.15 A per rad/s / 1.5 / 0 |
| velocity filter Tf | 0.01 s |
| angle P | 15 rad/s per rad |
| velocity limit | 20 rad/s |
| profile | 10 rad/s, 60 rad/s^2 |

If position mode oscillates, lower `vel_p` / `ang_p` first; if it is sluggish
or stops short, raise `vel_i`. Record CSV while tuning.

## Serial protocol

One ASCII line per message, 115200 (ignored, USB CDC). The board only sends
while DTR is set.

Host to board:

| Command | Meaning |
|---|---|
| `mode off\|torque\|velocity\|position\|haptic` | switch mode (needs calibration; clears a gone fault) |
| `t <value>` | target in the mode's unit (position: rad from the user zero) |
| `set <name> <value>` | set a parameter; the board answers with `P,<name>,<value>` (clamped) |
| `get` | all parameters, plus the calibration if any |
| `cal` | run the alignment (moves the rotor) |
| `calset <zero_electric_angle> <dir>` | load a saved calibration (no motion) |
| `zero` | make the current angle 0 |
| `stop` | motor off |
| `clear` | clear a latched fault |
| `enc` | read and decode the TLE5012B STAT register |
| `ping` | heartbeat (any line counts) |

Board to host:

- `T,t_ms,mode,fault,cal,angle_mrad,vel_mrads,target_m,sp_pos_mrad,sp_vel_mrads,iq_mA,uq_mV,vbus_mV,temp_dC,tier,nfault,loop_hz,enc_cdeg,cs_a_mV,cs_b_mV,cs_c_mV,stat`
  every `telem_ms` (default 10 ms). Angles are relative to the user zero.
  `vbus_mV` is the lowest reading since the previous line. `cs_*` are the raw
  DRV8311 sense outputs, sampled at a random point in the PWM cycle, so they
  are only a rough indication. `stat` is the TLE5012B safety-word status
  nibble in hex (active low, `F` = all clear).
- `P,<name>,<value>` parameter values.
- `C,<zero_electric_angle>,<dir>,<pp_check>,<ok>` calibration result.
- `# ...` messages (`# FAULT ...`, `# ERR ...`); any other line is SimpleFOC
  debug output.

Mode numbers: 0 off, 1 torque, 2 velocity, 3 position, 4 haptic. Fault
numbers: 1 driver nFAULT, 2 VBUS low, 3 NTC, 5 VBUS high, 6 watchdog,
7 calibration failed.

## Files

- `src/main.cpp`: firmware.
- `tools/knob_dashboard.py`: serial bridge and web server (127.0.0.1 only).
- `tools/dashboard.html`: the page (no external libraries).
- `tools/knob_calibration.json`: written after a successful calibration.
- `tools/dashboard_settings.json`: per-tab settings and saved presets.
- `tools/logs/`: CSV recordings.
