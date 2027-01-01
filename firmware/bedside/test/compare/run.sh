#!/bin/sh
# Needs Swift, a C compiler and numpy. Renders ten sounds at four settings each,
# and live changes, with the app's engine and the firmware's; then compares them.
set -e
here=$(cd "$(dirname "$0")" && pwd); kit="$here/../../../../LowdriftKit"; work=${1:-$(mktemp -d)}
mkdir -p "$work/app" "$work/firmware" "$work/kit/Sources/Compare"
cp -R "$kit/Package.swift" "$work/kit/"; cp -R "$kit/Sources/." "$work/kit/Sources/"; cp "$here/main.swift" "$work/kit/Sources/Compare/"
echo 'package.targets.removeAll { $0.type == .test }
package.targets.append(.executableTarget(name: "Compare", dependencies: ["LowdriftDSP", "LowdriftCore"]))' >> "$work/kit/Package.swift"
swift run --package-path "$work/kit" -c release Compare "$work/app"
${CC:-cc} -std=gnu11 -O2 -ffp-contract=off -I"$here/../../components/sound/include" "$here/render.c" "$here/../../components/sound/renderer.c" -lm -o "$work/render"
"$work/render" "$work/firmware"
python3 "$here/compare.py" "$work/app" "$work/firmware"
