#!/bin/bash
# Builds quasar-<version>-x86_64.hpkg, a Haiku package with everything the
# NVIDIA driver needs:
#
#   kernel driver and NVKMS module     add-ons/kernel/drivers
#   accelerant                         add-ons/accelerants
#   NVK Vulkan driver                  add-ons/vulkan/icd.d
#   Vulkan window-system layer         add-ons/vulkan/implicit_layer.d
#   (OpenGL comes from Renga's mesa package: Zink on NVK, R-20)
#   GSP firmware                       data/firmware/nvidia/<version>
#   Graphics preferences               preferences/Graphics
#   Media Kit video back end "nvk"     add-ons/media/video_accelerators
#     (when Build.sh found ffmpeg6_devel)
#
#   tools/make-package.sh [--revision N] [--output DIR]
#   tools/make-package.sh --stage DIR
#   tools/make-package.sh --setup [--revision N] [--output DIR]
#
# --setup builds quasar_setup-<version>-x86_64.hpkg instead: Quasar Setup
# (docs/QUASAR-SETUP.md), the window and the quasar-setup command, which
# install, verify, repair and remove the quasar package. It has the
# driver's version, as the recipe's subpackage does (Setup's supported list
# is that release's); Setup's own version is in its About window.
#
# --stage copies the package's files into DIR (created if needed; files
# already there are kept) instead of creating the package, and prints the
# requires it would have: for a HaikuPorter recipe's INSTALL(), with its
# install prefix as DIR, so the recipe gets the same layout.
#
# Inputs: install.<arch> from Build.sh and firmware/<version>.
# Debug information is stripped. The package conflicts with "nebula", the
# original Nebula package, so the two are never active together; install it
# with tools/install-package.sh, which handles that.
#
# Environment: NVIDIA_HAIKU_SRC (default install.<arch>), DEPS_DIR,
# PACKAGE_TOOL (default "package"), STRIP (default "strip").
set -euo pipefail

revision=1
setupPackage=0
outDir=""
stageOut=""
while [ $# -gt 0 ]; do
	case "$1" in
		--revision) revision="$2"; shift 2 ;;
		--output) outDir="$2"; shift 2 ;;
		--stage) stageOut="$2"; shift 2 ;;
		--setup) setupPackage=1; shift ;;
		-h|--help) sed -n '2,35p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "unknown option: $1 (try --help)" >&2; exit 2 ;;
	esac
done

here="$(cd "$(dirname "$0")/.." && pwd)"
arch="$(getarch 2>/dev/null || uname -m)"
src="${NVIDIA_HAIKU_SRC:-$here/install.$arch}"
deps="${DEPS_DIR:-$here/deps.$arch}/install"
outDir="${outDir:-$here}"
packageTool="${PACKAGE_TOOL:-package}"
strip="${STRIP:-strip}"
name=quasar

die() { echo "make-package: $*" >&2; exit 1; }
note() { echo "  $*"; }

if [ -f "$here/VERSION" ]; then
	version="$(tr -d '[:space:]' < "$here/VERSION")"
else
	version="$(sed -n 's/^NVIDIA_VERSION *= *//p' "$here/open-gpu-kernel-modules/version.mk" 2>/dev/null | tr -d '[:space:]')"
fi
[ -n "$version" ] || die "can't tell the NVIDIA version"
fw="$here/firmware/$version"
driverVersion="$version"
if [ $setupPackage = 1 ]; then
	name=quasar_setup
else
	for f in gsp_ga10x.bin gsp_tu10x.bin; do [ -s "$fw/$f" ] || die "missing $fw/$f"; done
fi
[ -d "$src" ] || die "no build at $src (run Build.sh)"
[ -n "$stageOut" ] || command -v "$packageTool" >/dev/null || die "'$packageTool' not found (it is part of Haiku)"

stage="$(mktemp -d "${TMPDIR:-/tmp}/quasar-stage.XXXX")"
trap 'rm -rf "$stage"' EXIT
put() {   # put <source> <destination relative to the package root>
	[ -e "$1" ] || die "missing $1"
	mkdir -p "$stage/$(dirname "$2")"
	cp -P "$1" "$stage/$2"
}
link() {  # link <target> <link path relative to the package root>
	mkdir -p "$stage/$(dirname "$2")"
	ln -s "$1" "$stage/$2"
}

echo "Packaging $name $version-$revision from $src"

if [ $setupPackage = 1 ]; then
# --- quasar_setup ---------------------------------------------------------
put "$src/bin/quasar-setup" bin/quasar-setup
put "$src/apps/Quasar Setup" "apps/Quasar Setup"
if command -v mimeset >/dev/null 2>&1; then
	mimeset -f "$stage/apps/Quasar Setup"
