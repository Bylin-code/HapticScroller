#!/usr/bin/env python3
"""Live viewer for the knob's TLE5012B encoder stream over USB serial.

Shows a dial that follows the encoder, a scrolling angle plot (with the
commanded angle during a sweep) and VBUS. After each sweep it prints how far
the rotor actually moved and the pole-pair count that implies.

Keys in the plot window:
  s  start a sweep (same as pressing BOOT on the board)
  z  set the dial's zero to the current angle
  x  clear the plots
  i  ask the board for info (printed in the terminal)

Usage:
  python knob_viewer.py [--port /dev/cu.usbmodemXXXX] [--csv run.csv] [--text]
"""
import argparse
import collections
import csv
import glob
import math
import sys
import threading
import time

import serial

FIELDS = ("t_ms", "mode", "cmd_cdeg", "cmd_mv", "enc_cdeg", "vbus_mv", "stat")
WINDOW_S = 10.0


def find_port():
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    return ports[0] if ports else None


def wrap180(d):
    return (d + 180.0) % 360.0 - 180.0


class Stream(threading.Thread):
    """Reads the serial port, keeps recent samples, reconnects after resets."""

    def __init__(self, port, pole_pairs, csv_path=None):
        super().__init__(daemon=True)
        self.port_arg = port
        self.pole_pairs = pole_pairs
        self.lock = threading.Lock()
        self.ser = None
        self.status = "waiting for board"
        self.samples = collections.deque()  # (t_s, enc_unwrapped, cmd_abs or nan, vbus)
        self.latest = None
        self.rate = 0.0
        self.enc_unw = None
        self.last_enc = None
        self.mode = "?"
        self.sweep = None
        self.csv_file = open(csv_path, "w", newline="") if csv_path else None
        self.csv = csv.writer(self.csv_file) if self.csv_file else None
        if self.csv:
            self.csv.writerow(("host_time",) + FIELDS)

    def send(self, data):
        try:
            if self.ser:
                self.ser.write(data)
        except serial.SerialException:
            pass

    def clear(self):
        with self.lock:
            self.samples.clear()

    def run(self):
        while True:
            port = self.port_arg or find_port()
            if not port:
                self.status = "no /dev/cu.usbmodem* port: is the board plugged in and running?"
                time.sleep(0.5)
                continue
            try:
                self.ser = serial.Serial(port, 115200, timeout=0.5)
                self.ser.dtr = True  # the board only sends while DTR is set
                self.status = f"connected {port}"
                print(f"[viewer] connected to {port}")
                self._read_loop()
            except (serial.SerialException, OSError) as e:
                self.status = f"disconnected ({e.__class__.__name__}), retrying"
                print("[viewer] board disconnected, waiting for it to come back")
            finally:
                if self.ser:
                    try:
                        self.ser.close()
                    except Exception:
                        pass
                self.ser = None
            time.sleep(0.5)

    def _read_loop(self):
        count, t_rate = 0, time.time()
        while True:
            raw = self.ser.readline()
            if not raw:
                continue
            line = raw.decode("ascii", "replace").strip()
            if not line:
                continue
            if line.startswith("#"):
                print("[board]", line[1:].strip())
                continue
            parts = line.split(",")
            if len(parts) != len(FIELDS):
                continue
            try:
                t_ms = int(parts[0])
                mode = parts[1]
                cmd = int(parts[2]) / 100.0
                cmd_mv = int(parts[3])
                enc = int(parts[4]) / 100.0
                vbus = int(parts[5])
                stat = int(parts[6], 16)
            except ValueError:
                continue
            if self.csv:
                self.csv.writerow([f"{time.time():.4f}"] + parts)
            self._ingest(t_ms / 1000.0, mode, cmd, cmd_mv, enc, vbus, stat)
            count += 1
            now = time.time()
            if now - t_rate >= 1.0:
                self.rate = count / (now - t_rate)
                count, t_rate = 0, now

    def _ingest(self, t, mode, cmd, cmd_mv, enc, vbus, stat):
        if self.last_enc is None:
            self.enc_unw = enc
        else:
            self.enc_unw += wrap180(enc - self.last_enc)
        self.last_enc = enc

        if mode == "S" and self.mode != "S":
            self.sweep = {"start": self.enc_unw, "max": 0.0, "min": 0.0,
                          "vmin": vbus or 99999, "cmd_peak": 0.0}
        cmd_abs = float("nan")
        if mode == "S" and self.sweep:
            rel = self.enc_unw - self.sweep["start"]
            s = self.sweep
            s["max"] = max(s["max"], rel)
            s["min"] = min(s["min"], rel)
            s["cmd_peak"] = max(s["cmd_peak"], cmd)
            if vbus:
                s["vmin"] = min(s["vmin"], vbus)
            cmd_abs = s["start"] + cmd
        if mode != "S" and self.mode == "S" and self.sweep:
            self._report_sweep(self.sweep)
            self.sweep = None
        self.mode = mode

        with self.lock:
            self.latest = dict(t=t, mode=mode, cmd=cmd, cmd_mv=cmd_mv, enc=enc,
                               vbus=vbus, stat=stat, unw=self.enc_unw, cmd_abs=cmd_abs)
            self.samples.append((t, self.enc_unw, cmd_abs, vbus))
            while self.samples and t - self.samples[0][0] > WINDOW_S:
                self.samples.popleft()
            if self.samples and self.samples[0][0] > t:  # board reset: time restarted
                self.samples.clear()

    def _report_sweep(self, s):
        travel = s["max"]
        print(f"[sweep] commanded {s['cmd_peak']:.1f} deg, rotor moved "
              f"{travel:+.1f} deg forward (min {s['min']:+.1f}), lowest VBUS {s['vmin']} mV")
        if abs(travel) > 5 and s["cmd_peak"] > 5:
            est = self.pole_pairs * s["cmd_peak"] / abs(travel)
            print(f"[sweep] if the rotor followed the field, pole pairs = {est:.2f} "
                  f"(firmware assumes {self.pole_pairs})")
        else:
            print("[sweep] rotor barely moved: it did not follow the field")


