# PCB Motor Knob: technical reference

Written 2026-12-13. Checked against the KiCad files in `/Users/bradylin/Documents/KiCad/9.0/projects/PCBKnob1` on that date. Updated later on 2026-12-13 with the first bench results and firmware (marked **[BENCH]**).

## 0. How to read this document

Every fact below carries one of these sources. Treat them differently.

| Tag | Meaning |
|---|---|
| **[PCB]** | Read or measured directly from the current `.kicad_pcb` / `.kicad_sch` / production files in PCBKnob1. Reliable for what was drawn. |
| **[SHEET]** | Calculated by the design workbook (`pcb_motor_design.xlsx`) with the as-built inputs. A model, not a measurement. It includes a 0.8 derating on the ideal field. |
| **[DS]** | From a manufacturer datasheet or JLCPCB's own part library, checked during the project. |
| **[DISC]** | Decided or advised in conversation. Mechanical items in particular were never checked against the CAD. |
| **[UNVERIFIED]** | From memory of chip documentation. Check before relying on it. |
| **[BENCH]** | Observed on the physical board with the firmware in `HapticKnob/firmware/coil_step_test`. Seen working, not measured with instruments unless stated. |

Most of this document has not been measured on a physical board. Items tagged **[BENCH]** were observed on the board that arrived around 2026-12-05; section 13 summarises the firmware and bench results so far.

State of the PCBKnob1 files on 2026-12-13:
- Stator PCB last saved 2026-11-24 06:40 UTC. Its content is identical to the corrected board from 2026-11-23 (after the U4 footprint fix).
- Stator production files (Gerber zip, BOM, positions) generated 2026-11-23 23:47 UTC from that same corrected board.
- Stator schematic unchanged since 2026-11-21. Breakout schematic, PCB and production files unchanged since 2026-11-21.
- The folder was moved: the projects used to live in `projects/PCB_Motor_Knob` and `projects/PCB_Motor_Knob_USB_Breakout`; both are now under `projects/PCBKnob1/`. Old absolute paths inside `layout_scripts` still point at the old location.


## 1. What the project is

A haptic knob about 100 mm across, driven by a motor whose stator is a printed circuit board. The board stays still. The knob carries only permanent magnets, a steel ring and a small encoder magnet. Firmware is meant to create detents, end stops, springs and "frictionless" spinning by controlling torque.

Requirements stated by the owner **[DISC]**:
- Stationary PCB stator, magnets only in the moving knob, 3D-printed PLA cap, off-the-shelf neodymium magnets.
- Maximise haptic feel and responsiveness. Prefer snappier over stronger. Detent response above 20 Hz. Able to simulate physics such as spinning indefinitely.
- Very precise control of position, speed and acceleration when no hand is on the knob.
- Powered from a plain USB cable at 5 V, 3 A. No USB-PD negotiation.
- Made by JLCPCB, 4 layers, 1 oz copper, parts from JLCPCB's in-stock assembly catalogue, common and replaceable. Hand assembly must remain possible.
- USB connector on a separate small breakout board, joined to the stator by a small, common JST cable.
- Board centre is solid (no hole); the board is held by M3 screws; three mounting screws.
- Both boards 1.6 mm thick.


## 2. System architecture

```
USB-C cable (5 V)
   |
[USB breakout board]  USB-C receptacle, 5.1 k CC pull-downs, TVS, ESD array
   |
8-wire JST PH cable, straight-through (GND, VBUS, CC1, D+, D-, CC2, VBUS, GND)
   |
[Stator board, 100 mm round, 4 layers]
   VBUS 5 V ---> DRV8311H motor driver ---> 12 printed coils (3 phases, star)
   VBUS 5 V ---> AP2112K 3.3 V regulator ---> STM32G431, TLE5012B, LEDs
   STM32G431:  6 PWM lines to the driver, 3 current-sense ADC inputs,
               SPI + A/B/index from the angle sensor, USB FS device,
               VBUS / CC / temperature sensing, SWD, UART test pads
   TLE5012B at the exact board centre reads a diametric magnet in the knob
   |
air gap (0.5 mm design value)
   |
[Rotor / knob]  16 magnets on a steel backing ring, printed cap, encoder magnet,
                carried on a bearing
```

All stator electronics are on the bottom face. The magnets face the top face.


## 3. Files and where things are

`/Users/bradylin/Documents/KiCad/9.0/projects/PCBKnob1/` **[PCB]**

| Path | Contents |
|---|---|
| `PCB_Motor_Knob/PCB_Motor_Knob.kicad_sch` / `.kicad_pcb` / `.kicad_pro` | Stator schematic (one sheet), board and project. KiCad 9.0.1. |
| `PCB_Motor_Knob/PCB_Motor_Knob.pretty/` | Project footprint library. Holds the corrected DRV8311H footprint. |
| `PCB_Motor_Knob/PCB_Motor_Knob.kicad_sym` | Project symbol library. |
| `PCB_Motor_Knob/production/` | JLCPCB upload set: `PCB_motor_stator_-_12_coils_16_poles_4_layers.zip` (Gerbers and drill), `bom.csv`, `positions.csv`, `designators.csv`, `netlist.ipc`, and a `backups` folder of earlier sets. |
| `PCB_Motor_Knob/layout_scripts/` | Working files from the scripted layout: `run.py` (script run through a small KiCad plugin), DRC reports, autorouter session files, JSON dumps. Not needed to build the board. |
| `PCB_Motor_Knob/PCB_Motor_Knob-backups/` | KiCad automatic backups, 2026-11-20 to 2026-11-24. |
| `PCB_Motor_Knob_USB_Breakout/` | Breakout schematic, board, project and its own `production/` set. |

Other project material:
- Design workbook `pcb_motor_design.xlsx` (sheets `Design` and `Turns`). It was produced for the owner earlier in the project and is not stored in PCBKnob1.
- `PCB_Motor_Knob_bringup.md`: bring-up and USB programming notes written 2026-12-05.
- Mechanical CAD: Onshape document "PCB Motor Knob", `https://cad.onshape.com/documents/a3c217c301d3a897ad6f784e/w/ae1b7f0d5ae461705bdf1f31/e/b1add2b031731c06e8911152` (assembly tab "Master").
- Fabrication files are produced by the "Fabrication Toolkit" KiCad plugin (Tools > External Plugins).


## 4. Motor design

### 4.1 Topology
| Item | Value | Source |
|---|---|---|
| Machine type | Axial-flux, coreless (no iron in the stator), single-sided rotor with steel backing | SHEET |
| Stator coils | 12, one every 30 degrees | PCB |
| Rotor poles | 16 magnets, alternating north and south, magnetised through their thickness | SHEET |
| Pole pairs | 8 | SHEET |
| Phases | 3, star (wye) connected | PCB |
| Coils per phase | 4, all in parallel (1 in series x 4 parallel) | PCB |
| Electrical angle between neighbouring coils | 240 degrees | SHEET |
| Phase distribution factor | 1 | SHEET |
| Electrical to mechanical | electrical angle = 8 x mechanical angle; one electrical turn = 45 degrees of knob | SHEET |
| Copper layers used by each coil | all 4 | PCB |

Why 12 coils and 16 poles: three coils per four poles gives a balanced three-phase winding with every coil of a phase exactly in phase with the others, so they can be paralleled without circulating current. All coils in parallel suits a 5 V supply (low resistance, high current).

### 4.2 Magnets and rotor magnetic circuit
| Item | Value | Source |
|---|---|---|
| Magnet | 20 x 10 x 3 mm neodymium block, 3 mm is the magnetised direction | SHEET |
| Supplier noted in the sheet | Amazon "Caturledas" 20 x 10 x 3 mm; grade not stated | SHEET |
| Assumed grade | N35, remanence 1.2 T (assumption until tested; N42 about 1.30 T, N52 about 1.42 T) | SHEET |
| Orientation | 20 mm length points radially, 10 mm width runs around the ring | SHEET |
| Magnet ring inner / outer / mean radius | 27 / 47 / 37 mm | SHEET |
| Angle between magnet centres | 22.5 degrees | SHEET |
| Pole pitch at mean radius | 14.53 mm; magnets fill 0.69 of it | SHEET |
| Gap between magnets, inner edge / outer edge | 0.54 mm / 8.43 mm | SHEET |
| Mass per magnet | 4.5 g (16 magnets = 72 g) | SHEET |
| Steel backing ring | 27 to 47 mm radius, 1.22 mm thick, 1008 mild steel (a SendCutSend stock gauge), 44.5 g | SHEET |
| Flux density in the steel ring | 1.49 T at 1.22 mm (limit taken as 1.8 T) | SHEET |
| Design air gap, magnet face to board top | 0.5 mm | SHEET |

The steel ring sits behind the magnets (on the side away from the board). It closes the flux between neighbouring magnets and raises the field at the coils.

### 4.3 Axial stack, measured from the board's bottom face **[SHEET]**
| Position | Height |
|---|---|
| Board top face | 1.6 mm |
| Magnet face (0.5 mm gap) | 2.1 mm |
| Back of magnets | 5.1 mm |
| Back of steel ring | 6.32 mm |

