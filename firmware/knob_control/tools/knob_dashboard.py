#!/usr/bin/env python3
"""Local web dashboard for the PCB motor knob (knob_control firmware).

Talks to the board over USB serial and serves a page at http://127.0.0.1:8765
that shows live telemetry and sends commands. Needs only pyserial.

    python knob_dashboard.py [--port /dev/cu.usbmodemXXXX] [--http-port 8765]

Safety: the server sends a heartbeat to the board only while a dashboard page
is open. Close every dashboard tab (or stop this script) and the board turns
the motor off within about a second.
"""
import argparse
import collections
import glob
import json
import os
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import serial

HERE = os.path.dirname(os.path.abspath(__file__))
PAGE = os.path.join(HERE, "dashboard.html")
CAL_FILE = os.path.join(HERE, "knob_calibration.json")
SETTINGS_FILE = os.path.join(HERE, "dashboard_settings.json")   # per-tab settings and presets
LOG_DIR = os.path.join(HERE, "logs")

# Telemetry line fields, in order after the leading "T" (see firmware send_telemetry)
T_FIELDS = ["t_ms", "mode", "fault", "cal", "angle_mrad", "vel_mrads", "target_m",
            "sp_pos_mrad", "sp_vel_mrads", "iq_mA", "uq_mV", "vbus_mV", "temp_dC",
            "tier", "nfault", "loop_hz", "enc_cdeg", "cs_a_mV", "cs_b_mV", "cs_c_mV", "stat"]
MODES = ["off", "torque", "velocity", "position", "haptic"]


def find_port():
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    return ports[0] if ports else None


def convert(raw):
    """Telemetry integers -> SI units for the page."""
    r = dict(zip(T_FIELDS, raw))
    return {
        "t": r["t_ms"] / 1000.0,
        "mode": MODES[r["mode"]] if 0 <= r["mode"] < len(MODES) else str(r["mode"]),
        "fault": r["fault"],
        "cal": bool(r["cal"]),
        "angle": r["angle_mrad"] / 1000.0,
        "vel": r["vel_mrads"] / 1000.0,
        "target": r["target_m"] / 1000.0,
        "sp_pos": r["sp_pos_mrad"] / 1000.0,
        "sp_vel": r["sp_vel_mrads"] / 1000.0,
        "iq": r["iq_mA"] / 1000.0,
        "uq": r["uq_mV"] / 1000.0,
        "vbus": r["vbus_mV"] / 1000.0,
        "temp": r["temp_dC"] / 10.0,
        "tier": r["tier"],
        "nfault": bool(r["nfault"]),
        "loop_hz": r["loop_hz"],
        "enc_deg": r["enc_cdeg"] / 100.0,
        "cs_a": r["cs_a_mV"] / 1000.0,
        "cs_b": r["cs_b_mV"] / 1000.0,
        "cs_c": r["cs_c_mV"] / 1000.0,
        "stat": r["stat"],
    }


