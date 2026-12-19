#!/bin/bash
# The hardware test kit (tools/make-kit.sh, M-37) as the maintainer uses
# it, in Quasar's build VM: no NVIDIA GPU, and an RTX 5070 stubbed for
# Quasar Setup's detection only (QUASAR_SETUP_LISTDEV, as in
# tests/quasar-setup/qemu.sh), so the driver installs but never attaches.
#
#   tests/kit/qemu.sh <quasar-kit-*.tar.gz>
#
# Checks: install refused without a GPU (exit 2); install with the stub
# (exit 0), and again (exit 0); test.sh writes the report and the logs to
# the Desktop, with Setup's verification and every step's line; uninstall
# (exit 0) leaves no quasar package, no Quasar Setup command and no settings
# file the kit made. Restores the home folder afterwards: the kit's folder,
# its Desktop files and reports, and ~/quasar-backups if it was not there
# before. Run on Renga (the build VM), never on the machine with the GPU.
set -u

kitTar="${1:-}"
[ -f "$kitTar" ] || { echo "usage: $0 <quasar-kit-*.tar.gz>" >&2; exit 64; }
[ "$(uname -s)" = Haiku ] || { echo "run this in the build VM" >&2; exit 64; }
if listdev 2>/dev/null | grep -qi "vendor 10de"; then
	echo "an NVIDIA GPU is present: this test is for the build VM" >&2
	exit 64
fi
kitTar="$(cd "$(dirname "$kitTar")" && pwd)/$(basename "$kitTar")"
name="$(basename "$kitTar" .tar.gz)"
desk="$(finddir B_DESKTOP_DIRECTORY)"
userPackages="$(finddir B_USER_PACKAGES_DIRECTORY)"
work="$(mktemp -d /tmp/kit-qemu.XXXXXX)"
failures=0

check() {	# <what> <expected exit> <actual exit>
	if [ "$2" = "$3" ]; then
		echo "PASS  $1"
	else
		echo "FAIL  $1: exit $3, expected $2"
		failures=$((failures + 1))
	fi
}
expect() {	# <what> <command...>: the command must succeed
	local what=$1
	shift
	if "$@" >/dev/null 2>&1; then
		echo "PASS  $what"
	else
		echo "FAIL  $what"
		failures=$((failures + 1))
	fi
}

[ -e "$HOME/$name" ] && { echo "$HOME/$name exists; move it first" >&2; exit 64; }
ls "$userPackages" | grep -q "^quasar" && { echo "quasar is installed; remove it first" >&2; exit 64; }
hadBackups=0; [ -e "$HOME/quasar-backups" ] && hadBackups=1
settings="$HOME/config/settings/kernel/drivers/nvidia_gsp"
hadSettings=0; [ -e "$settings" ] && hadSettings=1
ls "$desk" >"$work/desktop-before"

tar -C "$HOME" -xzf "$kitTar"
cd "$HOME/$name" || exit 1
# As after a copy through Windows and a USB stick: no executable bits.
chmod -R a-x "$HOME/$name"
chmod a+x "$HOME/$name" "$HOME/$name"/*/

bash install.sh >"$work/install-nogpu.txt" 2>&1
check "install without a GPU is refused" 2 $?
expect "Quasar Setup installed by step 1" test -x "$(finddir B_USER_BIN_DIRECTORY)/quasar-setup"
expect "the driver was not installed" sh -c "! ls '$userPackages' | grep -q '^quasar-'"

listdev -d >"$work/listdev.txt"
cat >>"$work/listdev.txt" <<'EOF'
         (3)
         "device/bus" : string : "pci"
         "pci/domain" : uint8 : 0 (0)
         "pci/bus" : uint8 : 1 (0x1)
         "pci/device" : uint8 : 0 (0)
         "pci/function" : uint8 : 0 (0)
         "device/vendor" : uint16 : 4318 (0x10de)
         "device/id" : uint16 : 12036 (0x2f04)
         "device/type" : uint16 : 3 (0x3)
         "device/subtype" : uint16 : 0 (0)
EOF
export QUASAR_SETUP_LISTDEV="$work/listdev.txt"

bash install.sh >"$work/install.txt" 2>&1
check "install with a (stubbed) RTX 5070" 0 $?
expect "the driver package is installed" sh -c "ls '$userPackages' | grep -q '^quasar-'"
expect "the install output is on the Desktop" sh -c "ls '$desk' | grep -q '^quasar-install-'"
bash install.sh >"$work/install2.txt" 2>&1
check "install a second time" 0 $?

bash test.sh </dev/null >"$work/test.txt" 2>&1
report="$(ls -t "$desk"/quasar-report-*.txt 2>/dev/null | head -1)"
expect "test.sh wrote quasar-report-<date>.txt on the Desktop" test -s "$report"
expect "and the logs, quasar-report-<date>.tar.gz" test -s "${report%.txt}.tar.gz"
expect "the report names the kit" grep -q "^test kit:    ${name#quasar-kit-}" "$report"
expect "the report has Setup's verification" grep -q "^--- quasar-setup-verify" "$report"
expect "the report has the NVK-only note" grep -q "GPU tests use NVK only" "$report"
for s in futex-basic vk-binary-wait-reuse ddc-probe display-report gpu-report \
		drm-node-probe renga-surface quasar-setup-verify; do
	expect "the summary has $s" grep -qE "^(PASS|FAIL|SKIPPED|TIMEOUT)[^ ]* +$s( |$)" "$report"
done
expect "no step timed out" sh -c "! grep -q '^TIMEOUT' '$report'"
expect "no probe is missing from the kit" sh -c "! grep -q 'not in the test kit' '$report'"
expect "the risky tests did not run" grep -q "^NOT RUN  vk-process-phases, vk-external-share" "$report"
logs="${report%.txt}.tar.gz"
expect "the logs have progress.txt" sh -c "tar -tzf '$logs' | grep -q '/progress.txt$'"
expect "the logs have the live kernel log" sh -c "tar -tzf '$logs' | grep -q '/kernel-live.txt$'"
expect "every started step ended" sh -c "tar -xzOf '$logs' --wildcards '*/progress.txt' | awk '\$1==\"started\"{n++} \$1==\"ended\"{m++} END{exit !(n>0 && n==m)}'"