### 4.4 Field model inputs **[SHEET]**
- Magnet face to first copper layer 0.54 mm. The sheet assumes the four copper layers are evenly spaced 0.52 mm apart; the real stackup is not even (section 6.2), but the mean depth is the same.
- Field at mean radius: 0.44 T at the nearest layer, 0.31 T at the farthest (fundamental amplitude, steel treated as a mirror).
- Derating of 0.8 applied to the ideal model for fringing, leakage and weak magnets.


## 5. Stator coils as built **[PCB]**

Coordinates: KiCad board coordinates, x to the right, y downward, viewed from the top (F.Cu) face. The board centre is (100, 100). Angles are atan2(y - 100, x - 100), so a positive angle is clockwise on screen.

### 5.1 One coil
| Item | Value |
|---|---|
| Shape | Annular sector (a wedge): concentric arcs about the board centre joined by straight radial sides, corners rounded at 0.6 mm centreline radius |
| Trace width | 0.65 mm |
| Centre-to-centre spacing of turns | 0.8 mm, so 0.15 mm gap between turns |
| Turns | 37.88 in total per coil over 4 layers, about 9.47 per layer |
| Outermost turn, centreline | inner arc at 24.45 mm radius, outer arc at 49.05 mm radius |
| Innermost turn, centreline | inner arc about 30.86 mm, outer arc 41.85 mm |
| Inner arcs (centrelines) | 24.45, 25.25, 26.05, 26.85, 27.65, 28.45, 29.25, 30.05 mm, plus one at 30.86 mm |
| Outer arcs (centrelines) | 41.85, 42.65, 43.45, 44.25, 45.05, 45.85, 46.65, 47.45, 48.25, 49.05 mm |
| Extra start arc on the inner layers | 23.55 mm radius (In1 and In2) |
| Half-width of the coil at 36.5 mm radius | 9.31 mm to the outermost centreline (the edge of the 30 degree sector is at 9.78 mm on the same cut) |
| Open centre of the coil | about 11 mm radially (between 30.86 and 41.85 mm), about 3.7 to 5.4 mm wide at 36.5 mm radius |
| Copper length per coil | about 556 mm (B.Cu), 562 mm (In2), 563 mm (In1), 558 mm (F.Cu); about 2240 mm in total |
| Outer copper edge to board edge | 0.625 mm (49.375 mm against a 50 mm board radius) |

The design sheet's 10 turns per layer is slightly more than what fitted (9.47), so the sheet's torque constant is a few percent optimistic. The traces were drawn at 0.7 mm and later narrowed to 0.65 mm on the same centrelines to widen the gap from 0.10 to 0.15 mm.

### 5.2 Path of the current through one coil
Starting at the neutral end and ending at the phase bus:

1. Net tie on B.Cu at 23.1 mm radius (joins the coil to the NEUTRAL ring).
2. Spiral on B.Cu.
3. Via, then spiral on In2.Cu.
4. Via, then spiral on In1.Cu.
5. Via, then spiral on F.Cu.
6. Out to the phase bus ring at 22.2 mm radius. Phase A's ring is on F.Cu. Phase B coils drop through one more via to In1.Cu, phase C coils to In2.Cu.

All four layers turn in the same rotational sense (the spirals alternate inward and outward so the turns add). All twelve coils are wound in the same sense: the measured winding number is the same sign and size for every coil.

Vias inside each coil sit at 39.4 mm and 40.6 mm radius (in the open centre) and at 23.55 mm radius (inner end). Phase B and C coils have one more at 22.7 mm. All are 0.6 mm pad, 0.3 mm drill.

### 5.3 Coil positions and phase assignment
| Coil centre angle (deg) | Phase | Net tie |
|---|---|---|
| 0 | A | NT4 |
| 30 | B | NT8 |
| 60 | C | NT12 |
| 90 | A | NT3 |
| 120 | B | NT7 |
| 150 | C | NT11 |
| 180 | A | NT2 |
| -150 | B | NT6 |
| -120 | C | NT10 |
| -90 | A | NT1 |
| -60 | B | NT5 |
| -30 | C | NT9 |

Clockwise seen from the top the order is A, B, C. Counter-clockwise it is A, C, B, which is how the board's title block words it ("coil 1 is centred on +X, phase order A, C, B").

Electrical phase of each coil set (8 pole pairs): A at 0, B at 240, C at 120 electrical degrees. Which way the rotor turns for a given drive sequence has not been established; find it on the bench and fix the sign in firmware.

Net ties (each is a 2-pad 0.5 mm tie on B.Cu at 23.1 mm radius, pad 1 on the phase net, pad 2 on NEUTRAL):

| Net tie | Phase | X (mm) | Y (mm) | Angle (deg, KiCad) |
|---|---|---|---|---|
| NT2 | A | 77.5751 | 94.4571 | -166.1 |
| NT6 | B | 83.3509 | 83.9873 | -136.1 |
| NT10 | C | 93.5878 | 77.808 | -106.1 |
| NT1 | A | 105.543 | 77.5751 | -76.1 |
| NT5 | B | 116.013 | 83.3509 | -46.1 |
| NT9 | C | 122.192 | 93.5878 | -16.1 |
| NT4 | A | 122.425 | 105.543 | 13.9 |
| NT8 | B | 116.649 | 116.013 | 43.9 |
| NT12 | C | 106.412 | 122.192 | 73.9 |
| NT3 | A | 94.4571 | 122.425 | 103.9 |
| NT7 | B | 83.9873 | 116.649 | 133.9 |
| NT11 | C | 77.808 | 106.412 | 163.9 |

### 5.4 Connection rings
Four rings share one radius, one per copper layer, each 1.6 mm wide with its centreline at 22.2 mm radius:

| Layer | Net |
|---|---|
| F.Cu (top) | PHASE_A |
| In1.Cu | PHASE_B |
| In2.Cu | PHASE_C |
| B.Cu (bottom) | NEUTRAL |

Each ring is drawn as a series of arcs with short narrower links (0.6 to 0.8 mm) where it passes obstacles. Each phase ring connects inward through one via near 20.85 mm radius to a short wide track and then to the driver. Test pads: TP1 (A), TP2 (B), TP3 (C) on the bottom, TP4 (NEUTRAL) on the top.

### 5.5 Coil resistance
| Quantity | Value | Basis |
|---|---|---|
| One coil, 20 C | about 1.69 ohm | PCB copper length, 0.65 mm x 35 um, 1.72e-8 ohm.m |
| One phase (4 coils in parallel), 20 C | about 0.42 ohm | same, excludes rings and vias |
| One phase, about 60 C | about 0.49 ohm | same, 2.0e-8 ohm.m |
| One phase in the design sheet | 0.505 ohm | SHEET, assumes 10 turns per layer and warm copper |
| Expected multimeter reading, phase to phase | about 0.85 to 1.0 ohm | twice the phase value |
| Expected reading, phase to neutral (TP4) | about 0.42 to 0.5 ohm | |

Real copper thickness from the factory varies, so expect some spread.


## 6. Stator board

### 6.1 Outline and mounting **[PCB]**
- Round, 100 mm diameter, centre at (100, 100). No centre hole.
- Three M3 mounting holes, 3.2 mm, non-plated footprints `MountingHole_3.2mm_M3`, on an 18 mm radius at (100, 82), (115.588, 109) and (84.412, 109): angles -90, 30 and 150 degrees.
- A keep-out area (no tracks, no vias) surrounds each mounting hole on F.Cu and B.Cu.
- Title block: "PCB motor stator - 12 coils, 16 poles, 4 layers".

### 6.2 Stackup as drawn in KiCad **[PCB]**
| Layer | Thickness (mm) |
|---|---|
| Top solder mask | 0.01 |
| F.Cu | 0.035 |
| Prepreg | 0.2104 |
| In1.Cu | 0.035 |
| Core | 1.0192 |
| In2.Cu | 0.035 |
| Prepreg | 0.2104 |
| B.Cu | 0.035 |
| Bottom solder mask | 0.01 |
| Total | 1.6 |

Ordered as 4 layers, 1.6 mm, 1 oz outer and 1 oz inner copper. The factory's real stackup may differ slightly from these figures.

### 6.3 How the layers are used **[PCB]**
| Layer | Inside about 20 mm radius | 22.2 mm ring | 23.5 to 49.4 mm |
|---|---|---|---|
| F.Cu | VBUS pour (between 6.9 and 20.3 mm radius, part of the circle), a few signal tracks, top test pads | PHASE_A ring | coils |
| In1.Cu | GND plane, a filled circle of 20.3 mm radius | PHASE_B ring | coils |
| In2.Cu | signal routing | PHASE_C ring | coils |
| B.Cu | all components and most routing | NEUTRAL ring | coils |

No copper pour or other metal lies between 24 and 49.5 mm radius apart from the coils. That is deliberate: pours under the magnets would act as an eddy-current brake.

