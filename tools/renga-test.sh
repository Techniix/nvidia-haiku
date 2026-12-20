#!/bin/bash
# One script for a test session on the Renga machine with the RTX 5070.
#
#   tools/renga-test.sh setup
#       Once, on a fresh Renga install: build tools, LLVM and the libraries
#       NVK and Zink build against (tools/renga-setup.sh).
#
#   tools/renga-test.sh build [--revision N]
#       Update the submodules, build everything, make the quasar package and
#       install it. Turns on the driver's verbose log for the test session.
#       Reboot afterwards.
#
#   tools/renga-test.sh run [--obs /path/to/obs/bin] [--skip-tests] [--video]
#                           [--only <step>]... [--risky] [--soak <minutes>]
#       After the reboot: collect system state, run the GPU tests and the OBS
#       reproduction. The report goes on the Desktop:
#       quasar-report-<date>.txt (the summary, versions and the output of
#       what failed; this one file is what to send back) and
#       quasar-report-<date>.tar.gz (every log, if asked for).
#       --video also decodes a short H.264 clip on the GPU (NVK's
#       experimental Vulkan Video, NVK_EXPERIMENTAL=video) with FFmpeg. Kept
#       separate because a GPU decoder fault can hang the machine; run it
#       last, after the rest of the session is in the report.
#       --only <step> runs only that step (and its variants, <step>.*);
#       repeat it for more. Steps named in ~/config/settings/quasar-kit-skip
#       (one per line, # comments) are skipped. --risky also runs the steps
#       that have hung or frozen the machine (vk-process-phases,
#       vk-external-share, vk-wayland-present), last, after the report.
#       --soak <minutes> renders through Zink on NVK for that long, after
#       the other tests, with the GPU's state written to soak.txt every
#       10 s (time, uptime, performance state, loads, video memory, PCI
#       Express link), synced: after a reset, its last line says how long
#       the machine ran and in what state (M-42).
#       Every step writes "started <step>" to progress.txt first, and the
#       kernel log is mirrored into the report as the run goes, with a
#       sync every 2 s: a reset at the 2026-12-19 run cost a whole report.
#
#   tools/renga-test.sh collect
#       Only collect logs and state (after a freeze and reboot, for example).
#
# Nothing here changes the system outside the package install, except the
# driver settings file ~/config/settings/kernel/drivers/nvidia_gsp, which the
# build step creates if it does not exist.
#
# Every step is bounded by a timeout, and a step that fails or hangs is
# recorded and skipped, so one bad step does not cost the session.

set -u

here="$(cd "$(dirname "$0")" && pwd)"
base="$(dirname "$here")"
cmd="${1:-}"
[ $# -gt 0 ] && shift

stamp="$(date +%Y%m%d-%H%M%S)"
report="${QUASAR_REPORT_DIR:-$HOME/quasar-report-$stamp}"
desktop="$(finddir B_DESKTOP_DIRECTORY 2>/dev/null || echo "$HOME/Desktop")"

# The hardware test kit (tools/make-kit.sh, M-37): this script runs from the
# kit, with the packages installed and every test program prebuilt in
# bin/, so the Renga machine needs no compiler and no source tree.
kitVersion=""
kitBin=""
if [ -f "$base/KIT-VERSION" ]; then
	kitVersion="$(head -1 "$base/KIT-VERSION")"
	kitBin="$base/bin"
fi
settingsFile="$HOME/config/settings/kernel/drivers/nvidia_gsp"
skipFile="$HOME/config/settings/quasar-kit-skip"
onlySteps=""
mirrorPids=""

say() { echo "==> $*"; }

have() { command -v "$1" >/dev/null 2>&1; }

# kill_named <signal> <program name>: Haiku has no pkill by default. Its ps
# prints the team's command line first and "Id #Threads Gid Uid" last.
kill_named() {
	local sig=$1 name=$2
	if have pkill; then
		pkill "-$sig" -x "$name" 2>/dev/null
		return
	fi
	ps 2>/dev/null | awk -v n="$name" \
		'$1 ~ ("(^|/)" n "$") && NF >= 5 { print $(NF - 3) }' |
		while read -r id; do kill "-$sig" "$id" 2>/dev/null; done
}

# with_timeout <seconds> <output file> <command...>
# Runs the command with stdout and stderr in the file. Returns its exit
# status, or 124 after killing it on a timeout.
with_timeout() {
	local limit=$1 out=$2
	shift 2
	# Job control gives the background command its own process group, so a
	# timeout can kill the whole group: a test script and the binary it runs.
	set -m
	( "$@" >"$out" 2>&1 ) &
	local pid=$! waited=0
	set +m
	while kill -0 "$pid" 2>/dev/null; do
		if [ "$waited" -ge "$limit" ]; then
			echo "[renga-test] timed out after ${limit}s: $*" >>"$out"
			kill -TERM -- "-$pid" 2>/dev/null || kill "$pid" 2>/dev/null
			sleep 2
			kill -KILL -- "-$pid" 2>/dev/null || kill -9 "$pid" 2>/dev/null
			wait "$pid" 2>/dev/null
			return 124
		fi
		sleep 1
		waited=$((waited + 1))
	done
	wait "$pid"
}

# step <name> <seconds> <command...>: run, record the result in summary.txt.
# With SKIP_STATUS=<n> set for the call, exit status n is the program's
# "nothing to check here" (a probe without a display): SKIPPED, not FAIL.
# With STATUS3_NOTE=<text>, a FAIL(3) line says what the program's exit 3
# means (a feature the driver did not offer), so the summary reads alone.
step() {
	local name=$1 limit=$2 skip=${SKIP_STATUS:-} note3=${STATUS3_NOTE:-}
	shift 2
	local why
	if why="$(step_unwanted "$name")"; then
		[ -n "$why" ] && echo "SKIPPED  $name ($why)" >>"$report/summary.txt"
		return 0
	fi
	say "$name"
	# On disk before the step starts: after a reset, the last "started"
	# line names the step that was running.
	echo "started  $name $(date +%H:%M:%S)" >>"$report/progress.txt"
	sync
	with_timeout "$limit" "$report/$name.txt" "$@"
	local status=$?
	echo "ended    $name $(date +%H:%M:%S) (exit $status)" >>"$report/progress.txt"
	sync
	if [ -n "$skip" ] && [ "$status" = "$skip" ]; then
		echo "SKIPPED  $name (exit $status: nothing to check; see $name.txt)" >>"$report/summary.txt"
		return 0
	fi
	case $status in
		0)   echo "PASS     $name" >>"$report/summary.txt" ;;
		124) echo "TIMEOUT  $name (${limit}s)" >>"$report/summary.txt" ;;
		3)   echo "FAIL(3) $name${note3:+ ($note3)}" >>"$report/summary.txt" ;;
		*)   echo "FAIL($status) $name" >>"$report/summary.txt" ;;
	esac
	return $status
}

