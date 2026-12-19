#!/bin/sh
# Regenerates <project>/locales/en.catkeys, the English strings a window
# translates, for translators (a language's catalog is its own
# <language>.catkeys beside it; the project's meson.build compiles and
# installs the ones it lists).
#
#   tools/update-catkeys.sh [GraphicsPrefs|QuasarSetup]   (GraphicsPrefs)
#
# Runs on Haiku after Build.sh (it takes each file's flags from meson's
# compile_commands.json): preprocesses the sources with
# B_COLLECTING_CATKEYS, as Haiku's Jam rules do, and runs collectcatkeys.
#
# Copyright 2026, Quasar contributors. MIT licence.

set -eu

root="$(cd "$(dirname "$0")/.." && pwd)"
arch="${ARCH:-$(getarch 2>/dev/null || uname -m)}"
project="${1:-GraphicsPrefs}"
case "$project" in
	GraphicsPrefs) signature="x-vnd.Quasar-GraphicsPrefs" ;;
	QuasarSetup) signature="x-vnd.Quasar-Setup" ;;
	*) echo "update-catkeys: unknown project $project" >&2; exit 2 ;;
esac
buildDir="$root/build.$arch/$project"
out="$root/$project/locales/en.catkeys"
mkdir -p "$root/$project/locales"

if [ ! -f "$buildDir/compile_commands.json" ]; then
	echo "update-catkeys: $buildDir/compile_commands.json missing; run Build.sh first" >&2
	exit 1
fi

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

python3 - "$buildDir/compile_commands.json" "$root/$project" "$work" <<'PY'
import json, os, shlex, subprocess, sys

commands, sourceDir, work = sys.argv[1:]
count = 0
seen = set()
for entry in json.load(open(commands)):
    source = os.path.normpath(os.path.join(entry["directory"], entry["file"]))
    # A source built into two programs (QuasarSetup's core) once.
    if os.path.dirname(source) != sourceDir or source in seen:
        continue
    seen.add(source)
    args = shlex.split(entry["command"])
    # Same compiler and flags, but preprocess only, collecting the keys.
    pre, skip = [], False
    for arg in args:
        if skip:
            skip = False
            continue
        if arg in ("-o", "-MF", "-MQ", "-MT"):
            skip = True
            continue
        if arg in ("-c", "-MD", "-MMD") or arg == entry["file"]:
            continue
        pre.append(arg)
    target = os.path.join(work, os.path.basename(source) + ".pre")
    subprocess.run(pre + ["-E", "-P", "-DB_COLLECTING_CATKEYS", source, "-o", target],
        cwd=entry["directory"], check=True)
    count += 1
if count == 0:
    sys.exit("update-catkeys: no sources of " + sourceDir + " in " + commands)
PY

# collectcatkeys reads one file; Jam concatenates them too.
cat "$work"/*.pre > "$work/all.pre"
collectcatkeys -vw -s "$signature" -o "$out" "$work/all.pre"
echo "update-catkeys: wrote $out"
