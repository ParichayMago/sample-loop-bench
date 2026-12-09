#!/usr/bin/env python3
"""Drives the real window under Xvfb: drags both markers, presses Space, and
checks the audio the app produced (captured through SDL's disk driver)."""

import math
import os
import queue
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import wave

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, "build", "sample-loop-bench")
WAV = os.path.join(ROOT, "fixtures", "reed.wav")
PAD_X = 14  # matches src/main.c


def load_fixture():
    with wave.open(WAV) as w:
        n = w.getnframes()
        return [v / 32768.0 for v in struct.unpack("<%dh" % n, w.readframes(n))]


class Session:
    def __init__(self, tmp):
        self.tmp = tmp
        self.xvfb = None
        self.app = None
        self.lines = queue.Queue()
        self.raw = os.path.join(tmp, "out.raw")

    def start(self):
        r, w = os.pipe()
        self.xvfb = subprocess.Popen(
            ["Xvfb", "-displayfd", str(w), "-screen", "0", "1280x600x24", "-nolisten", "tcp"],
            pass_fds=[w], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.close(w)
        deadline = time.time() + 10
        num = b""
        while not num.endswith(b"\n"):
            if time.time() > deadline or self.xvfb.poll() is not None:
                raise RuntimeError("Xvfb did not start")
            num += os.read(r, 16)
        os.close(r)
        self.env = dict(os.environ, DISPLAY=":" + num.decode().strip(), GDK_BACKEND="x11",
                        SDL_AUDIODRIVER="disk", SDL_DISKAUDIOFILE=self.raw)
        self.env.pop("WAYLAND_DISPLAY", None)
        # SDL announces the disk driver on stderr; keep that for failures only.
        self.errlog = open(os.path.join(self.tmp, "stderr.txt"), "w+")
        self.app = subprocess.Popen([APP, WAV], cwd=ROOT, env=self.env, text=True,
                                    stdout=subprocess.PIPE, stderr=self.errlog)
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self):
        for line in self.app.stdout:
            self.lines.put(line.strip())

    def stop(self):
        for proc in (self.app, self.xvfb):
            if proc and proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()

    def xdo(self, *args):
        out = subprocess.run(["xdotool", *map(str, args)], env=self.env, check=True,
                             capture_output=True, text=True, timeout=10).stdout
        time.sleep(0.05)
        return out

    def loop(self):
        """Next loop_start/loop_end report from the app."""
        line = self.lines.get(timeout=5)
        fields = dict(part.split("=") for part in line.split())
        return int(fields["loop_start"]), int(fields["loop_end"])

    def window_width(self):
        deadline = time.time() + 10
        while time.time() < deadline:
            found = subprocess.run(["xdotool", "search", "--name", "Sample Loop Bench"],
                                   env=self.env, capture_output=True, text=True, timeout=10)
            ids = found.stdout.split()
            if ids:
                geo = dict(line.split("=") for line in
                           self.xdo("getwindowgeometry", "--shell", ids[0]).split())
                if int(geo["WIDTH"]) > 300:
                    assert (geo["X"], geo["Y"]) == ("0", "0"), geo
                    return int(geo["WIDTH"])
            time.sleep(0.1)
        raise RuntimeError("window did not appear")

    def drag(self, x0, y0, x1, y1):
        self.xdo("mousemove", x0, y0)
        self.xdo("mousedown", 1)
        steps = 12
        for i in range(1, steps + 1):
            self.xdo("mousemove", round(x0 + (x1 - x0) * i / steps), round(y0 + (y1 - y0) * i / steps))
        self.xdo("mouseup", 1)

    def shot(self, name):
        if shutil.which("scrot"):
            path = os.path.join(ROOT, "build", name)
            subprocess.run(["scrot", "-o", path], env=self.env, timeout=10,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main():
    for tool in ("Xvfb", "xdotool"):
        if not shutil.which(tool):
            print("gui_test: skipped, %s is not installed" % tool)
            return 0

    ref = load_fixture()
    n = len(ref)
    rising = {i for i in range(1, n) if ref[i - 1] < 0 <= ref[i]}

    with tempfile.TemporaryDirectory() as tmp:
        s = Session(tmp)
        try:
            s.start()
            start, end = s.loop()
            assert start in rising and end in rising, (start, end)
            assert n * 0.3 < start < n * 0.4 and n * 0.6 < end < n * 0.7, (start, end)

            width = s.window_width() - 2 * PAD_X
            px = n / width  # frames per pixel

            def x_of(frame):
                return round(PAD_X + frame / px)

            def pointer_frame(x):
                """Frame under pointer position x, rounded as src/main.c does."""
                return math.floor((x - PAD_X) * n / width + 0.5)

            time.sleep(0.5)
            s.shot("gui_test_initial.png")

            def quiet():
                time.sleep(0.3)
                return s.lines.empty()

            crossings = sorted(rising)
            at = crossings.index(end)

            # Arrow keys do nothing until a marker is selected.
            s.xdo("mousemove", x_of((start + end) // 2), 150)
            s.xdo("key", "Right")
            assert quiet()

            # Click the end marker, then step it: Right and Left go to the
            # neighbouring rising crossing, with Shift a single frame.
            s.xdo("mousemove", x_of(end), 150)
            s.xdo("click", 1)
            assert quiet()
            s.shot("gui_test_selected.png")
            s.xdo("key", "Right")
            assert s.loop() == (start, crossings[at + 1])
            s.xdo("key", "Left")
            s.xdo("key", "Left")
            assert s.loop() == (start, end)
            assert s.loop() == (start, crossings[at - 1])
            s.xdo("key", "shift+Right")
            assert s.loop() == (start, crossings[at - 1] + 1)
            s.xdo("key", "shift+Right")
            assert s.loop() == (start, crossings[at - 1] + 2)

            # Clicking a marker that sits off a crossing selects it without
            # shifting it, even if the pointer wobbles during the click.
            s.xdo("mousemove", x_of(start), 150)
            s.xdo("mousedown", 1)
            s.xdo("mousemove", x_of(start) + 2, 150)
            s.xdo("mouseup", 1)
            s.xdo("mousemove", x_of(crossings[at - 1]), 150)
            s.xdo("mousedown", 1)
            s.xdo("mousemove", x_of(crossings[at - 1]) + 2, 150)
            s.xdo("mouseup", 1)
            assert quiet()
            s.xdo("key", "shift+Left")
            assert s.loop() == (start, crossings[at - 1] + 1)
            s.xdo("key", "Right")
            assert s.loop() == (start, end)

            # The start marker steps the same way and cannot pass the end.
            first = crossings.index(start)
            s.xdo("mousemove", x_of(start) - 20, 12)
            s.xdo("click", 1)
            s.xdo("key", "Left")
            assert s.loop() == (crossings[first - 1], end)
            s.xdo("key", "Right")
            assert s.loop() == (start, end)

            # Clicking away from the markers deselects.
            s.xdo("mousemove", x_of((start + end) // 2), 150)
            s.xdo("click", 1)
            s.xdo("key", "Left")
            assert quiet()

            # Start marker, grabbed by its line: lands on the frame under the
            # pointer, which here is not a crossing.
            target = x_of(0.26 * 22050)
            s.drag(x_of(start), 150, target, 170)
            new_start, new_end = s.loop()
            assert new_end == end, (new_end, end)
            assert new_start == pointer_frame(target), (new_start, pointer_frame(target))
            assert new_start not in rising, new_start
            start = new_start

            # End marker, grabbed by its flag: the line goes to the pointer too.
            target = x_of(0.80 * 22050)
            s.drag(x_of(end) + 20, 12, target, 12)
            new_start, new_end = s.loop()
            assert new_start == start, (new_start, start)
            assert new_end == pointer_frame(target), (new_end, pointer_frame(target))
            assert new_end not in rising, new_end
            end = new_end

            # A press away from both markers moves nothing.
            s.drag(x_of((start + end) // 2), 150, x_of(end) + 200, 150)
            assert s.lines.empty()

            # The start marker cannot cross the end marker.
            s.drag(x_of(start), 150, x_of(end) + 150, 150)
            crossed, same_end = s.loop()
            assert same_end == end and crossed == end - 16, (crossed, same_end)
            # The markers now share a pixel; the left side takes the start one.
            s.drag(x_of(crossed) - 3, 150, x_of(start), 150)
            back, _ = s.loop()
            assert back == start, (back, start)

            # Shift pulls the marker to the rising crossing nearest the pointer.
            target = x_of(end) + 31
            s.xdo("keydown", "shift")
            s.drag(x_of(end), 150, target, 150)
            s.xdo("keyup", "shift")
            _, snapped_end = s.loop()
            nearest = min(rising, key=lambda c: abs(c - pointer_frame(target)))
            assert snapped_end == nearest, (snapped_end, nearest)
            assert snapped_end != pointer_frame(target)
            s.drag(x_of(snapped_end), 150, x_of(end), 150)
            assert s.loop() == (start, end)

            # A long hold to start with, so there is time to move a marker mid-pass.
            target = x_of(1.50 * 22050)
            s.drag(x_of(end), 150, target, 150)
            _, end = s.loop()
            assert end == pointer_frame(target), (end, pointer_frame(target))

            # Space: the whole lead-in once, then the loop. The first pass ends
            # 1.5 s in and the second 2.75 s in.
            s.xdo("mousemove", x_of(end), 150)
            s.xdo("key", "space")
            time.sleep(1.8)

            # Mid-pass, pull the end marker in to well behind the play position.
            target = x_of(0.45 * 22050)
            s.xdo("mousedown", 1)
            s.xdo("mousemove", target, 150)
            s.shot("gui_test_pending.png")
            s.xdo("mouseup", 1)
            same_start, short_end = s.loop()
            assert same_start == start, (same_start, start)
            assert short_end == pointer_frame(target), (short_end, pointer_frame(target))
            assert short_end not in rising, short_end

            time.sleep(1.6)
            s.shot("gui_test_playing.png")

            # The marker that was dragged is the selected one: step it while playing.
            s.xdo("key", "Left")
            _, nudged_end = s.loop()
            assert nudged_end == max(c for c in rising if c < short_end), nudged_end
            time.sleep(1.2)
            s.xdo("key", "space")
            time.sleep(0.6)
            s.xdo("key", "ctrl+q")
            assert s.app.wait(timeout=5) == 0

            with open(s.raw, "rb") as f:
                data = f.read()
            out = struct.unpack("<%df" % (len(data) // 4), data[:len(data) // 4 * 4])
            first = next(i for i, v in enumerate(out) if v != 0.0) - 1  # frame 0 is silent
            played = out[first:]

            # The attack once, the pass that was sounding finished on the old
            # end, then the short loop, then the nudged one: every change at a
            # pass boundary, no cut mid-pass and no second attack.
            def matches(old_passes, short_passes):
                want = (ref[:end] + ref[start:end] * old_passes +
                        ref[start:short_end] * short_passes + ref[start:nudged_end] * 3)
                return len(played) > len(want) and all(
                    abs(a - b) < 1e-6 for a, b in zip(played, want))

            found = [(k, m) for k in range(0, 4) for m in range(1, 16) if matches(k, m)]
            assert len(found) == 1 and found[0][0] == 1, found
            # The second Space stopped it.
            assert all(v == 0.0 for v in out[-2205:])
            print("gui_test: ok (attack once, loop %d..%d, then %d..%d and %d..%d from pass boundaries, "
                  "verified sample for sample)" % (start, end, start, short_end, start, nudged_end))
            return 0
        except BaseException:
            if s.app:
                s.errlog.seek(0)
                sys.stderr.write(s.errlog.read())
            raise
        finally:
            s.stop()


if __name__ == "__main__":
    sys.exit(main())
