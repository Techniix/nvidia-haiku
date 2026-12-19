# Quasar's RengaPorts recipe

`x11-drivers/quasar/quasar-<version>.recipe` builds the `quasar` package
and its subpackage `quasar_setup` with HaikuPorter, for publishing in
[RengaPorts](https://github.com/Techniix/RengaPorts). It lives here until
it is submitted there. Quasar promised the recipe for after the RTX 5070
runs the full test matrix cleanly (`docs/RENGA-REQUESTS.md`), so it is not
submitted yet.

## What it builds

One package with the same 15 files `tools/make-package.sh` puts in the
`.hpkg` it builds outside HaikuPorter: the kernel driver and NVKMS module
with their `dev/` links, the accelerant, NVK with its Vulkan manifest, the
RengaWsi layer, the Media Kit back end `nvk.so`, the Graphics preferences,
ModesetTool (no Deskbar entry since 2026-12-18), the Deskbar entry for
Graphics, and the GSP firmware. `INSTALL()` runs
`tools/make-package.sh --stage "$prefix"`, so the two layouts cannot drift.

`quasar_setup` is Quasar Setup (`docs/QUASAR-SETUP.md`): `bin/quasar-setup`,
`apps/Quasar Setup`, its Deskbar entry (Applications) and its catalogs
when built. `INSTALL()` stages it with `tools/make-package.sh --setup
--stage` and moves it into the subpackage with `packageEntries setup`.
It requires only haiku and the C++ runtime, so it can be installed first
and then install the driver.

Sources, all pinned by commit or tag with checksums:

| Source | What |
| --- | --- |
| 1 | Quasar (`Techniix/nvidia-haiku`, branch `renga`) |
| 2, 3 | the submodules: `Techniix/mesa` (`renga-26.3`) and `Techniix/open-gpu-kernel-modules` |
| 4 to 7 | SPIRV-LLVM-Translator, the SPIRV-Headers commit it names, and LLVM's libclc and cmake tarballs, for NVK's internal OpenCL shaders. They are needed only during the build and no repository packages them; `tools/build-clc-deps.sh` builds them from these (`CLC_SOURCES`) |
| 8 to 13 | the Rust crates Mesa's NAK compiler takes through Meson wraps (`subprojects/*-rs.wrap`), copied into Meson's package cache, since the chroot build has no network |

## Building

On Renga with HaikuPorter installed (`pkgman install haikuporter`):

```
# haikuports.conf, passed with --config:
TREE_PATH="<a tree holding x11-drivers/quasar>"
PACKAGER="Techniix <Techniix@users.noreply.github.com>"
VENDOR="Techniix"        # RengaPorts' update-repo.sh refuses any other
TARGET_ARCHITECTURE="x86_64"

haikuporter --config=<that file> --no-source-packages -y -j6 quasar
```

HaikuPorter builds in a chroot, using the installed packages for the
build requirements; `--get-dependencies` installs the missing ones. A
tree of its own also needs a `FormatVersions` file at its root
(`RecipeFormatVersion=1`, as in HaikuPorts).

Revision 2 (Quasar `e9c7f8a`, Mesa `920f4e87`) checked 2026-12-19 in the
build VM: HaikuPorter built `quasar` and `quasar_setup` 570.133.07-2.
- `quasar`: the 15 files, `provides quasar` and `renga_package = 1`,
  conflicts `nebula`, vendor Techniix.
- `quasar_setup`: `bin/quasar-setup`, `apps/Quasar Setup` and its Deskbar
  entry; provides `quasar_setup` and `cmd:quasar_setup`; requires only
  haiku, libgcc_s and libstdc++.

HaikuPorter refuses a SUMMARY that starts with the port's name, so the
summaries leave "Quasar" out (pkgman shows "quasar - Graphics driver for
NVIDIA GPUs").

Revision 1 was checked 2026-12-17 in Quasar's build VM (QEMU, Renga `e5060875`, LLVM
21.1.8): the build completes, and the package's provides (`quasar`,
`renga_package = 1`), requires, conflicts (`nebula`) and files match
`make-package.sh`. Built from the recipe, the `vendor` came out as "Haiku
Project" because that config had no `VENDOR` line. Not installed on
hardware from this package.

## Updating it

- A new Quasar revision: set `quasarCommit` (and `mesaCommit`,
  `nvidiaCommit` if the submodules moved) and their checksums
  (`sha256sum` of each GitHub archive), and bump `REVISION`.
- Mesa wraps that change: compare `subprojects/*-rs.wrap` of the pinned
  Mesa with sources 8 to 13; a meson build without network names any
  crate it cannot find.
- A new LLVM in Renga: `llvmVersion`, a SPIRV-LLVM-Translator `v<major>.x`
  tag and the SPIRV-Headers commit in its `spirv-headers-tag.conf`.
- `REQUIRES`: what `tools/make-package.sh --stage` prints for the build,
  plus `mesa >= 26.3.0` and `lib:libvulkan`.