### 6.4 Design rules in the project **[PCB]**
- Board minimums: clearance 0.127 mm, track 0.127 mm, via diameter 0.5 mm, hole 0.2 mm, annular ring 0.13 mm, copper to edge 0.5 mm, hole to hole 0.25 mm.
- Net class Default: clearance 0.15 mm, track 0.2 mm, via 0.6 / 0.3 mm.
- Net class Power (VBUS, GND, +3V3, +3.3VA, PHASE_*, NEUTRAL, DRV_AVDD, DRV_CP): clearance 0.15 mm, track 0.5 mm, via 0.6 / 0.3 mm.
- Vias on the board: 190 of 0.6 / 0.3 mm and 15 of 0.5 / 0.2 mm, 205 in total. 21 on VBUS, 59 on GND.
- 90 footprints: 83 on the bottom, 7 on the top (three mounting holes and test pads TP4, TP7, TP8, TP10).

### 6.5 Design rule check status **[PCB]**
Last run 2026-11-23 in KiCad after the U4 fix: 0 errors, 0 unconnected items, 16 warnings. The warnings are cosmetic: 8 "track has unconnected end" on coil arcs, 3 mounting-hole footprints that differ from the library copy, 5 silkscreen overlaps. Schematic parity: only the three mounting holes are extra (they are not in the schematic). Pad-to-net comparison against the schematic: 248 of 248 pads match.


## 7. Stator electronics

### 7.1 Power
- VBUS (5 V) arrives on J1 pins 2 and 7. Bulk capacitance: C1, C2, C3 (22 uF each), C21 (10 uF).
- VBUS feeds the motor driver directly (VM and VIN_AVDD) and the 3.3 V regulator.
- U2 AP2112K-3.3 (600 mA LDO) makes +3V3. Its enable pin is tied to VBUS, so it is always on. C6 1 uF in, C7 1 uF out.
- +3.3VA is +3V3 through ferrite bead FB1 (600 ohm at 100 MHz). It supplies the MCU's VDDA and VREF+, the NTC divider and the driver's CSAREF.
- The driver's own 3.3 V regulator output (AVDD, C24 2.2 uF) is not used for anything else.
- There is no reverse-polarity or over-current protection on the stator board. The TVS diode is on the breakout.

### 7.2 Microcontroller: STM32G431CBT6 (U3) **[PCB] for connections**
LQFP-48, Cortex-M4F, 128 KB flash, 32 KB RAM. No crystal: PF0 and PF1 are unconnected, so the internal oscillator must be used, with HSI48 and clock recovery for USB.

