#!/bin/sh
# Mesa's Renga GpuSurface swapchain end to end (renga-surface-test.cpp), on
# Renga only: it needs a window and app_server's GpuSurface (GPU item step
# 3a). Exit 0 pass, 1 fail, 2 no GpuSurface on this system, 3 no (matching)
# Vulkan device.
#
#   tests/renga-surface/run.sh [device name part]   e.g. llvmpipe, NVK
set -e
if [ "$(uname -s)" != Haiku ]; then
	echo "renga-surface: Renga only (a window and app_server's GpuSurface)" >&2
	exit 2
fi
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
out="$here/build.$(uname -m)"
mkdir -p "$out"
vkLib="-lvulkan"
if [ ! -e /boot/system/develop/lib/libvulkan.so ]; then
	for f in /boot/system/lib/libvulkan.so.1 \
			/boot/home/config/non-packaged/lib/libvulkan.so.1; do
		if [ -e "$f" ]; then vkLib="$f"; break; fi
	done
fi
${CXX:-c++} -std=c++17 -O1 -g -Wall -Wextra -Wno-missing-field-initializers \
	-I"${VULKAN_HEADERS:-$repo/mesa-nvk/include}" \
	-o "$out/renga-surface-test" "$here/renga-surface-test.cpp" -lbe $vkLib
set +e
"$out/renga-surface-test" "$@"
