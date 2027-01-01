#!/usr/bin/env python3
"""Turn the app's sound settings into C, so both always use the same numbers.
Run after changing SoundCharacter.swift or Preset.swift; --check is for CI."""
import pathlib, re, sys
root = pathlib.Path(__file__).resolve().parents[3]
kit = root / "LowdriftKit/Sources"
out = root / "firmware/bedside/components/sound/characters.inc"
src = (kit / "LowdriftDSP/SoundCharacter.swift").read_text()
num = lambda s: float(s.replace("_", ""))
order = re.findall(r"^    case (\w+)", src[:src.index("public var character")], re.M)
init = src[src.index("public init("):]
params = re.findall(r"^        (\w+): (Float|SIMD8<Float>)(?: = ([-\d._]+))?,?$", init[:init.index(") {")], re.M)
presets = (kit / "LowdriftCore/Preset.swift").read_text()
lines = [f"// Made by tools/characters.py from the app's Swift source. Do not edit.\n// Order: {', '.join(p[0] for p in params)}"]
controls = []
for name in order:
    body = re.search(rf"static let {name} = SoundCharacter\((.*?)\n    \)", src, re.S)[1]
    given = dict(re.findall(r"^\s*(\w+): (.*?),?$", body, re.M))
    assert set(given) <= {p[0] for p in params}, name
    vals = []
    for field, kind, default in params:
        v = given.get(field, default)
        assert v, (name, field)
        if kind != "Float": vals.append("{" + ", ".join(f"{num(x)}f" for x in re.findall(r"-?[\d._]+", v[v.index("("):])) + "}")
        else: vals.append(f"{num(v)}f")
    lines.append(f"[SOUND_{re.sub('([A-Z]+)', r'_\1', name).upper()}] = {{" + ", ".join(vals) + "},")
    c = re.search(rf"case \.{name}: return SoundControls\(depth: (\d+), airflow: (\d+), hum: (\d+)\)", presets)
    controls.append("{" + ", ".join(c.groups()) + ", 50, 50}")
text = "\n".join(lines) + "\n"
text2 = "// Made by tools/characters.py. Depth, airflow, hum, flutter, drift\n" + ",\n".join(controls) + "\n"
out2 = out.with_name("controls.inc")
if "--check" in sys.argv:
    ok = out.read_text() == text and out2.read_text() == text2
    print("sound settings match the app" if ok else "the app's sounds changed: run tools/characters.py"); sys.exit(not ok)
out.write_text(text); out2.write_text(text2); print(f"{len(order)} sounds, {len(params)} numbers each")
