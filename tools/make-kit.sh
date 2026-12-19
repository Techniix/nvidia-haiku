#!/bin/bash
# Builds the Quasar hardware test kit (M-37): the packages, every test
# program prebuilt, and the scripts and README of packaging/kit, so the
# Renga machine under test needs no compiler and no source tree.
#
#   tools/make-kit.sh [--output DIR] [--version VERSION]
#
# Run on Renga (the build VM) after ./Build.sh. Makes
# DIR/quasar-kit-VERSION/ and DIR/quasar-kit-VERSION.tar.gz (DIR defaults to
# kit.<arch>). VERSION defaults to <date>-<git revision>; KIT_REVISION sets
# the revision where the tree has no .git (a synced copy).
#
# Kit layout:
#   README.txt install.sh test.sh uninstall.sh KIT-VERSION LICENSE.txt
#   packages/  quasar-*.hpkg, quasar_setup-*.hpkg
#   bin/       the GPU tests (tests/build.sh) and the probes renga-test.sh
#              runs (each name renga-test.sh passes to get_probe)
#   tools/     renga-test.sh
set -euo pipefail

outDir=""
version=""
while [ $# -gt 0 ]; do
	case "$1" in
		--output) outDir="$2"; shift 2 ;;
		--version) version="$2"; shift 2 ;;
		-h|--help) sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "unknown option: $1 (try --help)" >&2; exit 2 ;;
	esac
done

here="$(cd "$(dirname "$0")/.." && pwd)"
arch="$(getarch 2>/dev/null || uname -m)"
die() { echo "make-kit: $*" >&2; exit 1; }
[ "$(uname -s)" = Haiku ] || die "run this on Renga, after ./Build.sh"
inst="$here/install.$arch"
[ -d "$inst" ] || die "no $inst: run ./Build.sh first"

revision="${KIT_REVISION:-$(git -C "$here" rev-parse --short=10 HEAD 2>/dev/null || true)}"
[ -n "$revision" ] || die "no git revision: set KIT_REVISION"
version="${version:-$(date +%Y%m%d)-$revision}"
outDir="${outDir:-$here/kit.$arch}"
name="quasar-kit-$version"
kit="$outDir/$name"
rm -rf "$kit" "$outDir/$name.tar.gz"
mkdir -p "$kit/packages" "$kit/bin" "$kit/tools"

echo "== packages"
"$here/tools/make-package.sh" --output "$kit/packages"
"$here/tools/make-package.sh" --setup --output "$kit/packages"

echo "== GPU tests"
"$here/tests/build.sh"
for f in "$here/tests/build.$arch"/*; do
	[ -f "$f" ] && [ -x "$f" ] && cp "$f" "$kit/bin/"
done

echo "== probes"
nv="$here/open-gpu-kernel-modules"
b="$kit/bin"
vkLoader=-lvulkan
for f in /boot/system/lib/libvulkan.so.1; do [ -e "$f" ] && vkLoader=$f; done
c++ -I/boot/system/develop/headers/private -o "$b/video-accel-probe" \
	"$here/tests/video-accel/probe.cpp" -lmedia -lbe
c++ -std=c++17 -I"$here/nvrm_sdk" -I"$here/accelerant" -o "$b/ddc-probe" \
	"$here/tests/ddc-probe/ddc-probe.cpp" "$here/accelerant/NvDdc.cpp"
c++ -std=c++17 -I"$here/GraphicsPrefs" -I"$here/nvrm_sdk" \
	-I"$nv/src/common/sdk/nvidia/inc" -I"$nv/src/common/inc" \
	-I"$nv/src/common/unix/common/inc" -I"$nv/src/nvidia-modeset/interface" \
	-o "$b/display-report" "$here/tests/display-report/display-report.cpp" \
	"$here/GraphicsPrefs/DisplayInfo.cpp"
c++ -std=c++17 -o "$b/retrace-probe" "$here/tests/retrace-probe/retrace-probe.cpp" -lbe
# shellcheck disable=SC2046
PKG_CONFIG_PATH="$inst/lib/pkgconfig:$inst/develop/lib/pkgconfig" \
	c++ -std=c++17 -I"$here/GraphicsPrefs" -o "$b/gpu-report" \
	"$here/tests/gpu-report/gpu-report.cpp" "$here/GraphicsPrefs/GpuInfo.cpp" \
	$(PKG_CONFIG_PATH="$inst/lib/pkgconfig:$inst/develop/lib/pkgconfig" \
		pkg-config --cflags --libs nvrm-client-cpp)
c++ -std=c++17 -I"$here/nvidia_gsp/nvidia" -o "$b/drm-node-probe" \
	"$here/tests/drm-render-node/drm-node-probe.cpp" \
	"$here/nvidia_gsp/nvidia/DrmRenderNode.cpp"
c++ -std=c++17 -I"$here/mesa-nvk/include" -o "$b/renga-surface-test" \
	"$here/tests/renga-surface/renga-surface-test.cpp" -lbe "$vkLoader"
strip "$b"/* 2>/dev/null || true

# Every probe renga-test.sh asks for, and every test it runs from the
# tests' folder, must be in bin/.
missing=""
for p in $(grep -o 'get_probe [a-z0-9-]*' "$here/tools/renga-test.sh" | awk '{print $2}' | sort -u) \
		$(grep -o '"\$t/[a-z0-9-]*"' "$here/tools/renga-test.sh" | sed 's|"\$t/||; s|"||' | sort -u); do
	[ "$p" = name ] && continue
	[ -x "$b/$p" ] || missing="$missing $p"
done
[ -z "$missing" ] || die "not in bin/:$missing"
# Nothing in bin/ may need a library from the build tree.
for f in "$b"/*; do
	if objdump -p "$f" 2>/dev/null | grep -E "NEEDED|RPATH|RUNPATH" | grep -q "$here"; then
		die "$(basename "$f") refers to the build tree"
	fi
done

echo "== scripts"
cp "$here/tools/renga-test.sh" "$kit/tools/"
for f in install.sh test.sh uninstall.sh; do
	cp "$here/packaging/kit/$f" "$kit/"
done
sed "s/@KIT_VERSION@/$version/g" "$here/packaging/kit/README.txt" >"$kit/README.txt"
cp "$here/LICENSE" "$kit/LICENSE.txt"
chmod +x "$kit"/*.sh "$kit/tools/renga-test.sh" "$b"/*
{
	echo "$version"
	echo "quasar:      $revision"
	echo "mesa-nvk:    $(git -C "$here/mesa-nvk" rev-parse --short=10 HEAD 2>/dev/null || echo "${KIT_MESA_REVISION:-unknown}")"
	echo "packages:    $(cd "$kit/packages" && ls | tr '\n' ' ')"
	echo "built on:    $(uname -v) ($(date -u +%Y-%m-%dT%H:%MZ))"
	echo "for image:   2026.12.16-batch19-audio-preview"
} >"$kit/KIT-VERSION"

tar -C "$outDir" -czf "$outDir/$name.tar.gz" "$name"
echo
cat "$kit/KIT-VERSION"
echo "Kit: $kit"
echo "     $outDir/$name.tar.gz ($(du -h "$outDir/$name.tar.gz" | cut -f1))"