fi
link "../../../../apps/Quasar Setup" "data/deskbar/menu/Applications/Quasar Setup"
for catalog in "$src"/data/locale/catalogs/x-vnd.Quasar-Setup/*.catalog; do
	[ -e "$catalog" ] || continue
	put "$catalog" "data/locale/catalogs/x-vnd.Quasar-Setup/$(basename "$catalog")"
done
note "quasar-setup, Quasar Setup (for the quasar package $driverVersion)"
else
# --- quasar ---------------------------------------------------------------

# Kernel side and accelerant.
put "$src/add-ons/kernel/drivers/bin/nvidia_gsp" add-ons/kernel/drivers/bin/nvidia_gsp
put "$src/add-ons/kernel/drivers/bin/nvidia_gsp_modeset" add-ons/kernel/drivers/bin/nvidia_gsp_modeset
link ../../bin/nvidia_gsp add-ons/kernel/drivers/dev/graphics/nvidia_gsp
link ../bin/nvidia_gsp_modeset add-ons/kernel/drivers/dev/nvidia_gsp_modeset
put "$src/add-ons/accelerants/nvidia_gsp.accelerant" add-ons/accelerants/nvidia_gsp.accelerant
for f in gsp_ga10x.bin gsp_tu10x.bin; do put "$fw/$f" "data/firmware/nvidia/$version/$f"; done
note "kernel driver, accelerant, firmware $version"

# NVK, next to its manifest as Haiku's own Vulkan drivers are, so the
# manifest needs no absolute path. Mesa 26 installs NVK and its manifest in
# add-ons/vulkan/icd.d on Haiku; Mesa 25.3 used lib/ and data/vulkan/icd.d.
# An install directory that has seen both keeps a stale copy of the other, so
# take whichever library is newer, and the manifest that goes with it.
nvkNew="$src/add-ons/vulkan/icd.d/libvulkan_nouveau.so"
nvkOld="$src/lib/libvulkan_nouveau.so"
if [ -e "$nvkNew" ] && ! [ "$nvkOld" -nt "$nvkNew" ]; then
	nvk="$nvkNew"
	icd="$(ls "$src"/add-ons/vulkan/icd.d/nouveau_icd.*.json 2>/dev/null | head -1 || true)"
else
	nvk="$nvkOld"
	icd="$(ls "$src"/data/vulkan/icd.d/nouveau_icd.*.json "$src"/share/vulkan/icd.d/nouveau_icd.*.json 2>/dev/null | head -1 || true)"
fi
put "$nvk" add-ons/vulkan/icd.d/libvulkan_nouveau.so
[ -n "$icd" ] || die "NVK manifest (nouveau_icd.*.json) not found in $src"
nvkMesa="$(strings "$nvk" 2>/dev/null | grep -m1 -oE 'Mesa [0-9]+\.[0-9]+\.[0-9]+[^ ]*' || true)"
note "NVK from ${nvk#$src/} (${nvkMesa:-Mesa version unknown})"
mkdir -p "$stage/add-ons/vulkan/icd.d"
sed -E 's#"library_path": *"[^"]*"#"library_path": "./libvulkan_nouveau.so"#' "$icd" \
	> "$stage/add-ons/vulkan/icd.d/$(basename "$icd")"
note "NVK"

# One window-system layer: RengaWsi, or VideoStreamsWsi when Build.sh was
# run with QUASAR_WSI=videostreams. Never both (they claim the same entry
# points). A stale build of the other one in $src is ignored.
layerDir="$src/add-ons/vulkan/implicit_layer.d"
if [ "${QUASAR_WSI:-renga}" = videostreams ]; then
	wsiLayer=VideoStreamsWsi
else
	wsiLayer=RengaWsi
fi
for f in "$wsiLayer.so" "$wsiLayer.json"; do
	put "$layerDir/$f" "add-ons/vulkan/implicit_layer.d/$f"
done
note "Vulkan window-system layer ($wsiLayer)"

# The Graphics preferences (GPU information and the driver's settings).
put "$src/preferences/Graphics" preferences/Graphics
# Its signature and icon as attributes, from its resources: cp leaves the
# attributes behind, and Tracker and the package show the icon from them.
if command -v mimeset >/dev/null 2>&1; then
	mimeset -f "$stage/preferences/Graphics"
fi
link ../../../../preferences/Graphics data/deskbar/menu/Preferences/Graphics
note "Graphics preferences"
# Its translations, when the build compiled any (catalog_languages in
# GraphicsPrefs/meson_options.txt).
for catalog in "$src"/data/locale/catalogs/x-vnd.Quasar-GraphicsPrefs/*.catalog; do
	[ -e "$catalog" ] || continue
	put "$catalog" "data/locale/catalogs/x-vnd.Quasar-GraphicsPrefs/$(basename "$catalog")"
done

# The Media Kit's hardware video back end (NVK's Vulkan Video through
# FFmpeg). Optional: Build.sh skips it without ffmpeg6_devel.
if [ -e "$src/add-ons/media/video_accelerators/nvk.so" ]; then
	put "$src/add-ons/media/video_accelerators/nvk.so" \
		add-ons/media/video_accelerators/nvk.so
	note "Media Kit video back end (nvk)"
fi

# quasar-gl-check, OpenGL through Zink on NVK and a render test, which
# Quasar Setup's verify runs: here, with the driver and Mesa, not in
# quasar_setup.
put "$src/bin/quasar-gl-check" bin/quasar-gl-check
# quasar-vk-check, Vulkan finds NVK, for the same verify (Renga has no
# vulkaninfo, R-29). Built where the Vulkan headers are.
if [ -e "$src/bin/quasar-vk-check" ]; then
	put "$src/bin/quasar-vk-check" bin/quasar-vk-check
	note "Vulkan check for Quasar Setup (quasar-vk-check)"
fi

# ModesetTool, the upstream driver's mode-setting test, for setting modes
# by hand while testing: installed, but not in the Deskbar's menu. It sets
# a mode without asking to keep it (a mode the monitor cannot show leaves
# the screen dark), offers colour spaces the driver does not, and is not
# translated; Renga's Displays page is the one for users (RENGA-STATUS
# Q-M4).
if [ -e "$src/apps/Nebula/ModesetTool" ]; then
	put "$src/apps/Nebula/ModesetTool" apps/Quasar/ModesetTool
fi
fi	# quasar

# No OpenGL here: Renga's mesa package provides it (Zink on NVK through the
# Vulkan loader, R-20). A libEGL_mesa or Mesa library left in $src by an old
# Zink build is not packaged.

# Strip debug information from every Haiku ELF file (not symbols, which the
# kernel and dynamic loader need). The GSP firmware is ELF too, but for the
# GPU's own processor, and must stay byte-for-byte as NVIDIA ships it.
# strip rewrites the ELF part and drops the resources Haiku appends to it
# (signature, version, icon, name): a program's are copied back from the
# unstripped file with xres, and its attributes made again from them.
stripped=0
resourcesKept=0
unstripped="$(mktemp "${TMPDIR:-/tmp}/quasar-unstripped.XXXX")"
while IFS= read -r -d '' f; do
	if head -c 4 "$f" | grep -q $'\x7fELF'; then
		cp "$f" "$unstripped"
		"$strip" --strip-debug "$f"
		stripped=$((stripped + 1))
		if command -v xres >/dev/null 2>&1 \
				&& [ "$(listres "$unstripped" 2>/dev/null | awk '/bytes total/ {print $1}')" != 0 ] \
				&& listres "$unstripped" >/dev/null 2>&1; then
			xres -o "$f" "$unstripped"
			command -v mimeset >/dev/null 2>&1 && mimeset -f "$f"
			resourcesKept=$((resourcesKept + 1))
		fi
	fi
done < <(find "$stage" -path "$stage/data/firmware" -prune -o -type f -print0)
rm -f "$unstripped"
note "stripped debug info from $stripped files (resources kept in $resourcesKept)"

# requires: every shared library the package's binaries name (NEEDED) that
# the package does not carry itself, plus the libraries that are opened at
# run time rather than linked. Taken from the binaries instead of a list, so
# the package installs on a fresh image: the hand-written list it replaces
# named SPIRV-Tools, which is linked statically and has no package in the
# repositories, and missed libelf, which NVK links. With the right
# requires, "pkgman install quasar-....hpkg" fetches whatever is missing.
objdump="${OBJDUMP:-objdump}"
command -v "$objdump" >/dev/null || die "'$objdump' not found (binutils)"
# Libraries in Haiku's own "haiku" package.
haikuLibs=" libroot libbe libnetwork libbsd libgnu libtracker libmedia libtranslation libdevice libpackage libtextencoding libgame libgame _KERNEL_ "
declare -A carried=()
declare -A neededLibs=()
while IFS= read -r -d '' f; do
	head -c 4 "$f" | grep -q $'\x7fELF' || continue
	carried["$(basename "$f")"]=1
	soname="$("$objdump" -p "$f" 2>/dev/null | awk '$1 == "SONAME" {print $2}')"
	[ -n "$soname" ] && carried["$soname"]=1
	while read -r lib; do
		# Kernel add-ons are linked against _KERNEL_ by path, so their
		# NEEDED entry is a path (/boot/system/develop/lib/_KERNEL_).
		neededLibs["${lib##*/}"]=1
	done < <("$objdump" -p "$f" 2>/dev/null | awk '$1 == "NEEDED" {print $2}')