# step_unwanted <name>: true when the step is not to run this time. Prints
# why for the summary, or nothing for a step left out by --only. A name
# matches itself and its variants (vk-binary-wait-reuse matches
# vk-binary-wait-reuse.immediate).
step_matches() {
	[ "$1" = "$2" ] || [ "${1#"$2".}" != "$1" ]
}
step_unwanted() {
	local name=$1 o line
	if [ -n "$onlySteps" ]; then
		local wanted=0
		for o in $onlySteps; do
			step_matches "$name" "$o" && wanted=1
		done
		[ $wanted = 0 ] && return 0
	fi
	if [ -f "$skipFile" ]; then
		while read -r line || [ -n "$line" ]; do
			line="${line%%#*}"
			line="${line//[[:space:]]/}"
			[ -n "$line" ] || continue
			if step_matches "$name" "$line"; then
				echo "in the skip list $skipFile"
				return 0
			fi
		done <"$skipFile"
	fi
	return 1
}

# The kernel log, mirrored into the report while the run goes on, and a
# sync every 2 s, so a reset keeps what happened up to it.
start_mirror() {
	if [ -f /var/log/syslog ]; then
		tail -n 0 -F /var/log/syslog >>"$report/kernel-live.txt" 2>/dev/null &
		mirrorPids="$!"
	fi
	( while sleep 2; do sync; done ) &
	mirrorPids="$mirrorPids $!"
	trap stop_mirror EXIT
}
stop_mirror() {
	[ -n "$mirrorPids" ] && kill $mirrorPids 2>/dev/null
	mirrorPids=""
	sync
}

# capture <name> <command...>: record output, never counted as a test.
capture() {
	local name=$1
	shift
	with_timeout 60 "$report/$name.txt" "$@" || true
}

collect_state() {
	say "Collecting system state into $report"
	mkdir -p "$report"
	{
		echo "date: $(date)"
		if [ -n "$kitVersion" ]; then
			echo "test kit:    $kitVersion"
			sed -n '2,$p' "$base/KIT-VERSION"
		else
			echo "quasar tree: $(git -C "$base" rev-parse HEAD 2>/dev/null) ($(git -C "$base" rev-parse --abbrev-ref HEAD 2>/dev/null))"
			echo "mesa-nvk:    $(git -C "$base/mesa-nvk" rev-parse HEAD 2>/dev/null)"
			echo "nvidia tree: $(git -C "$base/open-gpu-kernel-modules" rev-parse HEAD 2>/dev/null)"
		fi
		echo "zink:        Renga's mesa package (see packages.txt)"
		echo "settings file ($settingsFile):"
		cat "$settingsFile" 2>/dev/null || echo "  (none)"
	} >"$report/versions.txt"

	capture uname uname -a
	capture sysinfo sysinfo
	capture listdev listdev
	capture packages sh -c 'pkgman search -i -a 2>/dev/null | grep -iE "quasar|nebula|mesa|vulkan|glvnd|llvm|libclc"'
	capture images-nouveau sh -c 'listimage 2>/dev/null | grep -iE "nouveau|nvidia|zink|VideoStreams|libvulkan|libEGL"'
	capture vulkan-layers sh -c 'ls -l /boot/system/add-ons/vulkan/implicit_layer.d /boot/home/config/add-ons/vulkan/implicit_layer.d /boot/system/non-packaged/add-ons/vulkan/implicit_layer.d /boot/home/config/non-packaged/add-ons/vulkan/implicit_layer.d 2>&1'
	capture vulkan-env sh -c 'env | grep -iE "^(VK_|MESA_|NVK_|ZINK_|GALLIUM_|LIBGL|EGL_)"; echo "--- icd.d"; ls -l /boot/system/add-ons/vulkan/icd.d /boot/home/config/add-ons/vulkan/icd.d /boot/system/non-packaged/add-ons/vulkan/icd.d /boot/home/config/non-packaged/add-ons/vulkan/icd.d 2>&1'

	# Driver lines from this boot and the previous one. grep -a: the syslog can
	# contain binary bytes.
	for f in /var/log/syslog /var/log/syslog.1 /var/log/previous_syslog; do
		[ -f "$f" ] || continue
		grep -a -iE "nvidia|NVRM|nvkms|Xid|accelerant|app_server.*(mode|screen)|KERN: (PANIC|vm_page_fault)" "$f" \
			| tail -n 4000 >"$report/$(basename "$f").driver.txt" 2>/dev/null
	done
	[ -f /var/log/syslog ] && tail -c 400000 /var/log/syslog >"$report/syslog.tail.txt" 2>/dev/null

	# Renga crash reports (kernel and application), newest twenty.
	if [ -d /boot/system/var/log/crash ]; then
		mkdir -p "$report/crash"
		ls -t /boot/system/var/log/crash 2>/dev/null | head -20 | while read -r f; do
			cp "/boot/system/var/log/crash/$f" "$report/crash/" 2>/dev/null
		done
	fi

	if have vulkaninfo; then
		with_timeout 60 "$report/vulkaninfo.txt" vulkaninfo || true
		with_timeout 60 "$report/vulkaninfo-summary.txt" vulkaninfo --summary || true
	else
		echo "vulkaninfo is not installed (pkgman install vulkan_tools)" >"$report/vulkaninfo.txt"
	fi
	# Quasar's own check (quasar package, since 2026-12-20): the Vulkan
	# devices and whether NVK drives the NVIDIA GPU, with or without
	# vulkaninfo (R-29).
	if have quasar-vk-check; then
		with_timeout 30 "$report/vk-check.txt" quasar-vk-check || true
	fi
}

# The one file to send back: versions, the summary, the output of every
# step that did not pass (its last lines) and the key reports.
write_report_text() {
	local out=$1 f name printed=" "
	{
		echo "Quasar hardware test report"
		echo "==========================="
		echo
		cat "$report/versions.txt" 2>/dev/null
		echo
		echo "--- summary"
		cat "$report/summary.txt" 2>/dev/null || echo "(no steps ran)"
		grep -h "^frametimes:" "$report/frametimes.txt" 2>/dev/null | head -20
		while read -r line; do
			case "$line" in
				FAIL*|TIMEOUT*) ;;
				*) continue ;;
			esac
			name="$(echo "$line" | awk '{print $2}')"
			f="$report/$name.txt"
			[ -f "$f" ] || continue
			case "$printed" in *" $name "*) continue ;; esac
			printed="$printed$name "
			echo
			echo "--- $name (last 60 lines of $name.txt)"
			tail -n 60 "$f"
		done <"$report/summary.txt" 2>/dev/null
		for name in quasar-setup-verify vulkaninfo-summary gpu-report \
				display-report drm-node-probe uname listdev; do
			f="$report/$name.txt"
			[ -f "$f" ] || continue
			case "$printed" in *" $name "*) continue ;; esac
			echo
			echo "--- $name"
			head -n 150 "$f"
		done
		for f in "$report/after/syslog.driver.txt" "$report/syslog.driver.txt"; do
			[ -f "$f" ] || continue
			echo
			echo "--- driver errors in the syslog ($(basename "$(dirname "$f")")/$(basename "$f"); [!], Xid, PANIC)"
			grep -a -E "\[!\]|Xid|PANIC|vm_page_fault" "$f" | tail -n 80
			break
		done
	} >"$out" 2>&1
}

