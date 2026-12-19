#!/bin/sh
# Host test of the render node's own DRM requests
# (nvidia_gsp/nvidia/DrmRenderNode.cpp).
#
#   tests/drm-render-node/run.sh
#
# Set SANITIZE to compiler flags (for instance
# "-fsanitize=address,undefined -fno-sanitize-recover=undefined").
set -e
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
out="$here/build.$(uname -m)"
mkdir -p "$out"
CXX="${CXX:-c++}"
$CXX -std=c++17 -Wall -Wextra -O1 -g ${SANITIZE:-} -I"$repo/nvidia_gsp/nvidia" \
	-o "$out/drm-render-node-test" "$here/drm-render-node-test.cpp" \
	"$repo/nvidia_gsp/nvidia/DrmRenderNode.cpp"
"$out/drm-render-node-test"

# On Renga, also build the probe for the hardware run (drm-node-probe.cpp):
# it needs the GPU's render node, so it is built here and run by hand.
if [ "$(uname)" = Haiku ]; then
	$CXX -std=c++17 -Wall -Wextra -O1 -I"$repo/nvidia_gsp/nvidia" \
		-o "$out/drm-node-probe" "$here/drm-node-probe.cpp" \
		"$repo/nvidia_gsp/nvidia/DrmRenderNode.cpp"
	echo "drm-render-node: built $out/drm-node-probe"
fi