# --only and the skip list (M-42).
skipList="$HOME/config/settings/quasar-kit-skip"
[ -e "$skipList" ] && mv "$skipList" "$work/skip-list-before"
echo "vk-sync-fd   # skipped by the kit test" >"$skipList"
sleep 1
bash test.sh --only futex-basic --only vk-sync-fd </dev/null >"$work/test-only.txt" 2>&1
report2="$(ls -t "$desk"/quasar-report-*.txt 2>/dev/null | head -1)"
expect "--only: a second report" test "$report2" != "$report"
expect "--only: futex-basic ran" grep -qE "^(PASS|FAIL)[^ ]* +futex-basic$" "$report2"
expect "--only: vk-sync-fd is in the skip list" grep -q "^SKIPPED  vk-sync-fd (in the skip list" "$report2"
expect "--only: nothing else ran" sh -c "! grep -qE '^(PASS|FAIL|TIMEOUT)[^ ]* +(vk-binary-wait-reuse|ddc-probe|gpu-report)' '$report2'"
rm -f "$skipList"
[ -e "$work/skip-list-before" ] && mv "$work/skip-list-before" "$skipList"

# The soak: one minute, its state lines synced as it goes.
sleep 1
bash test.sh --only soak --soak 1 </dev/null >"$work/test-soak.txt" 2>&1
report4="$(ls -t "$desk"/quasar-report-*.txt 2>/dev/null | head -1)"
expect "--soak: the summary has soak" grep -qE "^(PASS|FAIL)[^ ]* +soak " "$report4"
soakDir="$(ls -td "$HOME"/quasar-report-*/ | head -1)"
# Every 10 s for a minute; without a GPU the lines have no GPU state.
expect "--soak: soak.txt has a line every 10 s" sh -c "[ \$(grep -c '^[0-9][0-9]:[0-9][0-9]:[0-9][0-9]  ' '$soakDir/soak.txt') -ge 4 ]"

# collect after a run that stopped (a freeze): it names the step.
last="$(ls -td "$HOME"/quasar-report-*/ | head -1)"
echo "started  vk-external-share 00:00:00" >>"$last/progress.txt"
sleep 1
bash tools/renga-test.sh collect </dev/null >"$work/collect.txt" 2>&1
report3="$(ls -t "$desk"/quasar-report-*.txt 2>/dev/null | head -1)"
expect "collect names the step a run stopped in" grep -q "stopped during vk-external-share" "$report3"

bash uninstall.sh >"$work/uninstall.txt" 2>&1
check "uninstall" 0 $?
expect "no quasar package left" sh -c "! ls '$userPackages' | grep -q '^quasar'"
expect "no quasar-setup command left" test ! -e "$(finddir B_USER_BIN_DIRECTORY)/quasar-setup"
if [ $hadSettings = 0 ]; then
	expect "the kit's driver settings file is gone" test ! -e "$settings"
fi
expect "no kit marker left" test ! -e "$HOME/config/settings/quasar-kit-made-driver-settings"

# Restore the home folder.
cd /
ls "$desk" | grep -E '^quasar-(report|install)-' | while read -r f; do
	grep -qx "$f" "$work/desktop-before" || rm -f "$desk/$f"
done
rm -rf "$HOME/$name" "$HOME"/quasar-report-*
[ $hadBackups = 0 ] && rm -rf "$HOME/quasar-backups"
if [ $failures = 0 ]; then
	rm -rf "$work"
	echo "kit qemu test: all checks passed"
	exit 0
fi
echo "kit qemu test: $failures check(s) failed; outputs in $work"
exit 1