class Board:
    """Serial connection, parsing, state shared with the HTTP handlers."""

    def __init__(self, port):
        self.port_arg = port
        self.ser = None
        self.wlock = threading.Lock()
        self.lock = threading.Lock()
        self.connected = False
        self.port = None
        self.seq = 0
        self.samples = collections.deque(maxlen=4000)   # (seq, sample)
        self.events = collections.deque(maxlen=500)     # (seq, event dict)
        self.params = {}
        self.calibration = None
        self.clients = 0
        self.rec_file = None
        self.rec_name = None
        self.saved_cal = self._load_cal()

    # ---- persistence ----
    def _load_cal(self):
        try:
            with open(CAL_FILE) as f:
                return json.load(f)
        except (OSError, ValueError):
            return None

    def _save_cal(self, cal):
        with open(CAL_FILE, "w") as f:
            json.dump(cal, f, indent=1)
        self.saved_cal = cal

    # ---- events to the page ----
    def _event(self, kind, **data):
        with self.lock:
            self.seq += 1
            data["kind"] = kind
            self.events.append((self.seq, data))

    def log(self, text, level="info"):
        print(f"[{level}] {text}")
        self._event("log", text=text, level=level)

    # ---- serial ----
    def send(self, line):
        with self.wlock:
            if not self.ser:
                return False
            try:
                self.ser.write((line.strip() + "\n").encode("ascii"))
                return True
            except (serial.SerialException, OSError):
                return False

    def run(self):
        threading.Thread(target=self._heartbeat, daemon=True).start()
        while True:
            port = self.port_arg or find_port()
            if not port:
                self._set_conn(False, None)
                time.sleep(0.5)
                continue
            try:
                s = serial.Serial(port, 115200, timeout=0.2)
                try:
                    s.dtr = True   # the board only sends while DTR is set
                except (serial.SerialException, OSError):
                    pass
                with self.wlock:
                    self.ser = s
                self._set_conn(True, port)
                self.log(f"connected to {port}")
                self.send("get")
                self._read_loop(s)
            except (serial.SerialException, OSError) as e:
                if self.connected:
                    self.log(f"board disconnected ({e.__class__.__name__})", "warn")
                elif str(e) != getattr(self, "_last_err", None):
                    self._last_err = str(e)
                    self.log(f"cannot open {port}: {e}", "warn")
            finally:
                with self.wlock:
                    if self.ser:
                        try:
                            self.ser.close()
                        except Exception:
                            pass
                    self.ser = None
                self._set_conn(False, None)
            time.sleep(0.5)

    def _set_conn(self, up, port):
        if up != self.connected or port != self.port:
            self.connected, self.port = up, port
            self._event("conn", connected=up, port=port)

    def _heartbeat(self):
        while True:
            if self.clients > 0:
                self.send("ping")
            time.sleep(0.2)

    def _read_loop(self, s):
        buf = b""
        while True:
            chunk = s.read(4096) or b""
            if not chunk:
                if not s.is_open:
                    return
                continue
            buf += chunk
            *lines, buf = buf.split(b"\n")
            for raw in lines:
                self._handle(raw.decode("ascii", "replace").strip())

    def _handle(self, line):
        if not line:
            return
        if line.startswith("T,"):
            parts = line.split(",")[1:]
            if len(parts) != len(T_FIELDS):
                return
            try:
                raw = [int(p, 16) if i == len(T_FIELDS) - 1 else int(p)
                       for i, p in enumerate(parts)]
            except ValueError:
                return
            sample = convert(raw)
            with self.lock:
                self.seq += 1
                self.samples.append((self.seq, sample))
                rec = self.rec_file
            if rec:
                rec.write(f"{time.time():.4f}," + ",".join(parts) + "\n")
        elif line.startswith("P,"):
            _, name, val = (line.split(",") + ["", ""])[:3]
            try:
                self.params[name] = float(val)
            except ValueError:
                return
            self._event("param", name=name, value=self.params[name])
        elif line.startswith("C,"):
            p = line.split(",")
            try:
                cal = {"zero_electric_angle": float(p[1]), "direction": int(p[2]),
                       "pp_check": int(p[3]), "ok": int(p[4])}
            except (IndexError, ValueError):
                return
            self.calibration = cal
            if cal["ok"] and cal["direction"] != 0:
                if (self.saved_cal or {}).get("zero_electric_angle") != cal["zero_electric_angle"] \
                        or (self.saved_cal or {}).get("direction") != cal["direction"]:
                    cal = dict(cal, saved_at=time.strftime("%Y-%m-%d %H:%M:%S"))
                    self._save_cal(cal)
                    self.log("calibration saved to knob_calibration.json")
            self._event("cal", calibration=self.calibration, saved=self.saved_cal)
        elif line.startswith("#"):
            text = line[1:].strip()
            level = "error" if text.startswith(("ERR", "FAULT", "FATAL")) else "info"
            self.log(text, level)
        else:
            self.log(line, "foc")   # SimpleFOC debug output

    # ---- recording ----
    def record(self, on):
        with self.lock:
            if on and not self.rec_file:
                os.makedirs(LOG_DIR, exist_ok=True)
                name = time.strftime("knob_%Y%m%d_%H%M%S.csv")
                f = open(os.path.join(LOG_DIR, name), "w")
                f.write("host_time," + ",".join(T_FIELDS) + "\n")
                self.rec_file, self.rec_name = f, name
            elif not on and self.rec_file:
                self.rec_file.close()
                self.rec_file = None
        self._event("rec", on=bool(self.rec_file), name=self.rec_name,
                    path=os.path.join(LOG_DIR, self.rec_name) if self.rec_name else None)

    def snapshot(self):
        return {"kind": "hello", "connected": self.connected, "port": self.port,
                "params": self.params, "calibration": self.calibration,
                "saved": self.saved_cal, "rec": bool(self.rec_file),
                "rec_name": self.rec_name, "fields": T_FIELDS}