pack_report() {
	# Every QUASAR_FRAMETIMES summary in one place, with the step it came
	# from (the zero-copy before/after numbers).
	grep -H "^frametimes:" "$report"/*.txt 2>/dev/null \
		| sed "s|^$report/||" >"$report/frametimes.txt" || true
	mkdir -p "$desktop" 2>/dev/null
	local name text logs
	name="$(basename "$report")"
	text="$desktop/$name.txt"
	logs="$desktop/$name.tar.gz"
	say "Writing $text and $logs"
	write_report_text "$text"
	tar -C "$(dirname "$report")" -czf "$logs" "$name"
	sync
	echo
	[ -f "$report/summary.txt" ] && cat "$report/summary.txt"
	echo
	echo "The report is on the Desktop: $name.txt (send this one),"
	echo "and every log in $name.tar.gz."
}

# After a freeze: the newest earlier run's folder (its progress, summary
# and mirrored kernel log, all synced as it went) goes into this report,
# with the step that was running when it stopped.
collect_previous_run() {
	local d prev=""
	for d in "$HOME"/quasar-report-*/; do
		d="${d%/}"
		[ "$d" = "$report" ] && continue
		[ -f "$d/progress.txt" ] && prev="$d"
	done
	[ -n "$prev" ] || return 0
	mkdir -p "$report/previous-run"
	cp "$prev"/progress.txt "$prev"/summary.txt "$prev"/kernel-live.txt \
		"$report/previous-run/" 2>/dev/null
	local last
	last="$(awk '$1 == "started" { s[$2] = 1; order[++n] = $2 }
		$1 == "ended" { delete s[$2] }
		END { for (i = n; i > 0; i--) if (order[i] in s) { print order[i]; exit } }' \
		"$prev/progress.txt")"
	if [ -n "$last" ]; then
		echo "NOTE     the previous run ($(basename "$prev")) stopped during $last" >>"$report/summary.txt"
		cp "$prev/$last.txt" "$report/previous-run/" 2>/dev/null
	else
		echo "NOTE     the previous run ($(basename "$prev")) ended every step it started" >>"$report/summary.txt"
	fi
}

do_build() {
	local revision=""
	while [ $# -gt 0 ]; do
		case "$1" in
			--revision) revision="$2"; shift 2 ;;
			*) echo "unknown option: $1" >&2; exit 2 ;;
		esac
	done
	mkdir -p "$report"
	cd "$base" || exit 1

	if ! "$here/renga-setup.sh" --check >"$report/setup-check.txt" 2>&1; then
		cat "$report/setup-check.txt"
		echo
		echo "Missing build prerequisites. Run: tools/renga-test.sh setup"
		exit 1
	fi

	say "Updating submodules"
	if ! "$here/submodules.sh" update >"$report/build-submodules.txt" 2>&1; then
		echo "Submodule update failed; see $report/build-submodules.txt" >&2
		pack_report
		exit 1
	fi

	if [ ! -e "$settingsFile" ]; then
		say "Creating $settingsFile (verbose log for the test session)"
		mkdir -p "$(dirname "$settingsFile")"
		printf '# Quasar driver settings. See nvidia_gsp/nvidia/os-haiku-misc.cpp.\n# Remove "verbose true" for a quiet syslog.\nverbose true\n' >"$settingsFile"
	fi

	say "Building (this takes a while); log: $report/build.log"
	if ! ./Build.sh >"$report/build.log" 2>&1; then
		echo "BUILD FAILED" | tee -a "$report/summary.txt"
		grep -n -m3 -B2 -A40 -E "^FAILED|error:" "$report/build.log" >"$report/build-first-errors.txt" 2>/dev/null
		collect_state
		pack_report
		exit 1
	fi
	echo "PASS     build" >>"$report/summary.txt"

	say "Host tests (no GPU needed)"
	step host-sync-pool 300 "$base/tests/sync-pool/run.sh"
	step host-chan-report 300 "$base/tests/chan-report/run.sh"
	step host-renga-wsi-layer 300 "$base/tests/renga-wsi-layer/run.sh"
	step host-accelerant-cursor 300 "$base/tests/accelerant-cursor/run.sh"
	step host-frametimes 300 "$base/tests/frametimes/run.sh"
	step host-graphics-prefs 300 "$base/tests/graphics-prefs/run.sh"
	step host-quasar-setup 300 "$base/tests/quasar-setup/run.sh"
	step host-drm-render-node 300 "$base/tests/drm-render-node/run.sh"
	step host-vblank-sequence 300 "$base/tests/vblank-sequence/run.sh"

	say "Making the package"
	local pkgArgs=()
	[ -n "$revision" ] && pkgArgs=(--revision "$revision")
	if ! tools/make-package.sh "${pkgArgs[@]}" >"$report/make-package.txt" 2>&1; then
		echo "FAIL     make-package" >>"$report/summary.txt"
		collect_state
		pack_report
		exit 1
	fi
	grep -i "mesa" "$report/make-package.txt"

	say "Installing the package"
	if ! tools/install-package.sh 2>&1 | tee "$report/install-package.txt"; then
		echo "FAIL     install-package" >>"$report/summary.txt"
		collect_state
		pack_report
		exit 1
	fi
	echo "PASS     package installed" >>"$report/summary.txt"
	collect_state
	pack_report
	echo
	echo "Now reboot, then run: tools/renga-test.sh run"
	echo "If Renga does not reach the desktop: hold Space at boot, choose"
	echo "\"Disable user add-ons\", then run tools/uninstall-package.sh --restore-previous"
	echo "(or --restore-nebula if no quasar was installed before)."
}

# Run one configuration of a test binary. Each run gets the stall reports
# (they are unconditional) and the debug notices.
probe_matrix() {
	local name=$1 limit=$2
	shift 2
	RENGA_WSI_DEBUG=1 NVK_NVRM_DEBUG=1 step "$name" "$limit" "$@"
	local status=$?
	[ $status -eq 0 ] && return 0
	# The default run failed or hung. The same test under settings that
	# each remove one suspect tells them apart in a single session:
	#   submit thread off  - the Vulkan runtime's threaded submit mode
	#   flushsync          - Zink's flush thread
	#   no threaded GL     - Gallium's threaded context
	NVK_NVRM_DEBUG=1 MESA_VK_ENABLE_SUBMIT_THREAD=0 step "$name.no-submit-thread" "$limit" "$@"
	NVK_NVRM_DEBUG=1 ZINK_DEBUG=flushsync step "$name.zink-flushsync" "$limit" "$@"
	NVK_NVRM_DEBUG=1 GALLIUM_THREAD=0 step "$name.no-gallium-thread" "$limit" "$@"
	#   no shader cache    - the disk cache and Zink's cache queues (the
	#                        first Renga run crashed in eglTerminate, in
	#                        util_queue_finish on one of those queues)
	NVK_NVRM_DEBUG=1 MESA_SHADER_CACHE_DISABLE=true \
		step "$name.no-shader-cache" "$limit" "$@"
	return $status
}