done < <(find "$stage" -path "$stage/data/firmware" -prune -o \( -type f -o -type l \) -print0)
requires=("haiku")
for lib in "${!neededLibs[@]}"; do
	[ -n "${carried[$lib]:-}" ] && continue
	base="${lib%%.so*}"
	case "$haikuLibs" in *" $base "*) continue ;; esac
	# Haiku's provides spell a soname's dashes as underscores:
	# libwayland-client.so.0 is lib:libwayland_client.
	requires+=("lib:${base//-/_}")
done
# Opened at run time: the Vulkan loader loads NVK and the window-system
# layer. OpenGL on NVIDIA is Renga's Zink, from its mesa package 26.3.0 or
# newer (R-20).
if [ $setupPackage = 0 ]; then
	requires+=("lib:libvulkan" "mesa >= 26.3.0")
fi
mapfile -t requires < <(printf '%s\n' "${requires[@]}" | sort -u)
note "requires: ${requires[*]}"
# Only the package's own name: every library it carries is its own (NVK, the
# layer, the accelerant), so nothing shadows a Renga package's lib: provides,
# which the package guard (M-4) refuses.
provides=("$name = $version")

if [ -n "$stageOut" ]; then
	mkdir -p "$stageOut"
	cp -a "$stage"/. "$stageOut"/
	echo
	echo "Staged into $stageOut. For the recipe's REQUIRES:"
	printf '\t%s\n' "${requires[@]}"
	exit 0
