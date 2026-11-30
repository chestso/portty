#!/usr/bin/env python3
"""End-to-end check: a Wayland selection drag must end when the button is released.

Why this needs a real compositor: the bug only exists on Wayland, and only when
the pointer leaves the *content surface* while the button is held (see
docs/native-input.md). SDL's pointer-leave handler raises a fabricated release
for the still-pressed button and then drops the real one, so the application
keeps the drag alive and the selection follows the pointer forever. Dragging
off the window into another application does not reproduce it — the implicit
grab keeps every event on the grab surface and no `leave` is sent.

How it runs: Mutter's RemoteDesktop D-Bus API drives the real pointer, and the
driver closes the loop on portty's own `-v` log, so nothing has to be known
about where the compositor put the window. It sweeps for the content surface,
finds its top edge (libdecor's title bar above it), presses, carries the
pointer up into the title bar and back, releases, then moves a few cells away
and reads the selection out of `dumpstate`. The selection must still end where
the button came up.

Requirements: a GNOME/Mutter Wayland session, python-gi, and a portty built
with wayland-client. This moves the real pointer and clicks — do not run it
while doing something else. It is not part of `make check` for that reason.

usage: scripts/wayland-drag-e2e.py [--portty PATH] [-v]

exit status: 0 pass, 1 fail, 2 cannot run (no Mutter RemoteDesktop, no
python-gi, no portty binary).
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

try:
    from gi.repository import Gio, GLib
except ImportError:  # pragma: no cover - environment guard
    sys.exit("python-gi is required: the harness drives Mutter over D-Bus")

REMOTE_DESKTOP = "org.gnome.Mutter.RemoteDesktop"
REMOTE_DESKTOP_PATH = "/org/gnome/Mutter/RemoteDesktop"
SESSION_IFACE = "org.gnome.Mutter.RemoteDesktop.Session"
BTN_LEFT = 272  # linux/input-event-codes.h

# How long portty waits before dumping its state; the driver has to be done by
# then. Generous: the sweep for the window alone can take a few seconds.
DUMP_WAIT = 20.0
SWEEP_STEP = 120
EDGE_STEP = 30
SCREEN_W, SCREEN_H = 1920, 1080  # relative motion clamps at the far corner


class Session:
    """A Mutter RemoteDesktop session: pointer and keyboard injection."""

    def __init__(self):
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        self.path = self.bus.call_sync(
            REMOTE_DESKTOP, REMOTE_DESKTOP_PATH, REMOTE_DESKTOP, "CreateSession",
            None, GLib.VariantType.new("(o)"), Gio.DBusCallFlags.NONE, -1,
            None).unpack()[0]
        self.call("Start", None, None)

    def call(self, method, sig, args):
        return self.bus.call_sync(REMOTE_DESKTOP, self.path, SESSION_IFACE, method,
                                  GLib.Variant(sig, args) if sig else None, None,
                                  Gio.DBusCallFlags.NONE, -1, None)

    def rel(self, dx, dy, settle=0.04):
        """Relative motion. Deltas are 1:1, and a huge negative one clamps at
        the top-left corner, which is how the origin gets calibrated."""
        self.call("NotifyPointerMotionRelative", "(dd)", (float(dx), float(dy)))
        time.sleep(settle)

    def home(self):
        self.rel(-20000, -20000, 0.2)

    def button(self, state):
        self.call("NotifyPointerButton", "(ib)", (BTN_LEFT, state))
        time.sleep(0.1)


def read(path):
    try:
        with open(path, "rb") as fh:
            return fh.read().decode("utf-8", "replace")
    except OSError:
        return ""


class Harness:
    def __init__(self, portty, workdir, verbose):
        self.portty = portty
        self.workdir = workdir
        self.verbose = verbose
        self.log = os.path.join(workdir, "portty.log")
        self.dump = os.path.join(workdir, "state.json")
        self.script = os.path.join(workdir, "script.txt")
        self.session = None

    def pointer_inside(self):
        """Last enter/leave portty reported."""
        state = False
        for line in read(self.log).splitlines():
            if "Pointer entered the window" in line:
                state = True
            elif "Pointer left the window" in line:
                state = False
        return state

    def start(self):
        with open(self.script, "w") as fh:
            fh.write("wait %.1f\ndumpstate %s\nquit\n" % (DUMP_WAIT, self.dump))
        self.session = Session()
        self.proc = subprocess.Popen([self.portty, "-v", "-S", self.script],
                                     stdout=subprocess.DEVNULL,
                                     stderr=open(self.log, "wb"))
        time.sleep(1.2)

    def find_inside(self):
        self.session.home()
        y = 80
        while y < SCREEN_H - 20:
            x = 60
            while x < SCREEN_W - 20:
                self.session.rel(SWEEP_STEP, 0)
                x += SWEEP_STEP
                if self.pointer_inside():
                    return (x, y)
            self.session.rel(-(x - 60), SWEEP_STEP)
            y += SWEEP_STEP
        return None

    def find_top_edge(self, px, py):
        y = py
        while y > 40:
            self.session.rel(0, -EDGE_STEP, 0.06)
            y -= EDGE_STEP
            if not self.pointer_inside():
                return y
        return None

    def run(self):
        self.start()
        found = self.find_inside()
        if not found:
            print("FAIL: never entered the window — is the injected pointer moving?")
            return False
        px, py = found
        self.note(f"inside the window at {px},{py}")

        edge_y = self.find_top_edge(px, py)
        if edge_y is None:
            print("FAIL: never reached the top of the window")
            return False
        self.note(f"content surface ends at y={edge_y} (title bar above it)")

        # Back inside, then the excursion that makes SDL raise its fabricated
        # release: press, cross into the title bar, come back.
        self.session.rel(0, py - edge_y, 0.2)
        if not self.pointer_inside():
            print("FAIL: could not get back inside the content surface")
            return False
        self.session.button(True)
        up = 0
        while up < (py - edge_y) + 40:
            self.session.rel(0, -EDGE_STEP, 0.06)
            up += EDGE_STEP
        time.sleep(0.2)
        self.session.rel(0, up, 0.06)
        time.sleep(0.2)
        self.session.button(False)
        time.sleep(0.4)

        # Away from the release point: with the drag ended this extends nothing.
        for dx, dy in ((120, 0), (120, 0), (120, 0), (0, 100), (0, 100)):
            self.session.rel(dx, dy, 0.06)
            if not self.pointer_inside():
                self.session.rel(-dx, -dy, 0.06)
                break

        self.proc.wait(timeout=DUMP_WAIT + 15)
        return self.check(py - edge_y)

    def check(self, press_offset_y):
        try:
            with open(self.dump) as fh:
                state = json.load(fh)
        except (OSError, json.JSONDecodeError):
            print("FAIL: portty wrote no state dump")
            return False
        geo = state.get("geometry") or {}
        sel = state.get("selection")
        press_row = press_offset_y // (geo.get("cell_h_px") or 22)
        self.note(f"grid {geo.get('cols')}x{geo.get('rows')}, selection={sel}")
        if not sel:
            print("FAIL: nothing selected — the press never reached the grid")
            return False
        if sel["end_row"] > press_row + 3:
            print("FAIL: the selection followed the pointer after the release "
                  f"(end_row {sel['end_row']}, release row {press_row})")
            return False
        print("PASS: the release ended the drag; the later motion extended nothing")
        return True

    def note(self, text):
        if self.verbose:
            print("  " + text)

    def finish(self):
        proc = getattr(self, "proc", None)
        if proc and proc.poll() is None:
            proc.kill()
            proc.wait()


def main():
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--portty", default=os.path.join(repo, "build/src/portty"),
                        help="portty binary to test (default: %(default)s)")
    parser.add_argument("--keep", action="store_true",
                        help="keep the log and dump (print their directory)")
    parser.add_argument("-v", "--verbose", action="store_true",
                        help="print the harness's own progress")
    args = parser.parse_args()

    if not os.access(args.portty, os.X_OK):
        sys.exit(f"no portty binary at {args.portty} (build it, or pass --portty)")

    workdir = tempfile.mkdtemp(prefix="portty-drag-e2e.")
    harness = Harness(args.portty, workdir, args.verbose)
    try:
        ok = harness.run()
    except GLib.Error as exc:
        print(f"FAIL: Mutter RemoteDesktop is not available: {exc.message}")
        return 2
    finally:
        harness.finish()
        if args.keep:
            print(f"log and dump kept in {workdir}")
        else:
            shutil.rmtree(workdir, ignore_errors=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
