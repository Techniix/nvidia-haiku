#!/bin/bash
# QEMU test of quasar-setup on Haiku with a stubbed GPU (M-36): the
# machine's own "listdev -d" with an RTX 5070 added stands in for the real
# one (QUASAR_SETUP_LISTDEV). Installs the given package into the home
# packages, checks detect, scan, install and verify, and uninstalls it
# again. For a machine without Quasar installed, such as the build VM;
# never on a machine that uses Quasar.
#
#   tests/quasar-setup/qemu.sh <quasar-setup> <quasar-*.hpkg>
#
# Exit 0 when every check passed.
set -u
setup="$1"; package="$2"
work="$(mktemp -d /tmp/quasar-setup-qemu.XXXXXX)"
failures=0
check() {	# check <name> <expected exit> <command...>
	local name="$1" want="$2"; shift 2
	"$@" > "$work/out" 2>&1
	local got=$?
	if [ "$got" = "$want" ]; then
		echo "PASS $name (exit $got)"
	else
		echo "FAIL $name: exit $got, wanted $want"; sed 's/^/    /' "$work/out"
		failures=$((failures + 1))
	fi
}
contains() {	# contains <name> <text>: in the last command's output
	if grep -qF -- "$2" "$work/out"; then echo "PASS $1"; else
		echo "FAIL $1: no \"$2\""; sed 's/^/    /' "$work/out"
		failures=$((failures + 1)); fi
}

if ls /boot/home/config/packages/quasar-*.hpkg /boot/system/packages/quasar-*.hpkg >/dev/null 2>&1; then
	echo "quasar is installed here; this test is for a machine without it"; exit 2
fi

hadBackups=0; [ -e /boot/home/quasar-backups ] && hadBackups=1
listdev -d > "$work/listdev.txt"
cat >> "$work/listdev.txt" <<'EOF'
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

check "detect without a GPU" 2 "$setup" detect
check "verify, not installed" 3 "$setup" verify
export QUASAR_SETUP_LISTDEV="$work/listdev.txt"
check "detect, stubbed RTX 5070" 0 "$setup" detect
contains "detect names it" "0000:01:00.0  NVIDIA GeForce RTX 5070 (10de:2f04): supported"
echo n > "$work/no"
check "install refused" 4 "$setup" install "$package" < "$work/no"
check "install" 0 "$setup" install --yes "$package"
check "scan sees it" 0 "$setup" scan
# The driver can't load in QEMU (no GPU behind the stub): right after the
# install its checks wait for the restart; the strict verifier fails them.
check "verify after installing" 0 "$setup" verify
contains "kernel driver waits" "AFTER RESTART kernel driver"
contains "firmware found" "PASS          firmware"
check "verify --after-restart" 1 "$setup" verify --after-restart
contains "kernel driver fails" "FAIL          kernel driver"
contains "accelerant fails" "app_server runs another accelerant"
check "install the same file again" 0 "$setup" install --yes "$package"
contains "nothing to do" "already installed"

pkgman uninstall -H -y quasar > /dev/null 2>&1 || { echo "FAIL uninstall"; failures=$((failures + 1)); }
[ $hadBackups = 1 ] || rm -rf /boot/home/quasar-backups
rm -rf "$work" /boot/home/config/settings/quasar/setup-*.journal \
	/boot/home/config/settings/quasar/verify.txt /boot/home/config/settings/quasar/verify-after-restart.txt
if [ $failures -ne 0 ]; then echo "quasar-setup qemu: $failures failed"; exit 1; fi
echo "quasar-setup qemu: all passed"
