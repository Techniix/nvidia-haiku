#!/bin/sh
# Host test of the accelerant's event sequence (accelerant/VblankSequence.h)
# against a model of RM's vblank counter.
#
#   tests/vblank-sequence/run.sh
#
# Set SANITIZE to compiler flags (for instance
# "-fsanitize=address,undefined -fno-sanitize-recover=undefined").
set -e
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
out="$here/build.$(uname -m)"
mkdir -p "$out"
CXX="${CXX:-c++}"
$CXX -std=c++17 -Wall -Wextra -O1 -g ${SANITIZE:-} -I"$repo/accelerant" \
	-o "$out/vblank-sequence-test" "$here/vblank-sequence-test.cpp"
"$out/vblank-sequence-test"
