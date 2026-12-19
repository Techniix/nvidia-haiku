#!/bin/sh
# Build the regression tests in tests/ into tests/build.<arch>/.
#
#   tests/build.sh          build both tests
#   tests/build.sh run      build, then run both (exit status 0 only if all pass)
#
# vk-binary-wait-reuse needs the Vulkan headers and loader. The headers come
# from the mesa-nvk submodule (VULKAN_HEADERS overrides), the ones NVK is
# built with; the loader is the vulkan_loader package. egl-surfaceless-threads
# needs EGL headers, from the same mesa-nvk include directory, and libEGL, from
# Renga's libglvnd package (OpenGL on NVK is Renga's Zink, R-20).
set -e

testsDir="$(cd "$(dirname "$0")" && pwd)"
baseDir="$(dirname "$testsDir")"
arch="$(getarch 2>/dev/null || uname -m)"
out="$testsDir/build.$arch"
mkdir -p "$out"

CC="${CC:-cc}"
CFLAGS="${CFLAGS:--O2 -g -Wall}"

# Haiku has pthreads in libroot; elsewhere link libpthread.
threadLib="-lpthread"
[ "$(uname -s)" = Haiku ] && threadLib=""

vkInclude="${VULKAN_HEADERS:-$baseDir/mesa-nvk/include}"

# Renga's vulkan_loader package installs only the runtime library
# (lib/libvulkan.so.1), without the unversioned libvulkan.so development
# link that -lvulkan looks for. Link the runtime library by path when the
# development link is missing; its soname is libvulkan.so.1 either way.
vkLib="-lvulkan"
if [ "$(uname -s)" = Haiku ] && [ ! -e /boot/system/develop/lib/libvulkan.so ]; then
	for f in /boot/system/lib/libvulkan.so.1 \
			/boot/home/config/non-packaged/lib/libvulkan.so.1; do
		if [ -e "$f" ]; then vkLib="$f"; break; fi
	done
fi

# libglvnd's libEGL.so.1, by path when the development link is missing, as
# for the Vulkan loader above.
eglLib="-lEGL"
if [ "$(uname -s)" = Haiku ] && [ ! -e /boot/system/develop/lib/libEGL.so ]; then
	for f in /boot/system/lib/libEGL.so.1; do
		if [ -e "$f" ]; then eglLib="$f"; break; fi
	done
fi

echo "Building vk-binary-wait-reuse"
# shellcheck disable=SC2086
$CC $CFLAGS -I"$vkInclude" -o "$out/vk-binary-wait-reuse" \
	"$testsDir/vk-binary-wait-reuse.c" $vkLib $threadLib

echo "Building vk-sync-fd"
# shellcheck disable=SC2086
$CC $CFLAGS -I"$vkInclude" -o "$out/vk-sync-fd" "$testsDir/vk-sync-fd.c" $vkLib

echo "Building vk-map-placed"
# shellcheck disable=SC2086
$CC $CFLAGS -I"$vkInclude" -o "$out/vk-map-placed" "$testsDir/vk-map-placed.c" $vkLib

echo "Building vk-external-share"
# shellcheck disable=SC2086
$CC $CFLAGS -I"$vkInclude" -o "$out/vk-external-share" "$testsDir/vk-external-share.c" $vkLib
echo "Building vk-process-phases"
$CC $CFLAGS -I"$vkInclude" -o "$out/vk-process-phases" "$testsDir/vk-process-phases.c" $vkLib

# vk-wayland-present needs a Wayland client library (Renga's
# libwayland-client-renga, through its pkg-config file), wayland-scanner and
# xdg-shell.xml from wayland-protocols. Without them it is skipped.
wlPkgPath="/boot/system/data/renga_wayland/pkgconfig"
xdgShell=""
for f in "$(PKG_CONFIG_PATH="$wlPkgPath:$PKG_CONFIG_PATH" pkg-config \
		--variable=pkgdatadir wayland-protocols 2>/dev/null)/stable/xdg-shell/xdg-shell.xml" \
		/boot/system/data/wayland-protocols/stable/xdg-shell/xdg-shell.xml \
		/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml; do
	if [ -f "$f" ]; then xdgShell="$f"; break; fi
done
wlFlags="$(PKG_CONFIG_PATH="$wlPkgPath:$PKG_CONFIG_PATH" \
	pkg-config --cflags --libs wayland-client 2>/dev/null)" || wlFlags=""
if [ -n "$xdgShell" ] && [ -n "$wlFlags" ] \
		&& command -v wayland-scanner >/dev/null 2>&1; then
	echo "Building vk-wayland-present"
	wayland-scanner client-header "$xdgShell" \
		"$out/xdg-shell-client-protocol.h"
	wayland-scanner private-code "$xdgShell" "$out/xdg-shell-protocol.c"
	# shellcheck disable=SC2086
	$CC $CFLAGS -I"$vkInclude" -I"$out" -o "$out/vk-wayland-present" \
		"$testsDir/vk-wayland-present.c" "$out/xdg-shell-protocol.c" \
		$wlFlags $vkLib
else
	echo "Skipping vk-wayland-present: needs wayland-scanner, xdg-shell.xml" \
		"and wayland-client"
fi

echo "Building egl-surfaceless-threads"
# shellcheck disable=SC2086
$CC $CFLAGS -I"$vkInclude" -o "$out/egl-surfaceless-threads" \
	"$testsDir/egl-surfaceless-threads.c" $eglLib $threadLib

echo "Building futex-basic"
# Renga's futex() is in libroot (R-3, image 2026.12.14-batch18); on Linux the
# test calls the system call, so it can be checked there too.
# shellcheck disable=SC2086
$CC $CFLAGS -o "$out/futex-basic" "$testsDir/futex-basic.c" $threadLib

echo "Built into $out"

[ "$1" = run ] || exit 0

status=0
run() {
	echo
	echo "== $*"
	if "$@"; then :; else
		echo "== FAILED (exit $?): $*"
		status=1
	fi
}
run "$out/futex-basic"
run "$out/vk-binary-wait-reuse"
run "$out/vk-binary-wait-reuse" --no-thread
run "$out/vk-sync-fd"
run "$out/vk-map-placed"
run "$out/vk-external-share"
[ -x "$out/vk-wayland-present" ] && run "$out/vk-wayland-present"
run "$out/egl-surfaceless-threads" --seconds 60
run "$out/egl-surfaceless-threads" --seconds 20 --fps 30
run "$out/egl-surfaceless-threads" --seconds 20 --pbuffer
echo
if [ $status -eq 0 ]; then echo "All tests passed."; else echo "Some tests FAILED."; fi
exit $status
