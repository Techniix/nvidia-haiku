#!/bin/sh
# Build and run the fence-queue host test against
# nvidia_gsp/nvidia-modeset/FenceQueue.h (the header is used as is).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
base="$(dirname "$(dirname "$here")")"
work="$here/build.$(getarch 2>/dev/null || uname -m)"
mkdir -p "$work"
${CXX:-c++} -std=c++17 -g -Wall -Wextra ${SANITIZE:-} \
	-I"$base/nvidia_gsp/nvidia-modeset" \
	-o "$work/fence-queue-test" "$here/fence-queue-test.cpp"
"$work/fence-queue-test"