# OBS's probe (renga branch of OBS-Studio_HaikuOS) follows libobs' real
# per-frame call order for the Screen Capture case and has switches that each
# remove one part of it. The default run reproduces the hang if it is there;
# when it fails, each switch is tried alone, and the ones that make it pass
# name the part of OBS's load that triggers the driver bug. --stall 5 makes a
# stuck step print "STALL:" with the GL call it is in, and exit 5.
obs_probe_matrix() {
	local dir=$1 probe="./obs-haiku-gl-probe"
	local common=(--verbose --stall 5 --timeout 60)
	( cd "$dir" && NVK_NVRM_DEBUG=1 step obs-gl-probe 120 "$probe" "${common[@]}" )
	local status=$?
	[ $status -eq 0 ] && return 0
	# The 2026-11-20 run: the probe's eglInitialize failed (EGL_NOT_INITIALIZED)
	# before NVK was even loaded, while OBS itself, in the same directory,
	# initialised EGL on Zink/NVK. Record which libEGL the probe links and
	# which ones the loader can find, and run it once with Mesa's and
	# libglvnd's EGL logging.
	{
		echo "--- NEEDED of obs-haiku-gl-probe"
		objdump -p "$dir/obs-haiku-gl-probe" 2>&1 | grep -E "NEEDED|RPATH|RUNPATH"
		echo "--- LIBRARY_PATH=$LIBRARY_PATH"
		echo "--- libEGL files"
		ls -l /boot/home/config/non-packaged/lib/libEGL* /boot/home/config/lib/libEGL* \
			/boot/system/non-packaged/lib/libEGL* /boot/system/lib/libEGL* \
			"$dir"/lib/libEGL* 2>&1
		echo "--- EGL vendor files"
		ls -l /boot/home/config/add-ons/opengl/egl_vendor.d \
			/boot/system/data/glvnd/egl_vendor.d /boot/home/config/data/glvnd/egl_vendor.d 2>&1
	} >"$report/obs-gl-probe-linkage.txt"
	( cd "$dir" && NVK_NVRM_DEBUG=1 EGL_LOG_LEVEL=debug __EGL_VENDOR_LIBRARY_DEBUG=1 \
		LIBGL_DEBUG=verbose MESA_DEBUG=1 \
		capture obs-gl-probe-egl-debug "$probe" "${common[@]}" )
	local opt
	for opt in --no-stage --no-stream --no-second-display --no-handoff \
			--fences "--fps 0"; do
		local name="obs-gl-probe${opt// /}"
		# shellcheck disable=SC2086
		( cd "$dir" && NVK_NVRM_DEBUG=1 step "$name" 120 "$probe" "${common[@]}" $opt )
	done
	# And the driver-side suspects, on the default load.
	( cd "$dir" && NVK_NVRM_DEBUG=1 MESA_VK_ENABLE_SUBMIT_THREAD=0 \
		step obs-gl-probe.no-submit-thread 120 "$probe" "${common[@]}" )
	( cd "$dir" && NVK_NVRM_DEBUG=1 ZINK_DEBUG=flushsync \
		step obs-gl-probe.zink-flushsync 120 "$probe" "${common[@]}" )
	( cd "$dir" && NVK_NVRM_DEBUG=1 GALLIUM_THREAD=0 \
		step obs-gl-probe.no-gallium-thread 120 "$probe" "${common[@]}" )
	return $status
}

# get_probe <binary name> <compile command...>: sets probeBin to a test
# program to run. From a kit, its prebuilt bin/<name>; otherwise compiled
# now, with @OUT@ in the command standing for the output file. Returns 1,
# with the reason in summary.txt, when there is none.
probeBin=""
probeBuilt=0
get_probe() {
	local name=$1 a args=()
	shift
	probeBin=""
	probeBuilt=0
	if [ -n "$kitBin" ]; then
		if [ -x "$kitBin/$name" ]; then
			probeBin="$kitBin/$name"
			return 0
		fi
		echo "FAIL     $name (not in the test kit's bin/)" >>"$report/summary.txt"
		return 1
	fi
	if ! have c++; then
		echo "SKIPPED  $name (no compiler)" >>"$report/summary.txt"
		return 1
	fi
	for a in "$@"; do args+=("${a//@OUT@/$report/$name}"); done
	if "${args[@]}" >"$report/$name-build.txt" 2>&1; then
		probeBin="$report/$name"
		probeBuilt=1
		return 0
	fi
	echo "FAIL     $name (build; see $name-build.txt)" >>"$report/summary.txt"
	return 1
}

# Removes a probe compiled for this run (never a kit's).
drop_probe() {
	[ "$probeBuilt" = 1 ] && rm -f "$probeBin"
	return 0
}

# Tests that froze the machine on the RTX 5070, run after the report is
# written. Their output also goes to the terminal as it comes, so a freeze
# leaves the last lines on the screen (the file may not reach the disk).
run_last_risky() {
	local t=$1 tailPid
	echo
	echo "------------------------------------------------------------------"
	echo "The report is on the Desktop. Two more tests: GPU work around a"
	echo "second program (vk-process-phases, then vk-external-share). On"
	echo "2026-12-19 the second froze the machine. If the screen stops"
	echo "changing for a minute:"
	echo "  1. take a photo of the screen;"
	echo "  2. wait two more minutes (Renga's debugger may restart the"
	echo "     machine by itself and keep a crash report);"
	echo "  3. restart, and run: bash ~/<kit folder>/tools/renga-test.sh collect"
	echo "------------------------------------------------------------------"
	sync
	# Which step stops the GPU, each with its own 3 s limit; NVK's hang
	# recovery off, so a stuck channel is only torn down at the exit
	# (tests/vk-process-phases.c). FAIL(2) names the phase.
	if [ -x "$t/vk-process-phases" ] && ! step_unwanted vk-process-phases >/dev/null; then
		: >"$report/vk-process-phases.txt"
		tail -f "$report/vk-process-phases.txt" &
		tailPid=$!
		NVK_NVRM_DEBUG=1 NVK_NVRM_HANG_TIMEOUT=0 \
			STATUS3_NOTE="no semaphore descriptors offered" \
			step vk-process-phases 60 "$t/vk-process-phases"
		kill "$tailPid" 2>/dev/null
		grep "^RESULT" "$report/vk-process-phases.txt" | sed 's/^/NOTE     /' >>"$report/summary.txt"
		echo "vk-process-phases: the machine did not freeze" >>"$report/summary.txt"
		pack_report
	fi
	if ! step_unwanted vk-external-share >/dev/null; then
		: >"$report/vk-external-share.txt"
		tail -f "$report/vk-external-share.txt" &
		tailPid=$!
		NVK_NVRM_DEBUG=1 STATUS3_NOTE="external memory descriptors not offered" \
			step vk-external-share 120 "$t/vk-external-share"
		kill "$tailPid" 2>/dev/null
		echo "vk-external-share: the machine did not freeze" >>"$report/summary.txt"
		pack_report
	fi
	# A Wayland window from NVK through Renga's compositor (wl_shm
	# presentation, Mesa e3ddc32d). FAIL(3) means no Wayland display or
	# no NVK presentation support; FAIL(2) a hang.
	if [ -x "$t/vk-wayland-present" ] && ! step_unwanted vk-wayland-present >/dev/null; then
		# QUASAR_FRAMETIMES: Mesa's frame-time summary every 120
		# presents, for the zero-copy before/after comparison.
		XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/boot/system/var/run/user/$(id -u)}" \
			QUASAR_FRAMETIMES=120 \
			STATUS3_NOTE="no Wayland display, no NVK device or no presentation support; see the output" \
			step vk-wayland-present 120 "$t/vk-wayland-present"
		echo "vk-wayland-present: the machine did not freeze" >>"$report/summary.txt"
		pack_report
	fi
}

