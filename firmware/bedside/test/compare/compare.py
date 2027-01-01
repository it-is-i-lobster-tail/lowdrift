#!/usr/bin/env python3
"""Compare two folders of test renders: the app's engine and the firmware's."""
import sys, pathlib, numpy as np
a, b = map(pathlib.Path, sys.argv[1:3]); worst = 0; names = sorted(p.name for p in a.glob("*.f32"))
assert len(names) == 41, f"{len(names)} renders, expected 41"
for n in names:
    x, y = (np.fromfile(d / n, "<f4").astype(float) for d in (a, b))
    assert len(x) == len(y) > 48000 and np.isfinite(y).all(), n
    db = lambda v: 20 * np.log10(np.sqrt(np.mean(v ** 2)) + 1e-12)
    rel = db(y - x) - db(x); level = db(y) - db(x)
    same = np.mean(x == y); worst = max(worst, rel) if worst else rel
    print(f"{n:14} level {db(x):6.1f} dBFS  level error {level:+.4f} dB  difference {rel:7.1f} dB below the sound  identical samples {same:.1%}")
print(f"worst difference {worst:.1f} dB"); sys.exit(bool(worst > -60))
