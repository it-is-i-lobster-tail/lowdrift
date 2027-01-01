#!/usr/bin/env python3
"""Loudness and band levels of the app's renders, for test_sound.c: run.sh <dir>, then this on <dir>/app."""
import numpy as np, pathlib, sys
from scipy.signal import lfilter
for s in range(10):
    x = np.fromfile(pathlib.Path(sys.argv[1]) / f"s{s}_0.f32", "<f4").astype(float); lv = []
    for hz in (60, 120, 250, 500, 1000, 2000, 4000):
        w = 2 * np.pi * hz / 48000; al = np.sin(w) / 2.8
        lv.append(lfilter([al, 0, -al], [1 + al, -2 * np.cos(w), 1 - al], x)[94 * 1024:])
    lv.append(x[94 * 1024:])
    print("{" + ", ".join(f"{10 * np.log10(np.mean(v ** 2)):.4f}f" for v in lv) + "},")