def stat_text(stat):
    # TLE5012B safety-word status bits are active low:
    # bit3 = no reset since last read, bit2 = no system error,
    # bit1 = no interface error, bit0 = angle valid
    problems = []
    if not stat & 0x4:
        problems.append("system error")
    if not stat & 0x2:
        problems.append("interface error")
    if not stat & 0x1:
        problems.append("angle invalid")
    return ", ".join(problems) if problems else "ok"


def run_text(stream):
    while True:
        with stream.lock:
            s = stream.latest
        if s:
            sys.stdout.write(f"\r{s['mode']}  enc {s['enc']:7.2f} deg  cmd {s['cmd']:7.2f} deg"
                             f"  VBUS {s['vbus']:5d} mV  sensor {stat_text(s['stat']):<20}"
                             f"  {stream.rate:5.0f} Hz ")
        else:
            sys.stdout.write(f"\r{stream.status:<80}")
        sys.stdout.flush()
        time.sleep(0.1)


def run_gui(stream):
    import matplotlib.pyplot as plt
    from matplotlib.animation import FuncAnimation

    for key in ("s", "z", "x", "i"):
        for name, keys in plt.rcParams.items():
            if name.startswith("keymap.") and key in keys:
                keys.remove(key)

    fig = plt.figure(figsize=(12, 6))
    fig.canvas.manager.set_window_title("Knob encoder")
    gs = fig.add_gridspec(2, 2, width_ratios=(1, 1.4), height_ratios=(2, 1))
    dial = fig.add_subplot(gs[:, 0], projection="polar")
    dial.set_theta_zero_location("N")
    dial.set_theta_direction(-1)
    dial.set_ylim(0, 1)
    dial.set_yticks([])
    needle, = dial.plot([0, 0], [0, 0.95], lw=4, color="tab:blue", label="encoder")
    cmd_needle, = dial.plot([0, 0], [0, 0.8], lw=2, ls="--", color="tab:orange",
                            label="commanded")
    dial.legend(loc="lower center", bbox_to_anchor=(0.5, -0.12), ncol=2, frameon=False)
    big = fig.text(0.24, 0.93, "", ha="center", fontsize=22, family="monospace")
    info = fig.text(0.24, 0.02, "", ha="center", fontsize=10, family="monospace")

    ax = fig.add_subplot(gs[0, 1])
    ax.set_ylabel("angle (deg, unwrapped)")
    ax.grid(alpha=0.3)
    enc_line, = ax.plot([], [], color="tab:blue", label="encoder")
    cmd_line, = ax.plot([], [], color="tab:orange", ls="--", label="commanded")
    ax.legend(loc="upper left")
    vax = fig.add_subplot(gs[1, 1], sharex=ax)
    vax.set_ylabel("VBUS (mV)")
    vax.set_xlabel("board time (s)")
    vax.axhline(4400, color="tab:red", lw=1, ls=":")
    vax.grid(alpha=0.3)
    v_line, = vax.plot([], [], color="tab:green")
    fig.text(0.98, 0.01, "s: sweep   z: zero dial   x: clear   i: info",
             ha="right", fontsize=9, color="gray")
    zero = {"deg": 0.0}

    def on_key(ev):
        if ev.key == "s":
            stream.send(b"s")
            print("[viewer] sweep requested")
        elif ev.key == "z":
            with stream.lock:
                if stream.latest:
                    zero["deg"] = stream.latest["enc"]
        elif ev.key == "x":
            stream.clear()
        elif ev.key == "i":
            stream.send(b"i")

    fig.canvas.mpl_connect("key_press_event", on_key)

    def update(_):
        with stream.lock:
            s = stream.latest
            data = list(stream.samples)
        if not s:
            big.set_text("--")
            info.set_text(stream.status)
            return
        rel = (s["enc"] - zero["deg"]) % 360.0
        needle.set_xdata([math.radians(rel)] * 2)
        if s["mode"] == "S" and not math.isnan(s["cmd_abs"]):
            c = (s["cmd_abs"] - zero["deg"]) % 360.0
            cmd_needle.set_xdata([math.radians(c)] * 2)
            cmd_needle.set_visible(True)
        else:
            cmd_needle.set_visible(False)
        mode = {"H": "hand", "S": "SWEEP", "F": "STOPPED (fault)"}.get(s["mode"], s["mode"])
        big.set_text(f"{rel:7.2f}\N{DEGREE SIGN}")
        info.set_text(f"mode {mode} | sensor {stat_text(s['stat'])} | "
                      f"VBUS {s['vbus']} mV | {stream.rate:.0f} Hz")
        if data:
            t = [d[0] for d in data]
            enc_line.set_data(t, [d[1] for d in data])
            cmd_line.set_data(t, [d[2] for d in data])
            v_line.set_data(t, [d[3] for d in data])
            ax.set_xlim(max(t[-1] - WINDOW_S, t[0]), t[-1] + 0.01)
            ax.relim()
            ax.autoscale_view(scalex=False)
            vax.relim()
            vax.autoscale_view(scalex=False)

    anim = FuncAnimation(fig, update, interval=33, cache_frame_data=False)
    fig._anim = anim
    plt.tight_layout(rect=(0, 0.04, 1, 0.9))
    plt.show()


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port (default: first /dev/cu.usbmodem*)")
    ap.add_argument("--csv", help="also save every sample to this CSV file")
    ap.add_argument("--text", action="store_true", help="terminal readout, no window")
    ap.add_argument("--pole-pairs", type=int, default=8,
                    help="POLE_PAIRS in the firmware (default 8)")
    args = ap.parse_args()

    stream = Stream(args.port, args.pole_pairs, args.csv)
    stream.start()
    try:
        if args.text:
            run_text(stream)
        else:
            run_gui(stream)
    except KeyboardInterrupt:
        pass
    finally:
        if stream.csv_file:
            stream.csv_file.close()


if __name__ == "__main__":
    main()
