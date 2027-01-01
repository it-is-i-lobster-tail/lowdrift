#!/usr/bin/env python3
"""How much of a processor core the sound code needs, and whether the chip's own
maths gives the same samples. Counts instructions in QEMU, which is exact, but
QEMU does not model waiting for memory or for the floating-point unit."""
import re, subprocess, sys, time
p = subprocess.Popen(["qemu-system-xtensa", "-M", "esp32s3", "-nographic", "-monitor", "none", "-serial", "stdio", "-icount", "shift=2,sleep=off",
    "-drive", "file=build-sim/flash.bin,if=mtd,format=raw,snapshot=on", "-global", "driver=timer.esp32c3.timg,property=wdt_disable,value=true"],
    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
t, pcm = {}, {}
for line in p.stdout:
    if line.startswith("READY"): p.stdin.write("bench\n"); p.stdin.flush()
    if re.search("Guru|abort|assert", line): print(line)
    if line.startswith("PCM"): n, *v = line.split()[1:]; pcm[int(n)] = list(map(float, v))
    if line.startswith("BENCH"):
        f = line.split()[1:]
        if f[0] == "done": break
        t[f[0]] = {"all": int(f[1])} if f[0] == "ruler" else {k: int(v) for k, v in zip(f[1::2], f[2::2])}
p.kill()
unit = t["ruler"]["all"] / 10000  # clock ticks per instruction here
second = 48000 / 1024
def show(name, ticks): mi = ticks / unit * second / 1e6; print(f"{name:28} {mi:6.1f} million instructions a second = {mi / 240:5.1%} of one core at 1 clock each, {mi / 120:5.1%} at 2"); return mi
for k in t:
    if k != "ruler": show(k, t[k]["block"])
print(f"working out new settings: {max(v.get('set', 0) for v in t.values()) / unit / 240e3:.2f} ms at 1 clock each")
if len(sys.argv) > 1:
    ref = {int(l.split()[1]): list(map(float, l.split()[2:])) for l in open(sys.argv[1]) if l.startswith("PCM")}
    worst = max(abs(a - b) for k in ref for a, b in zip(ref[k], pcm[k])); print(f"{len(ref)} sounds, {sum(map(len, ref.values()))} samples compared with the PC: largest difference {worst:.1e} of full scale")
    sys.exit(bool(worst > 1e-4 or len(pcm) != 11))
