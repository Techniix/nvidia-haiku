#!/bin/sh
# Build and run the host test of the Graphics preferences' settings file
# code (GraphicsPrefs/SettingsFile.cpp, used as is) and of the GPU load
# averaging (GraphicsPrefs/GpuLoad.h).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
base="$(dirname "$(dirname "$here")")"
work="$here/build.$(getarch 2>/dev/null || uname -m)"
mkdir -p "$work"
${CXX:-c++} -std=c++17 -g -Wall -Wextra ${SANITIZE:-} \
	-I"$base/GraphicsPrefs" -o "$work/settings-file-test" \
	"$here/settings-file-test.cpp" "$base/GraphicsPrefs/SettingsFile.cpp"
"$work/settings-file-test"
${CXX:-c++} -std=c++17 -g -Wall -Wextra ${SANITIZE:-} \
	-I"$base/GraphicsPrefs" -o "$work/gpu-load-test" "$here/gpu-load-test.cpp"
"$work/gpu-load-test"
