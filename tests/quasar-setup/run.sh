#!/bin/sh
# Host tests of Quasar Setup's core (QuasarSetup/): the supported list,
# generated from NVIDIA's README, GPU detection from listdev output, and
# the leftover scan and the installer on fake folder trees, and the
# verification with a fake system.
#
#   tests/quasar-setup/run.sh
#
# Set SANITIZE to compiler flags (for instance
# "-fsanitize=address,undefined -fno-sanitize-recover=undefined").
set -e
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
out="$here/build.$(uname -m)"
mkdir -p "$out"

python3 "$repo/tools/gen-supported-gpus.py" \
	"$repo/open-gpu-kernel-modules/README.md" "$out/SupportedGpusData.h"

CXX="${CXX:-c++}"
$CXX -std=c++17 -Wall -Wextra -O1 -g ${SANITIZE:-} -I"$repo/QuasarSetup" -I"$out" \
	-o "$out/detect-test" "$here/detect-test.cpp" "$repo/QuasarSetup/GpuDetect.cpp"
"$out/detect-test" "$here/listdev-qemu.txt"
$CXX -std=c++17 -Wall -Wextra -O1 -g ${SANITIZE:-} -I"$repo/QuasarSetup" \
	-o "$out/scan-test" "$here/scan-test.cpp" "$repo/QuasarSetup/LeftoverScan.cpp"
"$out/scan-test"
$CXX -std=c++17 -Wall -Wextra -O1 -g ${SANITIZE:-} -I"$repo/QuasarSetup" \
	-o "$out/install-test" "$here/install-test.cpp" \
	"$repo/QuasarSetup/Installer.cpp" "$repo/QuasarSetup/LeftoverScan.cpp"
"$out/install-test"
$CXX -std=c++17 -Wall -Wextra -O1 -g ${SANITIZE:-} -I"$repo/QuasarSetup" -I"$out" \
	-o "$out/verify-test" "$here/verify-test.cpp" "$repo/QuasarSetup/Verifier.cpp" \
	"$repo/QuasarSetup/GpuDetect.cpp" "$repo/QuasarSetup/LeftoverScan.cpp"
"$out/verify-test"
