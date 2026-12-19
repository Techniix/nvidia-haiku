#!/bin/bash
# Quasar hardware test kit: the tests, after install.sh and a restart.
#   bash test.sh            the tests (about ten minutes)
#   bash test.sh --video    also GPU video decode, last (it can hang the
#                           machine; the report is written before it)
# The report goes on the Desktop: quasar-report-<date>.txt, and every log
# in quasar-report-<date>.tar.gz.
kit="$(cd "$(dirname "$0")" && pwd)"
exec bash "$kit/tools/renga-test.sh" run "$@"