# run_soak <minutes> <test bin>: a long render, with the GPU's state every
# 10 s in soak.txt, each line synced. The open RM interface has no
# temperature or clock controls (they are in NVIDIA's closed headers), so
# the lines have what gpu-report reads: performance state, loads, video
# memory and the PCI Express link.
run_soak() {
	local minutes=$1 t=$2 seconds renderPid start now line
	case "$minutes" in
		''|*[!0-9]*) echo "FAIL     soak (--soak needs whole minutes, not '$minutes')" >>"$report/summary.txt"; return 1 ;;
	esac
	step_unwanted soak >/dev/null && return 0
	if [ ! -x "$t/egl-surfaceless-threads" ]; then
		echo "FAIL     soak (egl-surfaceless-threads not in the test programs)" >>"$report/summary.txt"
		return 1
	fi
	seconds=$((minutes * 60))
	say "soak: rendering for $minutes minutes"
	echo "started  soak $(date +%H:%M:%S) ($minutes minutes)" >>"$report/progress.txt"
	sync
	"$t/egl-surfaceless-threads" --seconds "$seconds" >"$report/soak-render.txt" 2>&1 &
	renderPid=$!
	start=$(date +%s)
	{
		echo "soak: $minutes minutes of egl-surfaceless-threads (Zink on NVK)"
		echo "time      run(s)  uptime          GPU state"
	} >"$report/soak.txt"
	while kill -0 "$renderPid" 2>/dev/null; do
		now=$(date +%s)
		line="$(date +%H:%M:%S)  $((now - start))"
		line="$line  $(uptime 2>/dev/null | sed 's/^.*up *//; s/,.*$//')"
		if [ -x "$t/gpu-report" ]; then
			line="$line  $("$t/gpu-report" 2>&1 | grep -E '^  (video memory|load|performance state|PCI Express link|error):' \
				| sed 's/^  //; s/  */ /g' | tr '\n' ';')"
		fi
		echo "$line" >>"$report/soak.txt"
		sync
		sleep 10
	done
	wait "$renderPid"
	local status=$?
	echo "ended    soak $(date +%H:%M:%S) (exit $status)" >>"$report/progress.txt"
	if [ $status = 0 ]; then
		echo "PASS     soak ($minutes minutes, no reset)" >>"$report/summary.txt"
	else
		echo "FAIL($status) soak (the render stopped; see soak-render.txt)" >>"$report/summary.txt"
	fi
	sync
	return $status
}

