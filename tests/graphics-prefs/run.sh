#!/bin/sh
# Build and run the host test of the Graphics preferences' settings file
# code (GraphicsPrefs/SettingsFile.cpp, used as is), of the GPU load
# averaging (GraphicsPrefs/GpuLoad.h), of the PCI Express link decoding
# (GraphicsPrefs/PcieLink.h), and of the Displays page's NVKMS
# queries (GraphicsPrefs/DisplayInfo.cpp, against a fake NVKMS; NV_SRC is
# the NVIDIA source tree, by default the open-gpu-kernel-modules submodule).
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
nv="${NV_SRC:-$base/open-gpu-kernel-modules}"
case "$nv" in /*) ;; *) nv="$base/$nv" ;; esac
${CXX:-c++} -std=c++17 -g -Wall -Wextra ${SANITIZE:-} \
	-I"$base/GraphicsPrefs" -I"$nv/src/common/sdk/nvidia/inc" \
	-I"$nv/src/common/inc" -I"$nv/src/common/unix/common/inc" \
	-I"$nv/src/nvidia-modeset/interface" -I"$base/nvrm_sdk" \
	-o "$work/display-info-test" "$here/display-info-test.cpp" \
	"$base/GraphicsPrefs/DisplayInfo.cpp"
"$work/display-info-test"
${CXX:-c++} -std=c++17 -g -Wall -Wextra ${SANITIZE:-} \
	-I"$base/GraphicsPrefs" -I"$nv/src/common/sdk/nvidia/inc" \
	-o "$work/pcie-link-test" "$here/pcie-link-test.cpp"
"$work/pcie-link-test"