| Pin no. | Port | Net | Goes to | Intended peripheral |
|---|---|---|---|---|
| 1 | VBAT | +3V3 | | |
| 2, 3, 4 | PC13, PC14, PC15 | not connected | | |
| 5, 6 | PF0, PF1 | not connected | | |
| 7 | PG10 / NRST | NRST | J2 pin 10, TP10, C19 100 nF to GND | reset |
| 8 | PA0 | CS_A | driver SOA through R18 1 k, C29 1 nF | ADC1_IN1 [UNVERIFIED channel] |
| 9 | PA1 | CS_B | driver SOB through R19 1 k, C30 1 nF | ADC1_IN2 [UNVERIFIED] |
| 10 | PA2 | CS_C | driver SOC through R20 1 k, C31 1 nF | ADC1_IN3 [UNVERIFIED] |
| 11 | PA3 | NTC | R11 / TH1 divider, C28 | ADC1_IN4 [BENCH: reads in range] |
| 12 | PA4 | ENC_CSQ | encoder CSQ through R16 100 ohm | GPIO chip select |
| 13 | PA5 | ENC_SCK | encoder SCK through R15 100 ohm | SPI1_SCK [BENCH: works; AF set by the Arduino core pin map] |
| 14 | PA6 | ENC_MISO | encoder DATA through R21 100 ohm | SPI1_MISO [BENCH] |
| 15 | PA7 | ENC_MOSI | encoder DATA through R14 470 ohm | SPI1_MOSI [BENCH]; firmware switches it to input while the sensor answers |
| 16 | PB0 | CC1_SENSE | CC1 through R12 10 k | ADC1_IN15 [BENCH: plausible, see 13.3] |
| 17 | PB1 | CC2_SENSE | CC2 through R13 10 k | ADC1_IN12 [BENCH: plausible, see 13.3] |
| 18 | PB2 | VBUS_SENSE | R3 / R4 divider, C5 | ADC2_IN12 [BENCH: reads about 5.20 V idle] |
| 19 | VSSA | GND | | |
| 20 | VREF+ | +3.3VA | | |
| 21 | VDDA | +3.3VA | | |
| 22 | PB10 | UART_TX | TP5 | USART3_TX, AF7 [UNVERIFIED AF] |
| 23 | VSS | GND | | |
| 24 | VDD | +3V3 | | |
| 25 | PB11 | UART_RX | TP6 | USART3_RX, AF7 |
| 26 | PB12 | DRV_nFAULT | driver nFAULT, R7 5.1 k pull-up | GPIO input, low = fault |
| 27 | PB13 | INLA | driver INLA | TIM1_CH1N [BENCH: coils energise] |
| 28 | PB14 | INLB | driver INLB | TIM1_CH2N [BENCH] |
| 29 | PB15 | INLC | driver INLC | TIM1_CH3N [BENCH: SimpleFOC's STM32 6PWM backend sets the right AF] |
| 30 | PA8 | INHA | driver INHA | TIM1_CH1 [BENCH] |
| 31 | PA9 | INHB | driver INHB | TIM1_CH2, AF6 |
| 32 | PA10 | INHC | driver INHC | TIM1_CH3, AF6 |
| 33 | PA11 | USB_D- | J1 pin 5 | USB FS device [BENCH: DFU and CDC work] |
| 34 | PA12 | USB_D+ | J1 pin 4 | USB FS device [BENCH] |
| 35 | VSS | GND | | |
| 36 | VDD | +3V3 | | |
| 37 | PA13 | SWDIO | J2 pin 2 | SWD |
| 38 | PA14 | SWCLK | J2 pin 4 | SWD |
| 39 | PA15 | not connected | | |
| 40 | PB3 | SWO | J2 pin 6 | SWO |
| 41 | PB4 | LED | R6 220 ohm to D1 | GPIO output, high = on |
| 42 | PB5 | DRV_nSLEEP | driver nSLEEP, R17 100 k pull-down | GPIO output, high = driver awake |
| 43 | PB6 | ENC_A | encoder IFA through R22 470 ohm | TIM4_CH1, AF2 [UNVERIFIED AF] |
| 44 | PB7 | ENC_B | encoder IFB through R23 470 ohm | TIM4_CH2, AF2 |
| 45 | PB8 / BOOT0 | BOOT0 | SW1 to +3V3, R5 10 k pull-down | leave as input; firmware reads it after boot as a button (high = pressed) |
| 46 | PB9 | ENC_I | encoder IFC through R24 470 ohm | GPIO input / interrupt |
| 47 | VSS | GND | | |
| 48 | VDD | +3V3 | | |

The pin functions of all 48 pins were compared with JLCPCB's own symbol for this part and agree **[DS]**.

There is no reset button and no crystal. USB D+ and D- have no series resistors on the stator; ESD protection is on the breakout.

### 7.3 Motor driver: TI DRV8311H (U4)
Three half-bridges with built-in current sensing, 3 to 20 V supply, about 210 milliohm total on-resistance per half-bridge (high side plus low side), hardware-pin configured (no SPI) **[DS]**.

Pin connections **[PCB]**:

| Pin | Name | Net |
|---|---|---|
| 1 | nFAULT | DRV_nFAULT |
| 2 | CSAREF | +3.3VA |
| 3 | SOC | DRV_SOC |
| 4 | SOB | DRV_SOB |
| 5 | SOA | DRV_SOA |
| 6 | CP | DRV_CP (C23 100 nF to VBUS) |
| 7 | VIN_AVDD | VBUS |
| 8 | VM | VBUS |
| 9 | PGND | GND |
| 10 | OUTA | PHASE_A |
| 11 | OUTB | PHASE_B |
| 12 | OUTC | PHASE_C |
| 13 | INHC | INHC |
| 14 | INHB | INHB |
| 15 | INHA | INHA |
| 16 | AGND | GND |
| 17 | AVDD | DRV_AVDD (C24 2.2 uF) |
| 18 | INLA | INLA |
| 19 | INLB | INLB |
| 20 | INLC | INLC |
| 21 | GAIN | DRV_GAIN (R10 0 ohm to GND) |
| 22 | SLEW | DRV_SLEW (R9 47 k to GND) |
| 23 | MODE | DRV_MODE (R8 0 ohm to GND) |
| 24 | nSLEEP | DRV_nSLEEP (R17 100 k to GND) |
| 25 | thermal pad | GND |

Configuration that results **[DS]**:

| Strap | Setting |
|---|---|
| MODE tied to GND | 6x PWM mode, 9 A over-current level |
| GAIN tied to GND | current sense gain 0.25 V/A |
| SLEW 47 k to GND | 75 V/us output slew rate |
| CSAREF on 3.3 V | sense outputs centred on 1.65 V, range about +/-6.6 A |

6x PWM truth table per phase: INH high and INL low drives the output high; INH low and INL high drives it low; both low or both high leaves it floating. On the hardware variant the dead time and propagation delay are fixed by the SLEW setting, and over-current and over-temperature faults retry automatically after 5 ms **[DS]**.

Current is measured in the low-side switch, so it is valid only while that switch is on. Sense formula: I = (V - 1.65 V) / 0.25 V/A; sign convention **[UNVERIFIED]**. Each sense output has a 1 k / 1 nF low-pass (corner about 159 kHz) before the ADC.

Footprint: a project-library footprint drawn to TI's land pattern for the RRW0024A package (drawing 4226921/B). 3 x 3 mm, 0.4 mm pitch, pins 1 to 7 and 13 to 19 on the two 7-pin sides, 8 to 12 and 20 to 24 on the two 5-pin sides, the 5-pin rows offset 0.13 mm from centre, lands 0.47 x 0.2 mm on a 2.93 mm span, 1.9 mm thermal pad with four through vias. It matches JLCPCB's footprint for C5218862 pad for pad **[DS]**. U4 sits at (85.7, 98.83) on the bottom.

### 7.4 Angle sensor: Infineon TLE5012B E1000 (U5)
- At the exact board centre (100, 100), bottom face, SO-8 (PG-DSO-8). It senses a diametrically magnetised magnet on the rotor axis through the board.
- Pins **[PCB]**: 1 IFC to ENC_I, 2 SCK, 3 CSQ, 4 DATA, 5 IFA to ENC_A, 6 VDD (+3V3), 7 GND, 8 IFB to ENC_B. C26 100 nF and C27 1 uF on +3V3 sit beside it.
- Two interfaces are wired. SPI-like 3-wire "SSC": one bidirectional DATA line, reached from MOSI through 470 ohm and read on MISO through 100 ohm. Incremental A / B / index on IFA / IFB / IFC, each through 470 ohm.
- The E1000 variant powers up in incremental-interface mode; expected 12-bit, 4096 counts per turn **[UNVERIFIED]**. The A/B/index outputs have not been tried yet.
- SSC works **[BENCH]**: SPI1 at 1 MHz, SPI mode 1, MSB first, CSQ on PA4 as a plain GPIO. Command `0x8021` (read AVAL, register 0x02, one word) returns a data word whose low 15 bits are a two's-complement angle (angle = value x 360 / 32768), followed by a safety word. While the sensor answers, PA7 is switched to input so MOSI does not drive DATA through R14. Readings are steady to about +/-0.03 degrees at rest, and the angle changed between sessions (1.68 then 172.46 degrees), so an encoder magnet is present.
- Safety-word status nibble (bits 15 to 12, active low): read `0x3` in the first session after power-up, then `0xF` (all clear) in a later one **[BENCH]**. Firmware that reads and decodes the STAT register (command `0x8001`) is written but not yet flashed.

### 7.5 Sensing circuits **[PCB]**
| Signal | Circuit | Conversion |
|---|---|---|
| VBUS_SENSE | R3 10 k from VBUS, R4 10 k to GND, C5 100 nF | VBUS = 2 x pin voltage |
| NTC | R11 10 k from +3.3VA, TH1 10 k NTC (B = 3380, Murata NCP18XH103F03RB) to GND, C28 100 nF | R = 10 k x V / (3.3 - V) |
| CC1_SENSE, CC2_SENSE | each CC line through 10 k to an ADC pin; the breakout's 5.1 k pull-downs set the level | about 0.4 V default USB, 0.9 V for 1.5 A, 1.7 V for 3 A on whichever CC line is active |
| CS_A, CS_B, CS_C | driver sense outputs through 1 k / 1 nF | see 7.3 |

The CC readings let firmware learn how much current the source allows. Nothing negotiates power.

### 7.6 User interface and debug **[PCB]**
- D1: green LED on PB4 through R6 220 ohm, cathode to GND. Firmware controlled.
- D2: green LED from +3V3 through R25 220 ohm. Lit whenever 3.3 V is present.
- SW1 "BOOT": pulls BOOT0 (PB8) to +3V3. R5 10 k pulls it down. Held during power-up it starts the ROM USB bootloader.
- J2: 2x5, 1.27 mm SWD header. 1 +3V3, 2 SWDIO, 3 GND, 4 SWCLK, 5 GND, 6 SWO, 7 key (unconnected), 8 unconnected, 9 GND, 10 NRST.
- Test pads: TP1 PHASE_A, TP2 PHASE_B, TP3 PHASE_C (2 mm, bottom); TP4 NEUTRAL (top); TP5 UART_TX, TP6 UART_RX (bottom); TP7 VBUS, TP8 +3V3 (top); TP9 GND (bottom); TP10 NRST (top).
- J1: JST PH 8-pin, side entry, surface mount (S8B-PH-SM4-TB), at (100, 113) on the bottom.

### 7.7 Stator parts list and placement **[PCB]**
65 parts are placed by JLCPCB (26 BOM lines); test pads and mounting holes are not. X and Y are KiCad board coordinates of the footprint origin (board centre is 100, 100; y is downward). The rotation column is the value in `positions.csv`, which includes JLCPCB-specific corrections and is not the same as the KiCad angle.

| Ref | Value | LCSC part | Footprint | Function | X (mm) | Y (mm) | Side | Rotation in placement file |
|---|---|---|---|---|---|---|---|---|
| C1 | 22u | C45783 | C_0805_2012Metric | VBUS bulk | 84.7 | 89.6 | bottom | 90.0 |
| C2 | 22u | C45783 | C_0805_2012Metric | VBUS bulk | 86.95 | 89.6 | bottom | 90.0 |
| C3 | 22u | C45783 | C_0805_2012Metric | VBUS bulk | 111.75 | 111.9 | bottom | 270.0 |
| C4 | 100n | C14663 | C_0603_1608Metric | VBUS decoupling | 95 | 106.15 | bottom | 90.0 |
| C5 | 100n | C14663 | C_0603_1608Metric | VBUS_SENSE filter | 96 | 81.8375 | bottom | 90.0 |
| C6 | 1u | C15849 | C_0603_1608Metric | regulator input | 102.162 | 105.95 | bottom | 0.0 |
| C7 | 1u | C15849 | C_0603_1608Metric | regulator output | 111.188 | 106.95 | bottom | 180.0 |
| C8 | 1u | C15849 | C_0603_1608Metric | +3.3VA decoupling | 106.75 | 89.8375 | bottom | 180.0 |
| C9 | 100n | C14663 | C_0603_1608Metric | +3.3VA decoupling | 106.5 | 81.3375 | bottom | 180.0 |
| C10 | 10u | C19702 | C_0603_1608Metric | +3V3 bulk | 109.912 | 90.25 | bottom | 180.0 |
| C11 | 100n | C14663 | C_0603_1608Metric | +3V3 decoupling | 93.0875 | 93.25 | bottom | 0.0 |
| C12 | 100n | C14663 | C_0603_1608Metric | +3V3 decoupling | 104.25 | 84.3375 | bottom | 180.0 |
| C13 | 100n | C14663 | C_0603_1608Metric | +3V3 decoupling | 106.162 | 92.5 | bottom | 90.0 |
| C14 | 100n | C14663 | C_0603_1608Metric | +3V3 decoupling | 94.5 | 96.6625 | bottom | 0.0 |
| C15 | 1u | C15849 | C_0603_1608Metric | +3.3VA decoupling | 106.75 | 86.3375 | bottom | 180.0 |
| C16 | 10n | C57112 | C_0603_1608Metric | +3.3VA decoupling | 104 | 81.8375 | bottom | 90.0 |
| C17 | 1u | C15849 | C_0603_1608Metric | +3.3VA decoupling | 106.75 | 88.0875 | bottom | 180.0 |
| C18 | 100n | C14663 | C_0603_1608Metric | +3.3VA decoupling | 95.75 | 84.3375 | bottom | 0.0 |
| C19 | 100n | C14663 | C_0603_1608Metric | NRST filter | 93.0875 | 91.5 | bottom | 0.0 |
| C20 | 100n | C14663 | C_0603_1608Metric | VBUS decoupling at the driver | 83.95 | 103.75 | bottom | 270.0 |
| C21 | 10u | C19702 | C_0603_1608Metric | VBUS bulk at the driver | 82.7 | 91.35 | bottom | 90.0 |
| C22 | 100n | C14663 | C_0603_1608Metric | VBUS decoupling at the driver | 85.7 | 103.85 | bottom | 270.0 |
| C23 | 100n | C14663 | C_0603_1608Metric | driver charge pump (CP to VM) | 87.5 | 103.8 | bottom | 90.0 |
| C24 | 2.2u | C23630 | C_0603_1608Metric | driver AVDD regulator output | 86.1 | 93.2 | bottom | 90.0 |
| C25 | 100n | C14663 | C_0603_1608Metric | driver CSAREF decoupling | 90.85 | 100.05 | bottom | 180.0 |
| C26 | 100n | C14663 | C_0603_1608Metric | +3V3 decoupling beside the encoder | 106.475 | 99.615 | bottom | 180.0 |
| C27 | 1u | C15849 | C_0603_1608Metric | +3V3 decoupling beside the encoder | 106.475 | 101.365 | bottom | 180.0 |
| C28 | 100n | C14663 | C_0603_1608Metric | NTC filter | 93.3375 | 83.75 | bottom | 90.0 |
| C29 | 1n | C1588 | C_0603_1608Metric | current sense A filter | 93.0875 | 89.75 | bottom | 0.0 |
| C30 | 1n | C1588 | C_0603_1608Metric | current sense B filter | 93.0875 | 88 | bottom | 0.0 |
| C31 | 1n | C1588 | C_0603_1608Metric | current sense C filter | 93.0875 | 86.25 | bottom | 0.0 |
| D1 | Green | C2297 | LED_0805_2012Metric | user LED (PB4) | 112.25 | 85.3375 | bottom | 0.0 |
| D2 | Green | C2297 | LED_0805_2012Metric | power LED (3.3 V) | 118.5 | 99.3 | bottom | 90.0 |
| FB1 | 600R | C1002 | L_0603_1608Metric | ferrite bead, +3V3 to +3.3VA | 106.75 | 83.8375 | bottom | 270.0 |
| H1 | MountingHole_3.2mm_M3 | none | MountingHole_3.2mm_M3 | M3 mounting hole | 115.588 | 109 | top | not placed |
| H2 | MountingHole_3.2mm_M3 | none | MountingHole_3.2mm_M3 | M3 mounting hole | 100 | 82 | top | not placed |
| H3 | MountingHole_3.2mm_M3 | none | MountingHole_3.2mm_M3 | M3 mounting hole | 84.4115 | 109 | top | not placed |
| J1 | JST PH 8P | C265121 | JST_PH_S8B-PH-SM4-TB_1x08-1MP_P2.00mm_Horizontal | 8-pin cable to the USB breakout | 100 | 113 | bottom | 0.0 |
| J2 | SWD 2x5 1.27mm | C41376037 | PinHeader_2x05_P1.27mm_Vertical_SMD | SWD debug header | 111.8 | 95 | bottom | 90.0 |
| R3 | 10k | C25804 | R_0603_1608Metric | VBUS sense divider, top | 90.75 | 88.5875 | bottom | 90.0 |
| R4 | 10k | C25804 | R_0603_1608Metric | VBUS sense divider, bottom | 93.5 | 81.3375 | bottom | 0.0 |
| R5 | 10k | C25804 | R_0603_1608Metric | BOOT0 pull-down | 118.7 | 104.975 | bottom | 180.0 |
| R6 | 220R | C22962 | R_0603_1608Metric | user LED series | 109.25 | 87.9125 | bottom | 90.0 |
| R7 | 5.1k | C23186 | R_0603_1608Metric | nFAULT pull-up to 3.3 V | 91.75 | 105.05 | bottom | 0.0 |
| R8 | 0R | C21189 | R_0603_1608Metric | driver MODE strap to GND | 90.05 | 102.6 | bottom | 270.0 |
| R9 | 47k | C25819 | R_0603_1608Metric | driver SLEW strap to GND | 92.55 | 98.45 | bottom | 180.0 |
| R10 | 0R | C21189 | R_0603_1608Metric | driver GAIN strap to GND | 84.3 | 93.05 | bottom | 90.0 |
| R11 | 10k | C25804 | R_0603_1608Metric | NTC divider, top (to +3.3VA) | 91.5875 | 83.75 | bottom | 270.0 |
| R12 | 10k | C25804 | R_0603_1608Metric | CC1 sense series | 99.75 | 106.15 | bottom | 90.0 |
| R13 | 10k | C25804 | R_0603_1608Metric | CC2 sense series | 97 | 106.15 | bottom | 90.0 |
| R14 | 470R | C23179 | R_0603_1608Metric | encoder DATA to MCU MOSI | 95.275 | 99.095 | bottom | 270.0 |
| R15 | 100R | C22775 | R_0603_1608Metric | encoder SCK series | 94.525 | 101.635 | bottom | 0.0 |
| R16 | 100R | C22775 | R_0603_1608Metric | encoder CSQ series | 96.775 | 103.615 | bottom | 0.0 |
| R17 | 100k | C25803 | R_0603_1608Metric | nSLEEP pull-down | 89.3 | 105.75 | bottom | 270.0 |
| R18 | 1k | C21190 | R_0603_1608Metric | current sense A filter | 90.15 | 97.55 | bottom | 90.0 |
| R19 | 1k | C21190 | R_0603_1608Metric | current sense B filter | 90.05 | 94.3 | bottom | 90.0 |
| R20 | 1k | C21190 | R_0603_1608Metric | current sense C filter | 87.7 | 93.05 | bottom | 90.0 |
| R21 | 100R | C22775 | R_0603_1608Metric | encoder DATA to MCU MISO | 93.025 | 94.845 | bottom | 0.0 |
| R22 | 470R | C23179 | R_0603_1608Metric | encoder IFA series | 106.225 | 97.095 | bottom | 90.0 |
| R23 | 470R | C23179 | R_0603_1608Metric | encoder IFB series | 101.475 | 103.655 | bottom | 0.0 |
| R24 | 470R | C23179 | R_0603_1608Metric | encoder IFC series | 93.525 | 103.405 | bottom | 0.0 |
| R25 | 220R | C22962 | R_0603_1608Metric | power LED series | 118.5 | 96 | bottom | 270.0 |
| SW1 | BOOT | C318884 | SW_Push_1P1T_XKB_TS-1187A | BOOT button (BOOT0 to 3.3 V) | 113.2 | 103.1 | bottom | 180.0 |
| TH1 | 10k NTC B3380 | C13564 | R_0603_1608Metric | board temperature sensor | 86.75 | 85.8 | bottom | 0.0 |
| TP1 | PHASE_A | none | TestPoint_Pad_D2.0mm | phase A test pad | 81.2 | 101.3 | bottom | not placed |
| TP2 | PHASE_B | none | TestPoint_Pad_D2.0mm | phase B test pad | 81.4 | 104.45 | bottom | not placed |
| TP3 | PHASE_C | none | TestPoint_Pad_D2.0mm | phase C test pad | 81.7 | 94.6 | bottom | not placed |
| TP4 | NEUTRAL | none | TestPoint_Pad_D1.5mm | motor neutral test pad | 116.6 | 90.2 | top | not placed |
| TP5 | UART_TX | none | TestPoint_Pad_D1.5mm | UART TX test pad | 109 | 84.0875 | bottom | not placed |
| TP6 | UART_RX | none | TestPoint_Pad_D1.5mm | UART RX test pad | 111.412 | 87.75 | bottom | not placed |
| TP7 | VBUS | none | TestPoint_Pad_D1.5mm | VBUS test pad | 100 | 106 | top | not placed |
| TP8 | +3V3 | none | TestPoint_Pad_D1.5mm | 3.3 V test pad | 118.4 | 96 | top | not placed |
| TP9 | GND | none | TestPoint_Pad_D1.5mm | GND test pad | 88 | 112.4 | bottom | not placed |
| TP10 | NRST | none | TestPoint_Pad_D1.5mm | NRST test pad | 117.9 | 93.1 | top | not placed |
| U2 | AP2112K-3.3TRG1 | C51118 | SOT-23-5 | 3.3 V regulator | 107.3 | 105 | bottom | 90.0 |
| U3 | STM32G431CBT6 | C529355 | LQFP-48_7x7mm_P0.5mm | microcontroller | 100 | 90.5 | bottom | 90.0 |
| U4 | DRV8311HRRWR | C5218862 | DRV8311H_WQFN-24_3x3mm_P0.4mm_EP1.9x1.9mm_ThermalVias | three-phase motor driver | 85.7 | 98.83 | bottom | 90.0 |
| U5 | TLE5012B E1000 | C123083 | SOIC-8_3.9x4.9mm_P1.27mm | magnetic angle sensor | 100 | 100 | bottom | 90.0 |

Placement-file corrections stored on the footprints (hidden fields read by the Fabrication Toolkit plugin): J1 rotation offset 180, J2 rotation offset 90, U2 rotation offset 90, U4 rotation offset 0.

### 7.8 Stator netlist **[PCB]**

| Net | Pins |
|---|---|
| +3.3VA | C15.1, C16.1, C17.1, C18.1, C25.1, C8.1, C9.1, FB1.2, R11.1, U3.20(VREF+), U3.21(VDDA), U4.2(CSAREF) |
| +3V3 | C10.1, C11.1, C12.1, C13.1, C14.1, C26.1, C27.1, C7.1, FB1.1, J2.1(VTref), R25.1, R7.1, SW1.2(2), TP8.1(1), U2.5(VOUT), U3.1(VBAT), U3.24(VDD), U3.36(VDD), U3.48(VDD), U5.6(VDD) |
| (unnamed) | D2.2(A), R25.2 |
| (unnamed) | D1.2(A), R6.2 |
| BOOT0 | R5.1, SW1.1(1), U3.45(PB8) |
| CC1 | J1.3(Pin_3), R12.1 |
| CC1_SENSE | R12.2, U3.16(PB0) |
| CC2 | J1.6(Pin_6), R13.1 |
| CC2_SENSE | R13.2, U3.17(PB1) |
| CS_A | C29.1, R18.2, U3.8(PA0) |
| CS_B | C30.1, R19.2, U3.9(PA1) |
| CS_C | C31.1, R20.2, U3.10(PA2) |
| DRV_AVDD | C24.1, U4.17(AVDD) |
| DRV_CP | C23.2, U4.6(CP) |
| DRV_GAIN | R10.1, U4.21(GAIN) |
| DRV_MODE | R8.1, U4.23(MODE) |
| DRV_SLEW | R9.1, U4.22(SLEW) |
| DRV_SOA | R18.1, U4.5(SOA) |
| DRV_SOB | R19.1, U4.4(SOB) |
| DRV_SOC | R20.1, U4.3(SOC) |
| DRV_nFAULT | R7.2, U3.26(PB12), U4.1(~{FAULT}) |
| DRV_nSLEEP | R17.1, U3.42(PB5), U4.24(~{SLEEP}) |
| ENC_A | R22.2, U3.43(PB6) |
| ENC_B | R23.2, U3.44(PB7) |
| ENC_CSQ | R16.2, U3.12(PA4) |
| ENC_I | R24.2, U3.46(PB9) |
| ENC_MISO | R21.2, U3.14(PA6) |
| ENC_MOSI | R14.2, U3.15(PA7) |
| ENC_SCK | R15.2, U3.13(PA5) |
| GND | C1.2, C10.2, C11.2, C12.2, C13.2, C14.2, C15.2, C16.2, C17.2, C18.2, C19.2, C2.2, C20.2, C21.2, C22.2, C24.2, C25.2, C26.2, C27.2, C28.2, C29.2, C3.2, C30.2, C31.2, C4.2, C5.2, C6.2, C7.2, C8.2, C9.2, D1.1(K), D2.1(K), J1.1(Pin_1), J1.8(Pin_8), J1.MP(MountPin), J2.3(GND), J2.5(GND), J2.9(GNDDetect), R10.2, R17.2, R4.2, R5.2, R8.2, R9.2, TH1.2, TP9.1(1), U2.2(GND), U3.19(VSSA), U3.23(VSS), U3.35(VSS), U3.47(VSS), U4.16(AGND), U4.25(EP), U4.9(PGND), U5.7(GND) |
| INHA | U3.30(PA8), U4.15(INHA) |
| INHB | U3.31(PA9), U4.14(INHB) |
| INHC | U3.32(PA10), U4.13(INHC) |
| INLA | U3.27(PB13), U4.18(INLA) |
| INLB | U3.28(PB14), U4.19(INLB) |
| INLC | U3.29(PB15), U4.20(INLC) |
| LED | R6.1, U3.41(PB4) |
| NEUTRAL | NT1.2(2), NT10.2(2), NT11.2(2), NT12.2(2), NT2.2(2), NT3.2(2), NT4.2(2), NT5.2(2), NT6.2(2), NT7.2(2), NT8.2(2), NT9.2(2), TP4.1(1) |
| NRST | C19.1, J2.10(~{RESET}), TP10.1(1), U3.7(PG10) |
| NTC | C28.1, R11.2, TH1.1, U3.11(PA3) |
| PHASE_A | NT1.1(1), NT2.1(1), NT3.1(1), NT4.1(1), TP1.1(1), U4.10(OUTA) |
| PHASE_B | NT5.1(1), NT6.1(1), NT7.1(1), NT8.1(1), TP2.1(1), U4.11(OUTB) |
| PHASE_C | NT10.1(1), NT11.1(1), NT12.1(1), NT9.1(1), TP3.1(1), U4.12(OUTC) |
| SNS_CSQ | R16.1, U5.3(CSQ) |
| SNS_DATA | R14.1, R21.1, U5.4(DATA) |
| SNS_IFA | R22.1, U5.5(IFA) |
| SNS_IFB | R23.1, U5.8(IFB) |
| SNS_IFC | R24.1, U5.1(IFC) |
| SNS_SCK | R15.1, U5.2(SCK) |
| SWCLK | J2.4(SWCLK/TCK), U3.38(PA14) |
| SWDIO | J2.2(SWDIO/TMS), U3.37(PA13) |
| SWO | J2.6(SWO/TDO), U3.40(PB3) |
| UART_RX | TP6.1(1), U3.25(PB11) |
| UART_TX | TP5.1(1), U3.22(PB10) |
| USB_D+ | J1.4(Pin_4), U3.34(PA12) |
| USB_D- | J1.5(Pin_5), U3.33(PA11) |
| VBUS | C1.1, C2.1, C20.1, C21.1, C22.1, C23.1, C3.1, C4.1, C6.1, J1.2(Pin_2), J1.7(Pin_7), R3.1, TP7.1(1), U2.1(VIN), U2.3(EN), U4.7(VIN_AVDD), U4.8(VM) |
| VBUS_SENSE | C5.1, R3.2, R4.1, U3.18(PB2) |

Pads present on the board but deliberately unconnected: J2 pins 7 and 8, U2 pin 4, U3 pins 2, 3, 4, 5, 6 and 39.


## 8. USB breakout board **[PCB]**

- 25 x 24 mm rectangle with 2 mm corner radii, 2 layers, 1.6 mm, all parts on the top face. Ground pour on both layers. Two M3 holes (3.2 mm) at (90.8, 104.2) and (109.2, 104.2), 18.4 mm apart.
- Silkscreen on the bottom: "KNOB USB BREAKOUT", the J2 pin list, and "5V 3A".
- USB 2.0 only. Both CC pins have 5.1 k pull-downs, which asks a USB-C source for 5 V. No USB-PD controller.
- SBU pins are unconnected. The connector shell is tied to GND.

| Ref | Value | LCSC part | Footprint | Function | X (mm) | Y (mm) | Side | Rotation in placement file |
|---|---|---|---|---|---|---|---|---|
| C1 | 100n | C14663 | C_0603_1608Metric | VBUS decoupling | 107.2 | 112 | top | 0.0 |
| D1 | SMF5.0A | C193402 | D_SOD-123F | TVS diode on VBUS | 92.6 | 112 | top | 180.0 |
| H1 | M3 | none | MountingHole_3.2mm_M3 | M3 mounting hole | 90.8 | 104.2 | top | not placed |
| H2 | M3 | none | MountingHole_3.2mm_M3 | M3 mounting hole | 109.2 | 104.2 | top | not placed |
| J1 | USB-C 16P | C165948 | USB_C_Receptacle_HRO_TYPE-C-31-M-12 | USB-C receptacle (USB 2.0, 16 pin) | 100 | 103.15 | top | 180.0 |
| J2 | JST PH 8P | C265121 | JST_PH_S8B-PH-SM4-TB_1x08-1MP_P2.00mm_Horizontal | 8-pin cable to the stator | 100 | 119.9 | top | 0.0 |
| R1 | 5.1k | C23186 | R_0603_1608Metric | CC1 pull-down (Rd) | 103.1 | 112.425 | top | 270.0 |
| R2 | 5.1k | C23186 | R_0603_1608Metric | CC2 pull-down (Rd) | 96.9 | 112.425 | top | 270.0 |
| U1 | USBLC6-2SC6 | C7519 | SOT-23-6 | USB data line ESD protection | 100 | 112.4 | top | 180.0 |

Placement-file corrections stored on the footprints: U1 rotation offset 90, J1 position offset "0,1.5" (the USB-C body sits 1.5 mm from the footprint origin in JLCPCB's library), J2 rotation offset 180. The breakout's `positions.csv` was also edited by hand on 2026-11-21 and is the authoritative copy.

Breakout netlist:

| Net | Pins |
|---|---|
| CC1 | J1.A5(CC1), J2.3(Pin_3), R1.1 |
| CC2 | J1.B5(CC2), J2.6(Pin_6), R2.1 |
| GND | C1.2, D1.2(A), J1.A1(GND), J1.A12(GND), J1.B1(GND), J1.B12(GND), J1.S1(SHIELD), J2.1(Pin_1), J2.8(Pin_8), J2.MP(MountPin), R1.2, R2.2, U1.2(GND) |
| USB_D+ | J1.A6(D+), J1.B6(D+), J2.4(Pin_4), U1.3(I/O2), U1.4(I/O2) |
| USB_D- | J1.A7(D-), J1.B7(D-), J2.5(Pin_5), U1.1(I/O1), U1.6(I/O1) |
| VBUS | C1.1, D1.1(K), J1.A4(VBUS), J1.A9(VBUS), J1.B4(VBUS), J1.B9(VBUS), J2.2(Pin_2), J2.7(Pin_7), U1.5(VBUS) |

Design rule check: 0 errors. Pad-to-net comparison against its schematic: 38 of 38 match.


## 9. The cable between the boards **[PCB]**

Both JST connectors use the same pin numbering:

| Pin | Net |
|---|---|
| 1 | GND |
| 2 | VBUS |
| 3 | CC1 |
| 4 | USB D+ |
| 5 | USB D- |
| 6 | CC2 |
| 7 | VBUS |
| 8 | GND |

The cable must be straight-through, pin 1 to pin 1. A reversed cable (pin 1 to pin 8) still delivers power because the power and CC pins are symmetric, but it swaps D+ and D-, so USB will not enumerate.

The cable and both connectors in use give a working USB link **[BENCH]**: the ROM bootloader enumerates as 0483:df11 ("DFU in FS Mode") and the firmware's USB serial port enumerates as "GENERIC_G431CBUX CDC in FS Mode" and streams at 200 lines per second without errors.


## 10. Calculated performance **[SHEET]**

As-built inputs: 1.6 mm board, 0.65 mm trace, 1 oz copper on all layers, 1.22 mm steel ring, N35 assumed, 0.5 mm gap, 4.6 V at the driver, 15 W supply limit, driver resistance entered as 0.05 ohm per phase (the sheet's note says about 0.105 ohm is more realistic for this driver).

| Quantity | Value |
|---|---|
| Torque constant per coil (derated) | 12.2 mN.m/A |
| Motor torque constant, per amp of peak phase current, sinusoidal drive | 18.3 mN.m/A |
| Motor constant (derated) | 21.0 mN.m per root-watt |
| Phase resistance | 0.505 ohm |
| Share of supply power reaching the coils | 0.91 |
| Peak power into the coils from a 15 W supply | 13.6 W |
| Peak torque | 77 mN.m at 4.24 A peak phase current, needs 3.7 V |
| Continuous power (35 K rise, still air) | 4.9 W |
| Continuous torque | 47 mN.m at 2.56 A |
| Rotor inertia (with the sheet's 15 g cap) | 1.95e-4 kg.m2 |
| Rotor mass (same assumption) | 135 g |
| Free-rotor acceleration at peak / continuous | 398 / 240 rad/s2 |
| Back-EMF, line to line peak, at 40 rad/s | 0.84 V |
| Drag with the windings shorted, at 40 rad/s | 17.6 mN.m |
| Coast-down time constant with windings shorted | 0.44 s |

Detent example in the sheet: 10 degree spacing, 50 mN.m peak gives a stiffness of 1.8 N.m/rad and a natural frequency of 15.3 Hz; using the full peak torque gives 19.0 Hz. Time to snap half a detent at peak power: 30 ms. Stopping from 20 rad/s at peak power: 50 ms and 29 degrees; from 40 rad/s: 101 ms and 115 degrees.

The supply is the limit, not the voltage: with all coils in parallel, 5 V could push more power than a 3 A source provides.

### 10.1 Sensitivity to the air gap
| Gap (mm) | Torque constant (mN.m/A) | Peak torque (mN.m) | Continuous torque (mN.m) | Acceleration (rad/s2) | Shorted-winding drag at 40 rad/s (mN.m) |
|---|---|---|---|---|---|
| 0.5 | 18.3 | 77 | 47 | 398 | 17.6 |
| 1.0 | 16.4 | 69 | 42 | 357 | 14.1 |
| 1.5 | 14.7 | 62 | 37 | 320 | 11.4 |
| 2.0 | 13.2 | 56 | 34 | 287 | 9.1 |

About 10% of the torque is lost per extra 0.5 mm. From 1.5 mm the sheet flags the gap as large for this pole pitch.

### 10.2 Sensitivity to the steel ring
| Steel ring | Result |
|---|---|
| None | peak torque about 51 mN.m |
| 1.0 mm | acceleration about 424 rad/s2; ring flux about 1.82 T, just past the 1.8 T limit used |
| 1.22 mm (chosen) | peak torque 77 mN.m, acceleration 398 rad/s2, ring flux 1.49 T |
| 1.5 mm | acceleration about 369 rad/s2 |
| 2.0 mm | acceleration about 328 rad/s2 |

Thicker steel adds inertia without adding torque once the ring is no longer saturated.

### 10.3 Other sensitivities
- Inner copper at 0.5 oz instead of 1 oz would have cost about 18% of the torque. 1 oz was ordered.
- Cap mass: the sheet assumes about 18 g of printed plastic (1.2 mm top and rim, plus a 3 g magnet carrier). The cap as first printed weighed 62 g. That lowers the acceleration to roughly 265 to 317 rad/s2 depending on where the mass sits, a loss of 20 to 33%. Torque is unaffected.
- Continuous torque is limited by coil heating, so long strong holds must be throttled; TH1 gives a board temperature.


## 11. Mechanical design **[DISC]**

The CAD is in Onshape and was only viewed, not measured, so dimensions here are the advice given, not confirmed model values.

### 11.1 Parts in the Onshape "Master" assembly
Cap, SteelPlate, Magnets, MagnetRefRing, EncoderMagnet, Bearing, BearingFixture, Base, StatorAssembly, BreakoutAssembly, socket-head M3 x 12 screws (4) and M3 x 6 screws (10). Three assembly groups exist: the Bearing, the BreakoutAssembly and the StatorAssembly. The assembly has an exploded view "Explode 1" with 18 steps. An unused duplicate tab "Master Copy 1" was created during an animation attempt and may still be there.

### 11.2 Rotor
- 16 magnets on a 37 mm centre radius with a steel ring behind them (section 4.2). A printed reference ring locates the magnets.
- Printed cap in PLA. Suggested minimum wall 0.8 mm top and rim with a 0.4 mm nozzle; 1.2 mm recommended; keep 1.2 mm around screw bosses and magnet pockets. Remove mass at the rim first, since inertia grows with radius squared.
- Steel: mild / low-carbon steel (1008 or similar). Thickness 1.0 to 1.22 mm is enough.

### 11.3 Bearing
- Open full-ceramic (zirconia) bearing with light oil, chosen for low friction and because it is non-magnetic near the encoder.
- Size discussed: 608 (8 mm bore, 22 mm outside diameter, 7 mm wide). A smaller MR105 (5 x 10 x 4 mm) was the alternative.
- Use non-magnetic screws near the encoder magnet (brass, nylon or 316 stainless).

### 11.4 Encoder magnet
- Diametrically magnetised neodymium disc on the rotor axis above the board centre. 6 mm diameter was the size the owner planned to press-fit; 8 mm is the safer choice for alignment tolerance.
- Digi-Key parts identified: Radial Magnets 9049 (6 x 2.5 mm, diametric) and 9050 (8 x 2.5 mm, diametric, N35SH, Digi-Key 469-1076-ND). Avoid axially magnetised look-alikes (9041, 9029).
- The sensor wants roughly 30 to 50 mT (the family works from about 25 to 70 mT). Estimated field at the sensing element, taken as 2.65 mm below the board's top face:

| Magnet | 0.5 mm above board | 1.0 mm | 1.5 mm | 2.0 mm |
|---|---|---|---|---|
| 6 x 2.5 mm N35 | 48 mT | 38 mT | 30 mT | 25 mT |
| 8 x 2.5 mm N35 | 59 mT | 49 mT | 41 mT | 34 mT |

### 11.5 Fits for 3D-printed parts
| Feature | CAD dimension |
|---|---|
| Press-fit hole for the 22 mm bearing | 22.10 mm |
| Press-fit hole for a 6 mm magnet | 6.10 mm |
| Printed pin for an 8 mm bore | 8.00 mm |
| M3 clearance hole | 3.4 mm |
| M3 self-threading hole in PLA | 2.8 mm |
| Pocket for a 20 x 10 mm magnet, clearance fit | 20.3 x 10.3 mm |
| Plate pressed into a printed hole | plate about 0.1 mm smaller than the hole (102.0 mm plate for the 102.13 mm hole) |

### 11.6 Mounting interfaces fixed by the boards **[PCB]**
- Stator: three M3 holes on an 18 mm radius at -90, 30 and 150 degrees.
- Breakout: two M3 holes 18.4 mm apart.
- The JST socket on the stator points toward the board edge at the +Y side (KiCad), and the cable crosses the coil ring.


## 12. Manufacturing

### 12.1 JLCPCB order settings **[DISC]**
| | Stator | Breakout |
|---|---|---|
| Layers | 4 | 2 |
| Thickness | 1.6 mm | 1.6 mm |
| Copper | 1 oz outer, 1 oz inner | 1 oz |
| Assembly | Economic, bottom side | Economic, top side |
| Finish | not recorded | HASL |

Economic assembly had an 8 USD setup fee; Standard was 25 USD and needs boards of at least 70 x 70 mm. Economic limits the choice of finish and thickness.

### 12.2 Part placement checks
- Orientation in JLCPCB's preview follows the rule that +90 in the placement file is counter-clockwise on screen. The owner confirmed pin-1 positions for U2, U3, U4, U5, D1, D2 and the stator's J1 from preview screenshots (latest 2026-11-23).
- Every footprint was compared pad for pad with KiCad's library and with JLCPCB's own library footprint for the exact part number on 2026-11-23. All agree. The JST connector's pin order and pad sizes agree; its individual pad positions were not confirmed.
- The breakout's J2 orientation after its 180 degree correction was never confirmed in a preview.

### 12.3 History of errors worth remembering
- **DRV8311H footprint.** The first stator order used a generic 6-pads-per-side QFN footprint. The real package has 7 / 5 / 7 / 5. JLCPCB's reviewer caught it on 2026-11-23. The footprint was redrawn to TI's drawing, U4 was moved by (+0.2, +0.33) mm, the nearby tracks were rerouted, one via moved 0.075 mm and one inner-layer track shifted. Lesson: for vendor-specific packages, import the footprint for the exact part or check against the manufacturer drawing; a net-level check cannot catch this.
- **JST connectors** were first placed 180 degrees out in the placement files; corrected.
- **Placement rotations** for U2, U4, J2 and others needed offsets for JLCPCB's conventions.
- **Board thickness** changed from 0.8 mm to 1.6 mm on 2026-11-21, which reduced the calculated torque and is the reason the as-built numbers differ from early ones.


## 13. Firmware and bring-up

The bring-up plan is in `PCB_Motor_Knob_bringup.md`. Firmware lives in `/Users/bradylin/Documents/Projects/Hobby/HapticKnob/firmware/coil_step_test` (PlatformIO, Arduino core for STM32 2.12.0, SimpleFOC 2.4.0); its `README.md` has the details.

### 13.1 Programming **[BENCH]**
- Hold BOOT while plugging in: the chip appears as 0483:df11 "DFU in FS Mode". D2 lights with no firmware.
- `pio run -t upload` flashes over DFU (`upload_protocol = dfu`). It always ends with `dfu-util: Error during download get_status` and `Error 74` after "File downloaded successfully". That is harmless: the chip resets as soon as it leaves the bootloader, so dfu-util's last status request gets no answer.
- Flashing always needs the hold-BOOT-and-plug-in step; there is no software jump to the bootloader yet. No SWD probe has been used.

### 13.2 Current firmware (`coil_step_test`)
- Startup: 3 quick blinks, VBUS / NTC checks, then 1 to 3 blinks for the USB-C current level read from CC.
- Then hand mode: the DRV8311 stays asleep (no coil current) and the TLE5012B angle streams over USB CDC serial at 200 Hz as CSV: `t_ms,mode,cmd_cdeg,cmd_mv,enc_cdeg,vbus_mv,stat`. A viewer on the laptop (`tools/knob_viewer.py`) shows a dial, an angle plot and VBUS, and can save to CSV.
- A sweep runs only on request (`s` over serial, or the BOOT button after power-up): open-loop SimpleFOC sine PWM at 25 kHz, ramp up, hold 2 s, one commanded mechanical turn forward and back over 2.88 s each with quintic easing, ramp down, driver back to sleep. The encoder is logged during the sweep but not used for control.
- Drive amplitude by CC level: 0.9 V (default USB), 1.0 V (1.5 A), 1.5 V (3 A), with a 2.5 V software cap. These are voltage amplitudes on nominal 5 V scaling, not current limits.
- Guards: nFAULT checked continuously, VBUS every 1 ms (under 4.4 V for 3 ms, or any reading over 5.6 V, stops), NTC every 64 ms. Stop codes on D1: 10 Hz = nFAULT, 2 blinks = VBUS under, 5 blinks = VBUS over, 3 blinks = NTC hot or open, 4 blinks = PWM init failed. Stops are also reported over USB.

### 13.3 Bench results so far
- **USB, DFU, CDC:** work through the JST cable (section 9).
- **Encoder over SSC:** works (section 7.4).
- **VBUS sense:** about 5.20 V at idle; not compared with a meter.
- **CC sense:** with the source in use the firmware reads the 3 A level. The source's actual rating was not recorded.
- **6PWM drive:** the coils energise. The first sweep, at 2.5 V amplitude, stopped within about a second with the VBUS-under code. The 3 A level was most likely active, which matches the estimate below. The 3 A level was then lowered to 1.5 V; that run has not been reported yet. Rotor motion has not yet been confirmed or logged with the encoder.
- **Why it sagged (calculation from 5.5 and 7.3):** each phase is about 0.42 to 0.5 ohm plus about 0.1 ohm of driver on-resistance, so a voltage amplitude V drives roughly V / 0.55 ohm peak phase current: about 1.6 A at 0.9 V, 2.7 A at 1.5 V and 4.5 A at 2.5 V. At 2.5 V that is about 15 to 17 W, the whole budget of a 5 V / 3 A source before cable losses. The bring-up plan's 0.3 V starting point is about 0.5 A.

### 13.4 Closed-loop firmware and dashboard (`knob_control`), written, not yet run on the board
`/Users/bradylin/Documents/Projects/Hobby/HapticKnob/firmware/knob_control`, with its own `README.md`. A sweep with the open-loop firmware was reported working before this was written.
- SimpleFOC FOC with a TLE5012B sensor class (SSC at about 2.7 MHz), estimated-current torque mode with phase resistance 0.5 ohm, `initFOC()` alignment at 0.6 V on request; the result can be saved by the dashboard and reloaded without motion.
- Modes: off, torque (A), velocity (rad/s), position (trapezoidal profile into the angle and velocity loops), haptic (detents, spring, end stops, damping, friction compensation).
- Firmware-side limits: current cap 1 / 2 / 3 A by CC level, 2.0 V motor voltage cap, VBUS / NTC / nFAULT trips, 1 s host watchdog, speed governor in the torque modes, BOOT button = stop.
- Laptop side: `tools/knob_dashboard.py` (pyserial + standard library) serves a local page at http://127.0.0.1:8765 with a live dial, charts, mode and target controls, position routines, haptic presets, live parameter and PID editing, CSV recording and a log.

### 13.5 Next steps
1. Flash `knob_control`, calibrate, and check the pole-pair check result and direction it reports.
2. Tune the velocity and position gains on the bench (starting gains are estimates).
3. Later: low-side current sensing on PA0 to PA2, sampled in sync with the PWM, for real current control.

Intended control structure, unchanged: TIM1 complementary PWM on six pins, ADC sampling of the three low-side currents synchronised to the PWM, encoder angle from SPI or the A/B counter, field-oriented control with 8 pole pairs, haptic effects as a torque command on top.

Firmware cautions: never drive PB8 (reading it after boot is fine); no crystal (the core runs from HSI with HSI48 for USB); the driver sleeps until PB5 is driven high; respect the current limit the CC pins report; keep the voltage amplitude low until the supply's behaviour is known.


## 14. What is not known

- Whether the board that arrived on about 2026-12-05 is the corrected revision. (Its driver works, which suggests the corrected U4 footprint.)
- The real magnet grade, and therefore the real torque constant.
- Real phase resistance and inductance. Inductance was never calculated.
- Which direction the rotor turns for a given phase sequence, and whether the rotor follows the field at all (not yet logged).
- How much VBUS sags at each drive level with the source and cable in use.
- The ADC channels for the current-sense inputs (PA0 to PA2), the TIM4 encoder-mode setup for PB6 / PB7, and the TLE5012B incremental (A/B/index) output. The SSC protocol, SPI1, TIM1 6PWM pins, USB and the VBUS / CC / NTC channels now work on the bench.
- Actual CAD dimensions of the printed parts, the final cap mass after any redesign, and which bearing, encoder magnet and steel ring were bought.
- The air gap actually achieved.
- Thermal behaviour: the continuous rating rests on an assumed 12 W/m2K in still air.
- The earlier project notes (the pre-order check report and the design notes document) still describe the 0.8 mm board and the old rotations; they were never updated.


## 15. Timeline

| Date | Event |
|---|---|
| Nov 2026 | Coil and magnet geometry settled in the design workbook, then schematics, then scripted layout of the stator and breakout in KiCad |
| 2026-11-21 | Both boards changed to 1.6 mm; placement rotations corrected; production files generated; first order placed around this date |
| 2026-11-22 | Mechanical choices discussed (magnets, steel, bearing, encoder magnet, print fits); exploded-view animation made from the Onshape assembly |
| 2026-11-23 | JLCPCB reports the U4 footprint mismatch; footprint and routing corrected; all footprints re-checked; stator production files regenerated |
| 2026-11-24 | Projects moved into the PCBKnob1 folder; stator board re-saved without changes |
| 2026-12-05 | A board arrives; bring-up notes written |
| 2026-12-10 | Air-gap sensitivity calculated |
| 2026-12-13 | This document. Same day: first firmware flashed over DFU; USB, the encoder (SSC) and the 6PWM drive confirmed working; first sweep stopped on VBUS sag at 2.5 V; 3 A drive level lowered to 1.5 V; encoder streaming and laptop viewer added |
