#!/usr/bin/env python3
"""The Bluetooth identifiers in PROTOCOL.md, the firmware and the app must be the same."""
import pathlib, re, sys, uuid
here = pathlib.Path(__file__).resolve().parent.parent
text = (here / "PROTOCOL.md").read_text(); code = (here / "main/ble.c").read_text()
base = re.search(r"Service `([0-9a-f-]{36})`", text)[1]
raw = re.search(r"BLE_UUID128_INIT\((.*?)\)", code)[1].split(", ")
bad = 0
for n in map(int, re.findall(r"= UUID\((\d)\)", code)):
    made = str(uuid.UUID(bytes=bytes(n if b == "n" else int(b, 16) for b in reversed(raw))))
    ok = made == base.replace("0001-", f"000{n}-", 1) and f"`{made[:9]}" in text
    bad += not ok; print(made, "ok" if ok else "NOT in PROTOCOL.md")
swift = here.parent.parent / "LowdriftKit/Sources/LowdriftDeviceApple/BluetoothTransport.swift"
app = re.findall(r'static let (\w+) = CBUUID\(string: "([0-9A-F-]{36})"\)', swift.read_text())
for (name, made), (want, n) in zip(app, [("service", 1), ("messages", 2), ("answers", 3), ("blocks", 4)], strict=True):
    ok = name == want and made.lower() == base.replace("0001-", f"000{n}-", 1)
    bad += not ok; print("app", name, "ok" if ok else "NOT as in PROTOCOL.md")
link = (here / "components/link/include/link.h").read_text()
n = 0; ops = {}
for item in re.search(r"enum \{ (OP_HELLO.*?)\}", link, re.S)[1].split(","):
    name, _, v = item.strip().partition(" = "); n = int(v, 0) if v else n + 1; ops[n] = name
listed = {int(x, 16) for x in re.findall(r"^\| ([0-9A-F]{2}) \|", text, re.M)}
if listed != set(ops): bad += 1; print("messages differ:", sorted(listed ^ set(ops)))
print(f"{len(ops)} messages, {bad} problems"); sys.exit(bool(bad) or len(ops) != 21)