do_run() {
	local obsDir="" skipTests=0 video=0 lastRiskyTests="" risky=0 soakMinutes="" soakBin=""
	while [ $# -gt 0 ]; do
		case "$1" in
			--obs) obsDir="$2"; shift 2 ;;
			--skip-tests) skipTests=1; shift ;;
			--video) video=1; shift ;;
			--risky) risky=1; shift ;;
			--soak)
				[ $# -ge 2 ] || { echo "--soak needs minutes" >&2; exit 2; }
				soakMinutes="$2"; shift 2 ;;
			--only)
				[ $# -ge 2 ] || { echo "--only needs a step name" >&2; exit 2; }
				onlySteps="$onlySteps $2"; shift 2 ;;
			*) echo "unknown option: $1" >&2; exit 2 ;;
		esac
	done
	collect_state
	start_mirror
	[ -n "$onlySteps" ] && echo "NOTE     only these steps:$onlySteps" >>"$report/summary.txt"
	[ -f "$skipFile" ] && echo "NOTE     skip list: $(grep -v '^[[:space:]]*#' "$skipFile" | tr -s '[:space:]' ' ')" >>"$report/summary.txt"

	# A kit copied through Windows or a USB stick (FAT) arrives without
	# executable bits, and on a FAT stick they cannot be set: the programs
	# run from copies in a temporary folder (the maintainer's first kit
	# run, 2026-12-19, found every one "not in the kit").
	if [ -n "$kitBin" ]; then
		local runBin
		runBin="$(mktemp -d "${TMPDIR:-/tmp}/quasar-kit-bin.XXXXXX")"
		if cp "$kitBin"/* "$runBin"/ && chmod +x "$runBin"/*; then
			kitBin="$runBin"
		else
			echo "FAIL     kit-bin (could not copy the kit's bin/ to $runBin)" >>"$report/summary.txt"
		fi
	fi

	# Every GPU step (tests, probes, OBS, --video) loads NVK only: with
	# every Vulkan driver, a run where NVK did not load would pass on
	# llvmpipe (Renga's CPU driver), as the build VM showed. The installed
	# package's manifest; the loader reads VK_DRIVER_FILES, older ones
	# VK_ICD_FILENAMES. Set before --skip-tests is looked at, so the probes,
	# OBS and --video get it too.
	# Home first: the quasar package installs there (pkgman install --home)
	# and tools/install.sh into home's non-packaged folder. Another NVK in
	# the system folders (a nebula left behind) must not be the one tested.
	local nvkIcd="" d f all=()
	for d in /boot/home/config/add-ons/vulkan/icd.d \
			/boot/home/config/non-packaged/add-ons/vulkan/icd.d \
			/boot/system/add-ons/vulkan/icd.d \
			/boot/system/non-packaged/add-ons/vulkan/icd.d; do
		for f in "$d"/nouveau_icd.*.json; do
			[ -e "$f" ] && all+=("$f")
		done
	done
	nvkIcd="${all[0]:-}"
	if [ -n "$nvkIcd" ]; then
		export VK_DRIVER_FILES="$nvkIcd" VK_ICD_FILENAMES="$nvkIcd"
		echo "NOTE     GPU tests use NVK only ($nvkIcd)" >>"$report/summary.txt"
		[ ${#all[@]} -gt 1 ] && echo "NOTE     more than one NVK is installed; the others are not tested: ${all[*]:1}" >>"$report/summary.txt"
	else
		echo "FAIL     nvk-manifest (no nouveau_icd.*.json installed: the Vulkan tests would run on whatever driver is there)" >>"$report/summary.txt"
	fi

	if [ $skipTests -eq 0 ]; then
		local t="$base/tests/build.$(getarch 2>/dev/null || uname -m)" testsReady=1
		if [ -n "$kitBin" ]; then
			t="$kitBin"
			[ -x "$t/futex-basic" ] || testsReady=0
		else
			say "Building the GPU tests"
			with_timeout 300 "$report/tests-build.txt" "$base/tests/build.sh" || testsReady=0
		fi
		if [ $testsReady = 0 ] && [ -n "$kitBin" ]; then
			echo "FAIL     gpu-tests (futex-basic not in the test kit's bin/)" >>"$report/summary.txt"
		elif [ $testsReady = 1 ]; then
			# Renga's futex() (R-3), before Quasar's Mesa relies on it.
			step futex-basic 180 "$t/futex-basic"
			probe_matrix vk-binary-wait-reuse 120 "$t/vk-binary-wait-reuse"
			probe_matrix vk-binary-wait-reuse.immediate 120 "$t/vk-binary-wait-reuse" --no-thread
			# SYNC_FD export/import on the kernel's fences (R-18). Exit 3
			# means the driver offered no SYNC_FD: a failure here, since
			# this driver offers it.
			NVK_NVRM_DEBUG=1 STATUS3_NOTE="the driver offered no SYNC_FD" \
				step vk-sync-fd 120 "$t/vk-sync-fd"
			# VK_EXT_map_memory_placed on every host-visible memory type
			# (Wine WoW64's use). FAIL(3): the extension is not offered.
			NVK_NVRM_DEBUG=1 STATUS3_NOTE="VK_EXT_map_memory_placed or its features not offered" \
				step vk-map-placed 120 "$t/vk-map-placed"
			# The steps that hung or froze the machine run only with
			# --risky, last (run_last_risky): vk-external-share froze the
			# RTX 5070 machine twice on 2026-12-19 (M-42).
			soakBin="$t"
			if [ $risky = 1 ]; then
				lastRiskyTests="$t"
			else
				echo "NOT RUN  vk-process-phases, vk-external-share, vk-wayland-present (risky: bash test.sh --risky)" >>"$report/summary.txt"
			fi
			probe_matrix egl-threads 120 "$t/egl-surfaceless-threads" --seconds 45
			probe_matrix egl-threads.30fps 90 "$t/egl-surfaceless-threads" --seconds 20 --fps 30
			probe_matrix egl-threads.pbuffer 90 "$t/egl-surfaceless-threads" --seconds 20 --pbuffer
			# Image compression (Mesa 43f89073, opt-in): Zink's render
			# targets on NIL's compressible kinds with RM's compression
			# tags. Corruption would show as a FAIL; a "compressed memory
			# ... not available" line in the step's output means RM gave
			# no tags and the uncompressed fallback ran.
			NVK_NVRM_COMPRESSION=1 NVK_NVRM_DEBUG=1 \
				step egl-threads.compression 90 "$t/egl-surfaceless-threads" --seconds 20
			# EGL has its own fallback: Mesa takes llvmpipe when Zink cannot
			# start on NVK, and Zink itself can run on llvmpipe. The test prints its
			# renderer; Zink names the Vulkan device after it.
			local f
			for f in "$report"/egl-threads*.txt; do
				[ -f "$f" ] || continue
				if grep -q "^renderer: " "$f" && ! grep -q "^renderer: zink.*NVK" "$f"; then
					echo "FAIL     $(basename "$f" .txt) ran on $(grep -m1 "^renderer: " "$f" | cut -c11-), not Zink on NVK" >>"$report/summary.txt"
				fi
			done
		else
			echo "FAIL     tests-build" >>"$report/summary.txt"
		fi
	fi

	# What NVK offers with its experimental video decode turned on: the
	# video queue family and VK_KHR_video_decode_h264 should appear. Only
	# device enumeration; no video work is submitted.
	if have vulkaninfo; then
		NVK_EXPERIMENTAL=video NVK_NVRM_DEBUG=1 \
			with_timeout 60 "$report/vulkaninfo-video.txt" vulkaninfo || true
	fi

	# The Media Kit video back end (VideoAccel/, add-on nvk.so) as
	# libmedia's roster loads it, with NVK's video decode on: it should
	# find the GPU and list H.264. Exit 3 means it found no device.
	local accel=/boot/system/add-ons/media/video_accelerators/nvk.so
	[ -e "$accel" ] || accel="$HOME/config/add-ons/media/video_accelerators/nvk.so"
	[ -e "$accel" ] || accel="$base/install.$(getarch 2>/dev/null || uname -m)/add-ons/media/video_accelerators/nvk.so"
	if [ ! -e "$accel" ]; then
		echo "SKIPPED  video-accel-probe (no nvk.so add-on)" >>"$report/summary.txt"
	elif get_probe video-accel-probe c++ -I/boot/system/develop/headers/private \
			-o @OUT@ "$base/tests/video-accel/probe.cpp" -lmedia -lbe; then
		NVK_EXPERIMENTAL=video NVK_NVRM_DEBUG=1 \
			STATUS3_NOTE="the back end found no NVK video device" \
			step video-accel-probe 60 "$probeBin" "$accel"
		drop_probe
	fi

	# I2C adapters and DDC/CI (read only): what the Graphics preferences'
	# "Monitor brightness over DDC/CI" switch relies on. Exit 3 is a skip.
	if get_probe ddc-probe c++ -std=c++17 -I"$base/nvrm_sdk" -I"$base/accelerant" \
			-o @OUT@ "$base/tests/ddc-probe/ddc-probe.cpp" "$base/accelerant/NvDdc.cpp"; then
		SKIP_STATUS=3 step ddc-probe 30 "$probeBin"
		drop_probe
	fi

	# The connected displays as NVKMS reports them (what the Graphics
	# preferences' Displays page shows): read only, no mode set.
	local nv="$base/open-gpu-kernel-modules"
	if get_probe display-report c++ -std=c++17 -I"$base/GraphicsPrefs" -I"$base/nvrm_sdk" \
			-I"$nv/src/common/sdk/nvidia/inc" -I"$nv/src/common/inc" \
			-I"$nv/src/common/unix/common/inc" -I"$nv/src/nvidia-modeset/interface" \
			-o @OUT@ "$base/tests/display-report/display-report.cpp" \
			"$base/GraphicsPrefs/DisplayInfo.cpp"; then
		SKIP_STATUS=3 step display-report 30 "$probeBin"
		drop_probe
	fi

	# The vertical retrace semaphore (the Graphics preferences' "Sync drawing
	# to the screen's refresh", opt-in): retraces at the mode's refresh rate.
	# Exit 3 is a skip (the switch is off).
	if get_probe retrace-probe c++ -std=c++17 -o @OUT@ \
			"$base/tests/retrace-probe/retrace-probe.cpp" -lbe; then
		SKIP_STATUS=3 step retrace-probe 60 "$probeBin"
		drop_probe
	fi

	# The GPUs as RM reports them (what the Graphics preferences' GPU page
	# shows: video memory, load, performance state, PCI Express link now
	# and at most): read only, with the SDK the build installed.
	local inst="$base/install.$(getarch 2>/dev/null || uname -m)"
	if [ -z "$kitBin" ] && [ ! -d "$inst/develop/lib/pkgconfig" ]; then
		echo "SKIPPED  gpu-report (no installed SDK)" >>"$report/summary.txt"
	elif get_probe gpu-report env PKG_CONFIG_PATH="$inst/lib/pkgconfig:$inst/develop/lib/pkgconfig" \
			sh -c 'c++ -std=c++17 -I"$1/GraphicsPrefs" -o "$2" \
				"$1/tests/gpu-report/gpu-report.cpp" "$1/GraphicsPrefs/GpuInfo.cpp" \
				$(pkg-config --cflags --libs nvrm-client-cpp)' sh "$base" @OUT@; then
		step gpu-report 30 "$probeBin"
		drop_probe
	fi

	# The GPU's DRM render node (GPU item step 2): what libdrm and Renguin
	# ask of /dev/dri/renderD128. Missing node: FAIL(2).
	if get_probe drm-node-probe c++ -std=c++17 -I"$base/nvidia_gsp/nvidia" -o @OUT@ \
			"$base/tests/drm-render-node/drm-node-probe.cpp" \
			"$base/nvidia_gsp/nvidia/DrmRenderNode.cpp"; then
		step drm-node-probe 30 "$probeBin" /dev/dri/renderD128
		drop_probe
	fi

	# Mesa's Renga GpuSurface swapchain on NVK (GPU item step 3a): a window,
	# FIFO presents, present wait, the frame on screen, a resize. SKIPPED
	# on images whose app_server has no GpuSurface.
	local vkLoader=-lvulkan
	# Renga's vulkan_loader has no libvulkan.so development link.
	for f in /boot/system/lib/libvulkan.so.1 \
			/boot/home/config/non-packaged/lib/libvulkan.so.1; do
		if [ -e "$f" ]; then vkLoader=$f; break; fi
	done
	if get_probe renga-surface-test c++ -std=c++17 -I"$base/mesa-nvk/include" -o @OUT@ \
			"$base/tests/renga-surface/renga-surface-test.cpp" -lbe "$vkLoader"; then
		SKIP_STATUS=2 STATUS3_NOTE="no NVK device" \
			step renga-surface 60 "$probeBin" NVK
		drop_probe
	fi

	# Quasar Setup's verification of the installed driver, strict (this run
	# comes after the restart): package, GPU, firmware, devices, this
	# boot's driver errors, the accelerant, NVK, GL through Zink on NVK and
	# a render test. Exit 1: a check failed (named in the output). From a
	# kit, the installed quasar_setup package's command.
	local setupCmd="$inst/bin/quasar-setup"
	if [ -n "$kitBin" ] || [ ! -x "$setupCmd" ]; then
		setupCmd="$(command -v quasar-setup 2>/dev/null || true)"
		[ -n "$setupCmd" ] || setupCmd="$(finddir B_USER_BIN_DIRECTORY 2>/dev/null)/quasar-setup"
	fi
	if [ -x "$setupCmd" ]; then
		STATUS3_NOTE="quasar is not installed" \
			step quasar-setup-verify 120 "$setupCmd" verify --after-restart
	else
		echo "FAIL     quasar-setup-verify (no quasar-setup: is the quasar_setup package installed?)" >>"$report/summary.txt"
	fi

	# OBS: its own driver probe first, then the real program.
	if [ -z "$obsDir" ]; then
		for d in "$HOME/OBS-Studio_HaikuOS/build/rundir/RelWithDebInfo/bin" \
				/boot/home/OBS-Studio_HaikuOS/build/rundir/RelWithDebInfo/bin \
				/boot/system/apps/obs-studio/bin /boot/home/config/apps/obs-studio/bin; do
			[ -x "$d/obs" ] && { obsDir="$d"; break; }
		done
	fi
	if [ -n "$obsDir" ] && [ -x "$obsDir/obs-haiku-gl-probe" ]; then
		obs_probe_matrix "$obsDir"
	else
		echo "SKIPPED  obs-gl-probe (no OBS build found; pass --obs <bin dir>)" >>"$report/summary.txt"
	fi

	if [ -n "$obsDir" ] && [ -x "$obsDir/obs" ]; then
		echo
		# NVK_DEBUG=push_sync: NVK waits for every submission and, when one has
		# not finished after NVK_NVRM_PUSH_SYNC_TIMEOUT seconds, prints its
		# commands and reports the device lost. On 2026-11-20 OBS's GPU work
		# stopped 3 s in (fence 13 of 14, no RC error, no pending acquire), so
		# this run is for the commands that hang. OBS is slower with it.
		local obsDebug=(NVK_DEBUG=push_sync NVK_NVRM_PUSH_SYNC_TIMEOUT=10)
		[ "${QUASAR_OBS_PUSH_SYNC:-1}" = 0 ] && obsDebug=()
		# Hang recovery (Mesa "nvkmd/nvrm: stop hung channels"): after 30 s
		# without GPU progress NVK stops the stalled channels and reports the
		# device lost. 30 s, not the default 10, so push_sync's dump (10 s)
		# comes first; push_sync's timeout stops the channel it gave up on as
		# well. Closing OBS afterwards then tests the exit of a process whose
		# channel was stopped, the case that froze the machine on 2026-11-20.
		obsDebug+=(NVK_NVRM_HANG_TIMEOUT=30)
		echo "------------------------------------------------------------------"
		echo "OBS will start on the GPU path with its watchdog off."
		if [ ${#obsDebug[@]} -gt 0 ]; then
			echo "NVK's push_sync debugging is on: OBS is slow, and it may stop with"
			echo "a device-lost error. That is expected; it is how the hang is printed."
		fi
		echo "  1. Add a Screen Capture source (Sources, +, Screen Capture, OK)."
		echo "  2. Wait until it freezes, or one minute if it keeps working."
		echo "  3. Come back to this Terminal and press Enter."
		echo "The report is packed before OBS is closed: if the machine freezes"
		echo "while OBS is being closed, the report is already on the Desktop."
		echo "------------------------------------------------------------------"
		( cd "$obsDir" && env "${obsDebug[@]}" OBS_HAIKU_GL=egl OBS_HAIKU_GL_WATCHDOG=0 \
			NVK_NVRM_DEBUG=1 RENGA_WSI_DEBUG=1 QUASAR_FRAMETIMES=600 \
			./obs --verbose >"$report/obs-run.txt" 2>&1 ) &
		local obsShell=$!
		sleep 20
		# Which NVK and Zink this OBS loaded, while it is running.
		listimage 2>/dev/null | grep -iE "nouveau|zink|libvulkan|VideoStreams|libEGL|libgallium" \
			>"$report/obs-images.txt" 2>&1
		read -r -p "Press Enter when done (type h first if it froze): " answer
		# Give a stalled wait time to print its channel report (first at 3 s,
		# the full channel state again every 30 s).
		[ "$answer" = h ] && { echo "Waiting 35 s for the driver's stall report"; sleep 35; }
		echo "obs: user answered '$answer' (h = it froze)" >>"$report/summary.txt"
		grep -c "CPU wait not satisfied" "$report/obs-run.txt" 2>/dev/null \
			| sed 's/^/obs: stall reports in obs-run.txt: /' >>"$report/summary.txt"
		# Expected after a hang: a "stopped hung ... channel" line per channel, then
		# "the device is lost", and OBS closes without freezing the machine.
		grep -c -E "nvk/nvrm: (stopped hung|stopping hung)" "$report/obs-run.txt" 2>/dev/null \
			| sed 's/^/obs: hang recoveries (channels stopped) in obs-run.txt: /' >>"$report/summary.txt"
		# Closing a process whose GPU channel is hung froze the whole machine
		# on 2026-11-20. Save everything first.
		report="$report/before-obs-exit" collect_state
		pack_report
		sync
		echo "Closing OBS. If the machine freezes now, the report above is complete:"
		echo "reboot and send it."
		kill_named TERM obs
		sleep 3
		kill_named KILL obs
		kill "$obsShell" 2>/dev/null
		echo "obs: closed without freezing the machine" >>"$report/summary.txt"
		local obsLogs="$HOME/config/settings/obs-studio/logs"
		if [ -d "$obsLogs" ]; then
			mkdir -p "$report/obs-logs"
			ls -t "$obsLogs" | head -3 | while read -r f; do cp "$obsLogs/$f" "$report/obs-logs/"; done
		fi
	else
		echo "SKIPPED  obs (no OBS build found; pass --obs <bin dir>)" >>"$report/summary.txt"
	fi

	# State again after the tests: new syslog lines and crash reports.
	report="$report/after" collect_state
	note_driver_lines "$report/after/syslog.driver.txt"
	pack_report

	# The soak, when asked for: after the report, before the risky tests,
	# so its time to a reset is not cut short by them.
	if [ -n "$soakMinutes" ]; then
		if [ -n "$soakBin" ]; then
			run_soak "$soakMinutes" "$soakBin"
		else
			echo "FAIL     soak (the test programs are not ready)" >>"$report/summary.txt"
		fi
		pack_report
	fi

	# Then the tests that froze the machine before, with the report
	# already on the Desktop.
	[ -n "$lastRiskyTests" ] && run_last_risky "$lastRiskyTests"

	# Last, and only on request: GPU video decode can hang the machine, and
	# the report above is already packed if it does.
	[ $video = 1 ] && run_video_decode
}

# Driver lines worth a look, as NOTE lines in summary.txt: the diagnostics
# added for the questions this run answers (HANDOVER-LOCAL.md). The lines
# themselves are in after/syslog.driver.txt.
# note_driver_lines <file> [label]: the label (which log) goes in front.
note_driver_lines() {
	local f=$1 n label=${2:+$2: }
	[ -f "$f" ] || { echo "NOTE     ${label}no driver lines collected" >>"$report/summary.txt"; return; }
	note() {	# <count> <text>
		[ "$1" -gt 0 ] && echo "NOTE     $label$2 ($1 line(s))" >>"$report/summary.txt"
		return 0
	}
	n=$(grep -a -c "is not this GPU's" "$f"); note "$n" \
		"boot frame buffer judged not this GPU's: RM reserved no console memory (ea18be7)"
	n=$(grep -a -c "freed with interrupts disabled" "$f"); note "$n" \
		"a descriptor was freed with interrupts disabled (known problem 2, fbdb680)"
	n=$(grep -a -c "releasing a descriptor reference directly" "$f"); note "$n" \
		"a descriptor reference released without the release queue (e8d9d10)"
	n=$(grep -a -c "dropped an RM event with data" "$f"); note "$n" \
		"RM posted an event with data, which is not queued yet"
	n=$(grep -a -c "NVRM: API mismatch" "$f"); note "$n" \
		"RM refused a client of another driver release (reboot after the update?)"
	n=$(grep -a -c "Xid" "$f"); note "$n" "Xid errors (GPU faults reported by RM)"
	n=$(grep -a -c "nvidia_gsp: \[!\]\|\[!\] nvidia_gsp" "$f"); note "$n" "driver error lines ([!])"
}

# H.264 decode through NVK's Vulkan Video with FFmpeg's Vulkan hwaccel,
# checked frame by frame against FFmpeg's software decoder: the frames,
# brought back as NV12, must have the same checksums.
run_video_decode() {
	say "Video decode (NVK_EXPERIMENTAL=video)"
	local dir="$report/video"
	mkdir -p "$dir"
	if ! have ffmpeg; then
		echo "SKIPPED  video-decode (ffmpeg not installed)" >>"$report/summary.txt"
		pack_report; return
	fi
	ffmpeg -hide_banner -hwaccels >"$dir/hwaccels.txt" 2>&1
	if ! grep -qx "vulkan" "$dir/hwaccels.txt"; then
		echo "SKIPPED  video-decode (this ffmpeg has no Vulkan hwaccel)" >>"$report/summary.txt"
		pack_report; return
	fi
	# A clip made here, so no file needs to be sent along: 3 s of FFmpeg's
	# test pattern at 1280x720, with whichever H.264 encoder is built in.
	local enc=""
	for e in libx264 libopenh264; do
		ffmpeg -hide_banner -h encoder=$e 2>/dev/null | grep -q "^Encoder $e" && { enc=$e; break; }
	done
	if [ -z "$enc" ] || ! with_timeout 120 "$dir/make-clip.txt" ffmpeg -y -hide_banner \
			-f lavfi -i testsrc2=size=1280x720:rate=30 -t 3 -c:v $enc \
			-pix_fmt yuv420p "$dir/clip.mp4"; then
		echo "SKIPPED  video-decode (could not make an H.264 clip; encoder: ${enc:-none})" >>"$report/summary.txt"
		pack_report; return
	fi
	with_timeout 120 "$dir/software.txt" ffmpeg -y -hide_banner -i "$dir/clip.mp4" \
		-vf format=nv12 -f framemd5 "$dir/software.framemd5"
	NVK_EXPERIMENTAL=video NVK_NVRM_DEBUG=1 step video-decode 120 \
		ffmpeg -y -hide_banner -init_hw_device vulkan=gpu -filter_hw_device gpu \
		-hwaccel vulkan -hwaccel_output_format vulkan -i "$dir/clip.mp4" \
		-vf hwdownload,format=nv12 -f framemd5 "$dir/vulkan.framemd5"
	cp "$report/video-decode.txt" "$dir/" 2>/dev/null
	if [ -s "$dir/vulkan.framemd5" ] && [ -s "$dir/software.framemd5" ]; then
		if diff <(grep -v '^#' "$dir/software.framemd5" | awk -F, '{print $NF}') \
				<(grep -v '^#' "$dir/vulkan.framemd5" | awk -F, '{print $NF}') \
				>"$dir/framemd5.diff"; then
			echo "PASS     video-decode-matches-software" >>"$report/summary.txt"
		else
			echo "FAIL     video-decode-matches-software ($(grep -c '^<' "$dir/framemd5.diff") frames differ)" >>"$report/summary.txt"
		fi
	fi
	report="$report/after-video" collect_state
	pack_report
}

case "$cmd" in
	setup)   exec "$here/renga-setup.sh" "$@" ;;
	build)   do_build "$@" ;;
	run)     do_run "$@" ;;
	collect)
		# After a freeze and reboot: the previous boot's lines matter most
		# (syslog.1 and previous_syslog), so each log is scanned, labelled.
		collect_state
		for f in syslog previous_syslog syslog.1; do
			[ -f "$report/$f.driver.txt" ] && note_driver_lines "$report/$f.driver.txt" "$f"
		done
		[ -f "$report/summary.txt" ] || echo "NOTE     no diagnostic driver lines in the collected logs" >>"$report/summary.txt"
		collect_previous_run
		pack_report ;;
	*)
		sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'
		exit 2 ;;
esac
