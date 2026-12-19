# nvidia-haiku

> **This is Techniix's fork of [X547/nvidia-haiku](https://github.com/X547/nvidia-haiku)**, used to bring up the GeForce RTX 5070 (Blackwell).
> **`rtx5070-event-sync`** (default, recommended) builds NVK from X547's `nvrm-event-sync-r4` Mesa branch (Mesa 26.2.2): submissions no longer wait for the GPU to finish. Fixes for the kernel driver, NVK and the window-system layer are included; NVK and VideoStreamsWsi fixes are applied from `tools/patches/`. Runs OpenCE through Zink on an RTX 5070 without freezes. See [docs/event-sync.md](docs/event-sync.md) for what changed, why, and what is still open.
> Other branches: `rtx5070-dev` (the older Mesa 25.3 NVK, which waits for the GPU after every submit; the known-good fallback), `test-a-570.86.16` (X547's 570.86.16 plus the fixes), `x547/rtx5070-v2` (the RTX 5070 bring-up as a clean series for upstream; `x547/rtx5070` is an older ordering), and `x547/version-check` (the kernel fixes event-sync NVK needs, on X547's `master`).
> Prebuilt test builds are on the [Releases](https://github.com/Techniix/nvidia-haiku/releases) page.
> NVK and NVIDIA-tree changes live in [Techniix/mesa](https://github.com/Techniix/mesa) (`rtx5070-dev`) and [Techniix/open-gpu-kernel-modules](https://github.com/Techniix/open-gpu-kernel-modules) (`570.133.07-haiku`).

> **Branch `renga`** targets Renga (`Techniix/haiku`, `ce/main`) only and may not build or run on stock Haiku. Start with [docs/RENGA-STATUS.md](docs/RENGA-STATUS.md) (what is tested, built or only written), [docs/RENGA-REQUESTS.md](docs/RENGA-REQUESTS.md) (what the driver needs from Renga) and [docs/APP-INTEGRATION.md](docs/APP-INTEGRATION.md). On this branch `mesa-nvk` is the `renga-26.3` branch of [Techniix/mesa](https://github.com/Techniix/mesa) (Mesa 26.3), with no patch step. Hardware video: [docs/VIDEO.md](docs/VIDEO.md). A test session on the hardware is described in [docs/RENGA-TESTING.md](docs/RENGA-TESTING.md).

A hardware-accelerated graphics driver for NVIDIA GPUs on [Haiku](https://www.haiku-os.org), built on NVIDIA's [open GPU kernel modules](https://github.com/NVIDIA/open-gpu-kernel-modules). It provides modesetting and Vulkan through Mesa's NVK. OpenGL runs on it through Zink from Renga's own Mesa package.

It targets GPUs that run NVIDIA's GSP firmware: Turing and newer.

## How it fits together

| Layer | Component | Role |
| --- | --- | --- |
| Kernel | `nvidia_gsp` | Haiku kernel driver. Hosts NVIDIA's Resource Manager (`nv-kernel.o`), which boots the GPU's GSP firmware and manages memory, channels and interrupts. Publishes `/dev/graphics/nvidia<N>` and `/dev/nvidiactl`, and on Renga a DRM render node `/dev/dri/renderD<128+N>` per GPU for Linux programs. |
| Kernel | `nvidia_gsp_modeset` | Hosts NVIDIA's NVKMS (`nv-modeset-kernel.o`) for display. Binds only to an `nvidia_gsp` built from the same NVIDIA release. |
| User | `nvidia_gsp.accelerant` | app_server accelerant: modes, EDID and the hardware cursor through NVKMS ([docs/hardware-cursor.md](docs/hardware-cursor.md)). |
| User | Mesa NVK (`mesa-nvk`) | Vulkan driver, with a backend that talks to NVIDIA's RM instead of nouveau. |
| System | Renga's `mesa` (26.3.0 or newer) | Not part of Quasar: OpenGL through Zink, which runs on NVK through the Vulkan loader. |
| User | `RengaWsi` | Vulkan window-system layer for Renga (an implicit layer, until Renga's native surface exists). |
| SDK | `nvrm_sdk`, `nvrm_cpp_sdk` | NVIDIA headers and RM/NVKMS ioctl wrappers for the user-space components. |

The Haiku glue between NVIDIA's code and the Haiku kernel lives in `nvidia_gsp/nvidia/os-haiku.cpp`. Interfaces not implemented yet are listed in `nvidia_gsp/nvidia/stubs.c`, where they `panic()` if reached.

## Versions

The NVIDIA tree is the `open-gpu-kernel-modules` submodule. Its release number must match three other things:

- the GSP firmware in `firmware/<version>/`, which RM checks at boot;
- the driver's module name and firmware path, both taken from `NV_VERSION_STRING`;
- the user-space builds: RM rejects clients built against a different release, so rebuild NVK and Zink after changing it.

| NVIDIA release | Notes |
| --- | --- |
| 570.86.16 | Original base. Its device table lists GeForce RTX 5090, 5090 D and 5080 among Blackwell cards. |
| 570.133.07 | First release listing the GeForce RTX 5070 (`10DE:2F04`). Same OS-interface prototypes as 570.86.16. |

## Building

Build natively on Haiku x86_64 with `meson`, `ninja`, GCC and Haiku's private kernel headers under `/boot/system/develop/headers/private`. The Mesa builds also need libclc, SPIRV-LLVM-Translator and SPIRV-Tools (see the paths in `Build.sh`); libclc is not in HaikuPorts. On Renga, `tools/renga-setup.sh` checks for all of it (and FFmpeg's development files for the Media Kit video back end), installs what `pkgman` has and builds the rest into `deps.<arch>`; `--check` only reports.

```sh
git clone --recursive <this repository>
cd nvidia-haiku
./Build.sh
```

`Build.sh` first builds NVIDIA's `nv-kernel.o` and `nv-modeset-kernel.o` with NVIDIA's Makefiles. It then links the NVIDIA tree where `nvrm_sdk` and NVK expect it, and builds each project with meson into `install.<arch>`. Projects may sit at the repository root or under `source/`; missing ones are skipped.

Options: `JOBS=<n>` sets parallelism, `NV_MAKE_ARGS` passes extra flags to NVIDIA's Makefiles, and `SKIP_NVIDIA_OBJECTS=1` reuses already-built objects.

After changing the NVIDIA release, delete `build.<arch>`, `install.<arch>` and the NVIDIA `_out` directories before rebuilding.

## The quasar package

`quasar` is a Haiku package with everything the driver needs, built from this repository: the kernel driver, accelerant, NVK, the Vulkan window-system layer and the GSP firmware. It requires Renga's `mesa` package (26.3.0 or newer) for OpenGL and never ships Mesa, libglvnd or an EGL vendor library of its own, which Renga's package guard would refuse. It replaces X547's `nebula` package, so one copy of each driver is active. It installs into your home packages, so **Disable user add-ons** at boot still skips it.

```sh
./Build.sh                    # optimised build (-O2, assertions off); DEBUG_BUILD=1 for -O0
tools/make-package.sh         # creates quasar-<version>-<revision>-x86_64.hpkg
tools/install-package.sh --check
tools/install-package.sh      # then reboot
```

`install-package.sh` does the following:

1. Moves earlier non-packaged copies of the driver aside (`tools/install.sh --clean-only`).
2. Keeps a copy of the `nebula` package and uninstalls it.
3. Installs quasar with `pkgman install --home`, which also fetches the libraries it requires. If that fails, it reinstalls `nebula`.

It refuses to replace a `nebula` that provides OpenGL with a quasar built without Zink, unless given `--without-opengl`.

To undo: `tools/uninstall-package.sh --restore-nebula`, then reboot.

`make-package.sh` strips debug information from every binary except the GSP firmware, which is ELF for the GPU's own processor and must stay as NVIDIA ships it. It also places NVK's Vulkan manifest next to its library, so it needs no absolute path. No EGL vendor manifest or library is packaged: OpenGL is Renga's Zink.

## Quasar Setup

On Renga, Quasar Setup (the `quasar_setup` package, `tools/make-package.sh --setup`) installs and looks after the quasar package. It is under Applications, and the Graphics preferences open it. On the command line it is `quasar-setup`:

```sh
quasar-setup detect                  # the NVIDIA cards and whether Quasar supports them
quasar-setup scan                    # what earlier drivers left behind
quasar-setup install quasar-....hpkg # backs up the leftovers, installs, undoes it all on failure
quasar-setup verify                  # driver, firmware, accelerant, NVK, GL through Zink, a render test
quasar-setup repair                  # reinstalls the installed package
quasar-setup remove                  # uninstalls; keeps settings and backups unless
                                     # given --settings / --backups, and lists them
```

It checks the card against the GPUs NVIDIA's open kernel modules support before installing, and `verify --after-restart` is strict. What it does and why: [docs/QUASAR-SETUP.md](docs/QUASAR-SETUP.md).

## Testing on the hardware

`tools/renga-test.sh` runs a whole test session on a Renga machine with the GPU: `setup` once, `build` (build, package, install), reboot, then `run`, which runs every GPU test on NVK only and packs a report with a `summary.txt`; `collect` gathers the logs after a freeze. `docs/HANDOVER-LOCAL.md` ("Building and testing") has the details.

## Installing without a package

After `Build.sh`, or from an unpacked release:

```sh
tools/install.sh --check   # shows what it would change; changes nothing
tools/install.sh           # installs, after asking
```

The installer:

- checks for Haiku x86_64, an NVIDIA GPU, the build, its firmware and checksums, and the libraries NVK links against. It offers to fetch missing libraries with `pkgman`;
- finds earlier copies of the driver in either `non-packaged` folder (a previous install, a test install, hand-copied files, old firmware) and moves them into `~/nvidia-haiku-backups/<date>`. Nothing is deleted except the files of its own previous install;
- installs the kernel driver, accelerant, NVK, the Vulkan window-system layer and the GSP firmware into `~/config/non-packaged`, recording each file in `~/config/settings/nvidia-haiku/manifest`;
- if a package also installs an NVK (for example `nebula`), sets `VK_DRIVER_FILES` in `~/config/settings/boot/UserSetupEnvironment`, so every application uses this build after a reboot.

It never modifies packages or `/boot/system/settings`. It stops if another package's `nvidia_gsp` kernel driver is active, since two copies would compete.

`tools/uninstall.sh` removes exactly what was installed, along with the Vulkan setting. `tools/uninstall.sh --restore` also puts back everything the installer moved aside, returning the system to how it was before the first install.

If Haiku doesn't reach the desktop, hold Space while booting and pick **Disable user add-ons** (or **Use fail-safe graphics driver**) in *Safe mode options*, then run `tools/uninstall.sh`.

The firmware search order is user non-packaged, user, system non-packaged, then system data directories. `tools/install-test.sh` is the older, minimal installer, kept for development.

## Debugging

- `grep -iE "nvidia_gsp|NVRM" /var/log/syslog` shows device detection, the firmware path loaded, and RM errors such as `RmInitAdapter failed!`.
- `[!!!] <name>: not implemented` in the log, or as a panic, names an OS-interface function from `stubs.c` that RM reached.
- `NVK_NVRM_DEBUG=1` makes NVK print the device description it uses: chipset, shader model, GPC/TPC counts, VRAM and BAR1 size.
- If an application renders garbage, check that it loads this NVK: `VK_LOADER_DEBUG=driver` prints the driver chosen. An older NVK installed system-wide (for example by the `nebula` package, in `/boot/system/add-ons/vulkan/icd.d`) can take precedence; set `VK_DRIVER_FILES` to this build's `nouveau_icd.x86_64.json` to use it alone.
- With the event-sync NVK, stuck waits report themselves on stderr (`nvk/nvrm: ...`), and `NVK_NVRM_TRACE=<file>` logs every RM call to disk. See [docs/event-sync.md](docs/event-sync.md#debugging-aids).
- The mouse pointer is a hardware cursor. If it misbehaves, put `hardware_cursor false` in `~/config/settings/kernel/drivers/nvidia_gsp` and restart app_server to get the software cursor back; see [docs/hardware-cursor.md](docs/hardware-cursor.md#turning-it-off).
- Boot-menu *Debug options* can save the previous session's syslog to `/var/log/previous_syslog`, or to a file on another volume when Haiku doesn't boot.

## Status

Experimental. Expect crashes, especially under heavy GPU load.

Tested on a GeForce RTX 5070 (`10DE:2F04`, GB205, Blackwell), November 2026:

| NVIDIA release | Boot and firmware | Vulkan device | Rendering (game, OpenGL via Zink) |
| --- | --- | --- | --- |
| 570.133.07 (`rtx5070-dev`) | Loads `570.133.07/gsp_ga10x.bin`, family gb20x | NVIDIA GeForce RTX 5070 (NVK GB205-A) | Correct |
| 570.86.16 (`test-a-570.86.16`) | Loads `570.86.16/gsp_ga10x.bin`, family gb20x | NVIDIA Graphics Device (NVK GB205-A) | Correct |

On `rtx5070-event-sync` (Mesa 26.2.2 NVK), the same card runs OpenCE through Zink without freezes; details in [docs/event-sync.md](docs/event-sync.md#status).

On GB205, RM reports shader model `0xa04`; NVK now takes SM 120 from the chip ID instead, which fixed the scattered, stretched geometry seen before. Other Turing-and-newer GPUs should work but are untested with these changes.

## Trademarks

NVIDIA and GeForce are trademarks of NVIDIA Corporation. Quasar is an independent project, not affiliated with or endorsed by NVIDIA.
