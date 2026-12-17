#!/bin/sh
# Build and run the frame-time statistics host test against the mesa-nvk
# submodule's src/vulkan/wsi/wsi_common_frametimes.c (used as is).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
base="$(dirname "$(dirname "$here")")"
wsi="$base/mesa-nvk/src/vulkan/wsi"
work="$here/build.$(getarch 2>/dev/null || uname -m)"
mkdir -p "$work"
${CC:-cc} -std=c11 -g -Wall -Wextra ${SANITIZE:-} -DWSI_FRAMETIMES_NO_RUNTIME \
	-I"$wsi" -o "$work/frametimes-test" \
	"$here/frametimes-test.c" "$wsi/wsi_common_frametimes.c"
"$work/frametimes-test"