def make_handler(board):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if self.path in ("/", "/index.html"):
                with open(PAGE, "rb") as f:
                    body = f.read()
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            elif self.path == "/events":
                self._events()
            elif self.path == "/state":
                try:
                    with open(SETTINGS_FILE, "rb") as f:
                        body = f.read()
                except OSError:
                    body = b"{}"
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            else:
                self.send_error(404)

        def _events(self):
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            board.clients += 1
            try:
                with board.lock:
                    last = board.seq
                self._push(board.snapshot())
                while True:
                    with board.lock:
                        samples = [s for q, s in board.samples if q > last]
                        events = [e for q, e in board.events if q > last]
                        last = board.seq
                    if samples or events:
                        self._push({"kind": "batch", "samples": samples, "events": events})
                    else:
                        self.wfile.write(b": keepalive\n\n")
                        self.wfile.flush()
                    time.sleep(0.04)
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            finally:
                board.clients -= 1

        def _push(self, obj):
            self.wfile.write(b"data: " + json.dumps(obj, separators=(",", ":")).encode() + b"\n\n")
            self.wfile.flush()

        def do_POST(self):
            n = int(self.headers.get("Content-Length", 0))
            if n > 2_000_000:
                self.send_error(413)
                return
            try:
                msg = json.loads(self.rfile.read(n) or b"{}")
            except ValueError:
                self.send_error(400)
                return
            ok = True
            if self.path == "/cmd":
                line = str(msg.get("line", ""))[:90]
                if not line.isascii() or "\n" in line:
                    self.send_error(400)
                    return
                ok = board.send(line)
            elif self.path == "/state":
                if not isinstance(msg, dict):
                    self.send_error(400)
                    return
                tmp = SETTINGS_FILE + ".tmp"
                with open(tmp, "w") as f:
                    json.dump(msg, f, indent=1)
                os.replace(tmp, SETTINGS_FILE)   # atomic: never a half-written file
            elif self.path == "/record":
                board.record(bool(msg.get("on")))
            elif self.path == "/loadcal":
                cal = board.saved_cal
                ok = bool(cal) and board.send(
                    f"calset {cal['zero_electric_angle']:.5f} {cal['direction']}")
            else:
                self.send_error(404)
                return
            body = json.dumps({"ok": ok}).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    return Handler


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port (default: first /dev/cu.usbmodem*)")
    ap.add_argument("--http-port", type=int, default=8765)
    args = ap.parse_args()

    board = Board(args.port)
    threading.Thread(target=board.run, daemon=True).start()
    server = ThreadingHTTPServer(("127.0.0.1", args.http_port), make_handler(board))
    server.daemon_threads = True
    print(f"Dashboard: http://127.0.0.1:{args.http_port}   (Ctrl+C to quit; the motor turns off)")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        board.send("stop")
        board.record(False)


if __name__ == "__main__":
    main()