fi

# HaikuPorter refuses a summary that starts with the package name; with
# the name in front, as pkgman shows it, it reads "quasar - Graphics driver
# for NVIDIA GPUs". Same summaries as the recipe.
notice="NVIDIA and GeForce are trademarks of NVIDIA Corporation. Quasar is an independent project, not affiliated with or endorsed by NVIDIA."
if [ $setupPackage = 1 ]; then
cat > "$stage/.PackageInfo" <<-EOF
	name			$name
	version			$version-$revision
	architecture	$arch
	summary			"Installs, verifies, repairs and removes Quasar"
	description		"Quasar Setup installs Quasar, graphics driver for NVIDIA GPUs, after checking the graphics card against the GPUs that NVIDIA's open kernel modules $driverVersion support. It moves what earlier drivers left into a backup, installs the quasar package, verifies the driver now and after the restart, and repairs or removes it, leaving no files behind. A window (Applications) and the quasar-setup command. $notice"
	packager		"Techniix <Techniix@users.noreply.github.com>"
	vendor			"Techniix"
	copyrights		{
		"2026 Quasar contributors"
	}
	licenses		{
		"MIT"
	}
	urls			{
		"https://github.com/Techniix/nvidia-haiku"
	}
	provides		{
$(for p in "${provides[@]}"; do printf '\t\t%s\n' "$p"; done)
		cmd:quasar_setup
	}
	requires		{
$(for r in "${requires[@]}"; do printf '\t\t%s\n' "$r"; done)
	}
EOF
else
copyright="2024-2026 X547 (nvidia-haiku)"
cat > "$stage/.PackageInfo" <<-EOF
	name			$name
	version			$version-$revision
	architecture	$arch
	summary			"Graphics driver for NVIDIA GPUs"
	description		"Quasar, graphics driver for NVIDIA GPUs: hardware-accelerated graphics for NVIDIA GPUs with GSP firmware (Turing and newer), built on NVIDIA's open GPU kernel modules $version and X547's nvidia-haiku (Nebula). Contains the nvidia_gsp kernel driver and accelerant, Mesa's NVK Vulkan driver beside Renga's Mesa, the Renga window-system layer and NVIDIA's GSP firmware. OpenGL runs on it through Zink in Renga's mesa package. Tested on a GeForce RTX 5070. Install it with Quasar Setup (quasar_setup). $notice"
	packager		"Techniix <Techniix@users.noreply.github.com>"
	vendor			"Techniix"
	copyrights		{
		"$copyright"
		"NVIDIA Corporation"
		"The Mesa contributors"
	}
	licenses		{
		"MIT"
		"GNU GPL v2"
	}
	urls			{
		"https://github.com/Techniix/nvidia-haiku"
	}
	provides		{
$(for p in "${provides[@]}"; do printf '\t\t%s\n' "$p"; done)
	}
	requires		{
$(for r in "${requires[@]}"; do printf '\t\t%s\n' "$r"; done)
	}
	conflicts		{
		nebula
	}
EOF
fi

pkg="$outDir/$name-$version-$revision-$arch.hpkg"
rm -f "$pkg"
(cd "$stage" && "$packageTool" create -q "$pkg")
echo
echo "Created $pkg ($(du -h "$pkg" | cut -f1))"
if [ $setupPackage = 1 ]; then
	echo "Install it with pkgman install $pkg, then run Quasar Setup"
else
	echo "Install it with quasar-setup install $pkg (or tools/install-package.sh)"
fi
