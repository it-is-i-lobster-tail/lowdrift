#!/usr/bin/env python3
"""Run the simulator build in QEMU and check it behaves. See README.md."""
import argparse, os, random, re, shutil, subprocess, threading, time, queue, sys
ap = argparse.ArgumentParser()
ap.add_argument("--flash", default="build-sim/flash.bin"); ap.add_argument("--cuts", type=int, default=12)
ap.add_argument("--only"); ap.add_argument("--seed", type=int, default=1)
args = ap.parse_args()
fails = []; count = 0

def check(ok, what):
    global count
    count += 1
    print(("  ok    " if ok else "  FAIL  ") + what, flush=True)
    if not ok: fails.append(what)

class Board:
    def __init__(self, flash, fresh=True):
        self.flash = flash
        if fresh: shutil.copy(args.flash, flash)
        self.boot()
    def boot(self):
        self.p = subprocess.Popen(["qemu-system-xtensa", "-M", "esp32s3", "-nographic", "-monitor", "none", "-serial", "stdio",
            "-drive", f"file={self.flash},if=mtd,format=raw", "-global", "driver=timer.esp32c3.timg,property=wdt_disable,value=true"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.q = queue.Queue(); self.log = []
        threading.Thread(target=self._read, args=(self.p,), daemon=True).start()
        self.ready = self.wait("READY", 40)
    def _read(self, p):
        for raw in p.stdout: self.q.put(raw.decode(errors="replace").strip())
    def wait(self, pattern, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            try: line = self.q.get(timeout=max(0.01, end - time.time()))
            except queue.Empty: break
            self.log.append(line)
            if re.search(pattern, line): return line
        raise SystemExit(f"no '{pattern}' within {timeout} s; last lines:\n" + "\n".join(self.log[-25:]))
    def send(self, text):
        self.p.stdin.write((text + "\n").encode()); self.p.stdin.flush(); return self.wait("^(OK|ERR)")
    def status(self):
        self.send_raw("status"); line = self.wait("^STATUS")
        return {k: v for k, v in (f.split("=") for f in line.split()[1:])}
    def send_raw(self, t): self.p.stdin.write((t + "\n").encode()); self.p.stdin.flush()
    def tap(self, what, hold=0.15):
        self.send(f"{what} 1"); time.sleep(hold); self.send(f"{what} 0"); time.sleep(0.1)
    def cut(self): self.p.kill(); self.p.wait()  # power cut: no warning at all

T0 = 1830322740 // 60 * 60  # any date will do
def hhmm(t): return time.strftime("%H:%M", time.gmtime(t))

def scenario_controls(b):
    check("settings=defaults" in b.ready and "time_ok=0" in b.ready, "first start: default settings, clock reported as not set")
    s = b.status(); check(s["mode"] == "off" and s["boost"] == "0", "stays dark and silent after plugging in")
    b.tap("power"); time.sleep(2); s = b.status()
    check(s["mode"] == "on" and float(s["light"]) > 0.55 and s["boost"] == "1", "on/off button fades the light on")
    check(s["source"] == "engine" and -60 < float(s["level"]) < -30, f"and it plays Basement AC ({s['level']} dB of full scale)")
    order = [l for l in b.log if l.startswith("OUT")]
    t = {l.split()[2]: int(l.split()[1]) for l in order}
    check(order and order[0].split()[2] == "boost" and t["light"] - t["boost"] >= 50, f"12 V converter runs {t['light'] - t['boost']} ms before the first load")
    b.send("knob 7"); time.sleep(.1); check(b.status()["volume"] == "44", "seven clicks of the knob raise the volume by 14")
    b.send("cc 400 0"); time.sleep(.2); s = b.status(); check(s["supply"] == "1", "a weak USB port is recognised")
    b.send("cc 1700 0"); b.send("rail 3900"); time.sleep(.3); d = float(b.status()["droop"]); check(d < 0.2, f"sagging 5 V rail cuts the load to {d:.0%}")
    b.send("rail 4950"); time.sleep(6); check(float(b.status()["droop"]) > 0.95, "and full power comes back by itself")
    b.tap("power"); time.sleep(6); s = b.status(); check(s["mode"] == "off" and s["boost"] == "0" and s["amp"] == "0", "off: everything switched off, converter last")
    order = [l.split()[2] for l in b.log if l.startswith("OUT")]; check(order[-1] == "boost", "converter was the last thing off")
    b.send("reset 1"); time.sleep(3.3); c = int(b.status()["countdown"]); b.send("reset 0"); check(6 <= c <= 7, f"factory reset counts down ({c} s left), letting go cancels")
    time.sleep(1.2); s = b.status(); check(s["volume"] == "44", "settings kept after the cancelled reset")
    check(int(s["worst_us"]) < 50000, f"longest control loop {int(s['worst_us']) / 1000:.0f} ms in the simulator, limit 50 (a button must react within 100)")
    b.send("reset 1"); r = b.wait("READY", 40); check("settings=defaults" in r, "ten second hold erases the settings and restarts")

def scenario_alarm(b):
    b.send("tz UTC0"); b.send(f"time {T0}"); b.send(f"alarm 0 {hhmm(T0 + 660)} 127 5 60")
    s = b.status(); check(int(s["next"]) == (T0 + 660) // 60 * 60 and s["time_ok"] == "1", "alarm is scheduled")
    b.send("rate 60")  # one simulated minute a second
    time.sleep(3); check(b.status()["mode"] == "off", "dark before sunrise")
    time.sleep(5); s = b.status(); l1 = float(s["light"]); check(s["mode"] == "sunrise" and 0 < l1 < 0.9, f"sunrise is rising ({l1:.2f})")
    for _ in range(40):
        s = b.status()
        if s["mode"] == "alarm": break
        time.sleep(.2)
    late = int(s["utc"]) - int(s["next"]); check(s["mode"] == "alarm" and s["sound"] == "255" and 0 <= late <= 60, f"alarm rings, {late} s of fast-forward clock late")
    b.send("rate 1"); time.sleep(3); v = float(b.status()["playing"]); check(0 < v < .6, f"sound rises gently ({v:.2f} after 3 s)")
    b.send("action 1"); time.sleep(.9); b.send("action 0"); time.sleep(.6); s = b.status(); check(s["mode"] == "snooze" and s["playing"] == "0.000", "holding the knob snoozes it")
    b.send("rate 60"); time.sleep(10.5); check(b.status()["mode"] == "alarm", "it rings again after nine minutes"); b.send("rate 1")
    b.tap("action"); s = b.status(); check(s["mode"] == "off" and int(s["next"]) == (T0 + 660) // 60 * 60 + 86400, "a press stops it and tomorrow's is set")

def wait_for(b, test, seconds=8):
    end = time.time() + seconds
    while time.time() < end:
        s = b.status()
        if test(s): return s
        time.sleep(.1)
    return b.status()

def scenario_sounds(b):
    b.tap("power"); b.send("knob 15"); time.sleep(3)
    for i in range(10):
        b.send(f"sound {i}"); time.sleep(1.6); s = b.status()
        if s["source"] != "engine" or not -55 < float(s["level"]) < -15: check(False, f"sound {i}: {s['source']} {s['level']}")
    check(True, "all ten sounds play, one after the other")
    b.send("sound 6 100 0 80 20 90"); b.wait("SAVED")
    b.send("sound 16"); s = wait_for(b, lambda s: s["source"] == "file"); check(s["source"] == "file", "a recording from the card takes over")
    time.sleep(1.5); a = float(b.status()["level"]); check(-60 < a < -20, f"and can be heard ({a} dB)")
    s = wait_for(b, lambda s: int(s["loops"]) >= 3, 30); check(int(s["loops"]) >= 3 and s["gaps"] == "0", f"it loops ({s['loops']} times) without a gap")
    b.send("sound 17"); time.sleep(.3); s = wait_for(b, lambda s: s["source"] == "file"); check(s["source"] == "file", "changing to another recording")
    b.send("sound 99"); s = wait_for(b, lambda s: s["source"] == "engine"); check(s["source"] == "engine", "a recording that is not there: a LowDrift sound plays instead")
    b.send("sound 16"); wait_for(b, lambda s: s["source"] == "file"); b.send("card 2")
    s = wait_for(b, lambda s: s["source"] == "engine"); check(s["source"] == "engine", "card stops answering while it plays: a LowDrift sound takes over"); b.send("card 1")
    b.tap("power"); time.sleep(4); s = b.status(); check(s["source"] == "none" and float(s["level"]) < -80, "off is silent")
    check("settings=loaded" in (b.cut() or b.boot() or b.ready), "chosen sound kept through a power cut")

def scenario_alarm_sound(b):
    b.send("tz UTC0"); b.send("card 0"); b.send(f"time {T0}"); b.send(f"alarm 0 {hhmm(T0 + 60)} 127 0 60 16"); b.send(f"time {T0 + 58}")
    s = wait_for(b, lambda s: s["source"] == "tone", 12); check(s["mode"] == "alarm" and s["source"] == "tone", "alarm with a recording but no card: the built-in tone rings")
    b.tap("action"); time.sleep(2); b.send("card 1"); b.send(f"alarm 0 {hhmm(T0 + 600)} 127 0 60 16"); b.send(f"time {T0 + 598}")
    s = wait_for(b, lambda s: s["source"] == "file", 12); check(s["mode"] == "alarm" and s["source"] == "file", "with the card in, the recording wakes you")
    b.send("card 2"); s = wait_for(b, lambda s: s["source"] == "tone", 12); check(s["source"] == "tone", "card fails while the alarm rings: the tone takes over")
    b.tap("action"); time.sleep(1.5); s = b.status(); check(s["source"] == "none", "a press stops it")

def scenario_power_cut(b):
    b.send("tz UTC0"); b.send(f"time {T0}"); b.send(f"alarm 1 {hhmm(T0 + 120)} 127 0 70"); b.wait("SAVED")
    b.cut(); time.sleep(.2); b.boot(); check("settings=loaded" in b.ready, "alarm survives a power cut")
    b.send(f"time {T0 + 300}"); time.sleep(.5); check(b.status()["mode"] == "alarm", "alarm missed by three minutes still rings")
    b.tap("action"); b.wait("SAVED"); b.cut(); b.boot(); b.send(f"time {T0 + 330}"); time.sleep(.5)
    check(b.status()["mode"] == "off", "it does not ring again after the next cut")

def scenario_cuts(b):
    rnd = random.Random(args.seed); want = 30; seen = {30}
    for i in range(args.cuts):  # cut the power at random moments around a save
        d = rnd.choice([2, 4, 6]) if want < 40 else -rnd.choice([10, 12])
        b.send(f"knob {d // 2}"); want += d; seen.add(want)
        time.sleep(1.0 + rnd.random() * .12); b.cut(); b.boot()
        got = int(b.status()["volume"])
        if "settings=loaded" not in b.ready and i: check(False, f"cut {i + 1}: settings lost"); return
        if got not in (want, want - d): check(False, f"cut {i + 1}: volume {got}, expected {want} or {want - d}"); return
        want = got
    check(True, f"{args.cuts} power cuts within 0.12 s of a save: always the old or the new settings, never damage")

for name, fn in [(k[9:], v) for k, v in list(globals().items()) if k.startswith("scenario_")]:
    if args.only and args.only != name: continue
    print(name); flash = f"/tmp/flash-{name}.bin"; b = Board(flash)
    try: fn(b)
    finally: b.cut(); os.unlink(flash)
    crash = [l for l in b.log if re.search("Guru|panic|assert|abort", l)]; check(not crash, "no crash in the log" + "".join("\n" + l for l in crash[:3]))
print(f"{count} checks, {len(fails)} failed"); sys.exit(bool(fails))
