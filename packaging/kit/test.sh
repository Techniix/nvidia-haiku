#!/bin/bash
# Quasar hardware test kit: the tests, after install.sh and a restart.
#   bash test.sh            the tests (about ten minutes)
#   bash test.sh --video    also GPU video decode, last (it can hang the
#                           machine; the report is written before it)
#   bash test.sh --risky    also the tests that froze the machine, last
#   bash test.sh --only <step>   only that step (repeat for more)
#   bash test.sh --soak <minutes>  also a long render, with the GPU's
#                           state every 10 s (time until a reset)
# Steps listed in ~/config/settings/quasar-kit-skip (one per line) are
# skipped.
# The report goes on the Desktop: quasar-report-<date>.txt, and every log
# in quasar-report-<date>.tar.gz.
kit="$(cd "$(dirname "$0")" && pwd)"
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
restore_bits
exec bash "$kit/tools/renga-test.sh" run "$@"
