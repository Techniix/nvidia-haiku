#!/bin/bash
# Quasar hardware test kit: installs Quasar Setup, then the quasar driver
# package through it (quasar-setup install: it moves earlier drivers aside
# with a backup and undoes itself if a step fails). Run on Renga:
#   bash install.sh
# The output is also saved on the Desktop as quasar-install-<date>.txt.
set -u

kit="$(cd "$(dirname "$0")" && pwd)"
if [ "$(uname -s)" != Haiku ]; then
	echo "Run this on Renga, from the copied kit folder." >&2
	exit 1
fi
desktop="$(finddir B_DESKTOP_DIRECTORY 2>/dev/null || echo "$HOME/Desktop")"
log="$desktop/quasar-install-$(date +%Y%m%d-%H%M%S).txt"
mkdir -p "$desktop"
# A copy through Windows or a USB stick drops the executable bits.
# Restore them here; on a FAT stick they cannot be kept, and the tests then
# run from copies (tools/renga-test.sh).
restore_bits() {
	if chmod +x "$kit"/*.sh "$kit"/tools/*.sh "$kit"/bin/* 2>/dev/null \
			&& [ -x "$kit/tools/renga-test.sh" ]; then
		echo "Restored the kit's executable bits (a USB copy drops them)."
	else
		echo "This folder does not keep executable bits (a USB stick?): the"
		echo "test programs run from copies. Copying the kit to the Home"
		echo "folder first is better."
	fi
}

main() {
	echo "Quasar test kit $(head -1 "$kit/KIT-VERSION")"
	restore_bits
	local setupPkg driverPkg
	setupPkg="$(ls "$kit"/packages/quasar_setup-*.hpkg 2>/dev/null | head -1)"
	driverPkg="$(ls "$kit"/packages/quasar-*.hpkg 2>/dev/null | head -1)"
	if [ -z "$setupPkg" ] || [ -z "$driverPkg" ]; then
		echo "The kit's packages folder is incomplete; copy the whole kit again."
		return 1
	fi

	echo
	echo "Step 1 of 3: Quasar Setup ($(basename "$setupPkg"))"
	# pkgman refuses to install a package that is already installed: an
	# identical one is kept, another build of it is replaced.
	local installed
	installed="$(finddir B_USER_PACKAGES_DIRECTORY)/$(basename "$setupPkg")"
	if [ -f "$installed" ] && cmp -s "$installed" "$setupPkg"; then
		echo "Already installed."
	else
		[ -f "$installed" ] && pkgman uninstall -H -y quasar_setup
		pkgman install -H -y "$setupPkg" || {
			echo "Installing Quasar Setup failed; nothing else was changed."
			return 1
		}
	fi
	local setup
	setup="$(finddir B_USER_BIN_DIRECTORY 2>/dev/null)/quasar-setup"
	[ -x "$setup" ] || setup="$(command -v quasar-setup || true)"
	if [ -z "$setup" ] || [ ! -x "$setup" ]; then
		echo "quasar-setup is not where the package puts it; nothing else was changed."
		return 1
	fi

	echo
	echo "Step 2 of 3: the driver's detailed log for this test"
	local settings="$HOME/config/settings/kernel/drivers/nvidia_gsp"
	if [ -e "$settings" ]; then
		echo "Kept the existing $settings."
	else
		mkdir -p "$(dirname "$settings")"
		printf '# Quasar driver settings (made by the Quasar test kit).\n# Remove "verbose true" for a quiet syslog.\nverbose true\n' >"$settings"
		touch "$HOME/config/settings/quasar-kit-made-driver-settings"
		echo "Made $settings (verbose log on; uninstall.sh removes it)."
	fi

	echo
	echo "Step 3 of 3: the driver ($(basename "$driverPkg"))"
	"$setup" detect
	"$setup" install --yes "$driverPkg"
	local status=$?
	echo
	case $status in
		0) echo "Installed. Restart Renga now, then run: bash test.sh" ;;
		2) echo "Not installed: Quasar Setup found no supported NVIDIA GPU (see above)." ;;
		4) echo "Not installed: refused (see above)." ;;
		*) echo "Installing the driver failed (exit $status); Quasar Setup undid its steps." ;;
	esac
	return $status
}

main 2>&1 | tee "$log"
status=${PIPESTATUS[0]}
echo "(This output is also on the Desktop: $(basename "$log"))"
exit "$status"
