#!/bin/bash
# Quasar hardware test kit: removes the driver and Quasar Setup.
#   bash uninstall.sh
# Works from a boot with "Disable user add-ons" too (README.txt, step 7).
# Earlier drivers that Setup moved aside are put back by it; the backups in
# ~/quasar-backups are kept.
set -u

if [ "$(uname -s)" != Haiku ]; then
	echo "Run this on Renga." >&2
	exit 1
fi
setup="$(finddir B_USER_BIN_DIRECTORY 2>/dev/null)/quasar-setup"
[ -x "$setup" ] || setup="$(command -v quasar-setup || true)"
status=0
if [ -n "$setup" ] && [ -x "$setup" ]; then
	"$setup" remove --yes
	status=$?
	[ $status = 3 ] && { echo "The driver was not installed."; status=0; }
else
	echo "Quasar Setup is not installed; removing the driver package directly."
	if pkgman uninstall -H -y quasar 2>/dev/null || pkgman uninstall -y quasar; then
		status=0
	else
		status=1
	fi
fi
# Quasar Setup itself, if remove left it.
for p in "$(finddir B_USER_PACKAGES_DIRECTORY)"/quasar_setup-*.hpkg; do
	[ -e "$p" ] && pkgman uninstall -H -y quasar_setup
done
if [ -e "$HOME/config/settings/quasar-kit-made-driver-settings" ]; then
	rm -f "$HOME/config/settings/kernel/drivers/nvidia_gsp" \
		"$HOME/config/settings/quasar-kit-made-driver-settings"
fi
echo
if [ $status = 0 ]; then
	echo "Quasar is removed. Restart Renga."
else
	echo "Removing the driver failed (exit $status); see above."
fi
exit $status
