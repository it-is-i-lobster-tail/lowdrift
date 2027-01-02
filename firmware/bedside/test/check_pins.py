#!/usr/bin/env python3
"""Compare main/board.h with the main board's KiCad layout. Needs only Python."""
import pathlib, re, sys
here = pathlib.Path(__file__).resolve().parent.parent
pcb = (here / "../../hardware/bedside-main-board/lowdrift-bedside-main.kicad_pcb").read_text()
# ESP32-S3-WROOM-1 pad number to GPIO number, from the module's datasheet
gpio = {4: 4, 5: 5, 6: 6, 7: 7, 8: 15, 9: 16, 10: 17, 11: 18, 12: 8, 13: 19, 14: 20, 15: 3, 16: 46, 17: 9, 18: 10,
        19: 11, 20: 12, 21: 13, 22: 14, 23: 21, 24: 47, 25: 48, 26: 45, 27: 0, 28: 35, 29: 36, 30: 37, 31: 38, 32: 39,
        33: 40, 34: 41, 35: 42, 38: 2, 39: 1}
start = pcb.index('(fp_text reference "U5"')
start = pcb.rindex("(footprint ", 0, start)
end = pcb.index("\n  (footprint ", start + 1)
nets = {int(n): net.strip("/") for n, net in re.findall(r'\(pad "(\d+)"(?:(?!\(pad ).)*?\(net \d+ "([^"]*)"\)', pcb[start:end], re.S)}
board = {gpio[p]: n for p, n in nets.items() if p in gpio}
bad = 0
defs = re.findall(r"#define PIN_(\w+) (\d+)", (here / "main/board.h").read_text())
for name, pin in defs:
    if board.get(int(pin)) != name:
        print(f"PIN_{name} is GPIO {pin} in board.h, but that pin is {board.get(int(pin))!r} on the board")
        bad += 1
print(f"{len(defs)} pins compared, {bad} wrong")
sys.exit(bad != 0 or len(defs) < 20)
