#!/bin/bash
# Builds the test driver and fork-map-test, installs the driver in the
# home folder's non-packaged drivers for the run, runs the test, and
# removes the driver again. Renga (the build VM) only.
# Usage: run.sh [--plain [fork|spawn]]
# Copyright 2026, Quasar contributors. MIT licence.
set -u
here="$(cd "$(dirname "$0")" && pwd)"
[ "$(uname -s)" = Haiku ] || { echo "Renga only" >&2; exit 2; }
work="$here/build.$(getarch 2>/dev/null || uname -m)"
mkdir -p "$work"
P=/boot/system/develop/headers/private
set -e
gcc -O2 -Wall -D_KERNEL_MODE -mno-red-zone -fPIC -ffreestanding \
	-I"$P/system" -I"$P/system/arch/x86_64" \
	-I/boot/system/develop/headers/os/drivers \
	-shared -nostdlib -o "$work/quasar_fork_map" "$here/fork_map.c" \
	/boot/system/develop/lib/_KERNEL_
gcc -O2 -Wall -I/boot/system/develop/headers/os/drivers \
	-o "$work/fork-map-test" "$here/fork-map-test.c"
set +e

drivers="$HOME/config/non-packaged/add-ons/kernel/drivers"
mkdir -p "$drivers/bin" "$drivers/dev/misc"
cp "$work/quasar_fork_map" "$drivers/bin/"
ln -sf ../../bin/quasar_fork_map "$drivers/dev/misc/quasar_fork_map"
# devfs publishes the node when it notices the new driver.
for i in 1 2 3 4 5 6 7 8 9 10; do
	ls /dev/misc >/dev/null 2>&1
	[ -e /dev/misc/quasar_fork_map ] && break
	sleep 1
done
# The shared mapping first, with fork() and with posix_spawn() plus a file
# action (OBS's way): the unshared mapping's exit can panic the kernel.
# --plain [fork|spawn] then runs one unshared case, last.
status=0
for how in fork spawn; do
	"$work/fork-map-test" shared $how
	s=$?
	echo "shared $how: exit $s"
	[ $s -ne 0 ] && status=$s
	sync
done
if [ "${1:-}" = --plain ]; then
	"$work/fork-map-test" plain "${2:-fork}"
	echo "plain ${2:-fork}: exit $?"
fi
rm -f "$drivers/dev/misc/quasar_fork_map" "$drivers/bin/quasar_fork_map"
exit $status
