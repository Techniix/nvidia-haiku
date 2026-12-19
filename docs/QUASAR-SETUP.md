# Quasar Setup

The maintainer's direction M-36 (2026-12-19, Renga's `QUASAR.md` on
`batch/21-gpu-interfaces`): Quasar must feel official and polished by the
end of the GPU phase. Quasar owns its package, the installer app, its
verification and the Graphics settings. Renga owns detection in its own
tools, driver choice, delivery through Renga Depot and RengaPorts, and the
Renga installer and first-boot hooks.

This file is the plan and the state. Status labels as in `RENGA-STATUS.md`.

## The parts

### Two packages

- **`quasar_setup`**: the app (`Quasar Setup`), the command line
  `quasar-setup`, and the list of supported GPUs. It is small, needs no
  GPU and is installed first: by Renga Depot, Welcome, Devices and
  drivers, or the image's local repository.
- **`quasar`**: the driver package as today (kernel driver, accelerant,
  NVK, RengaWsi, GSP firmware, Graphics preferences, SDK). Setup installs,
  repairs and removes it. Removing Setup itself is Renga Depot's job.

### What Setup does (M-36 item 2)

| Step | What | State |
| --- | --- | --- |
| a. Detect | NVIDIA display controllers from the PCI bus (`listdev`, as Renga's Welcome reads it), matched by device ID against the supported list generated from NVIDIA's README of the open modules (`open-gpu-kernel-modules/README.md`, "Compatible GPUs", the same release as the firmware). Shows the model; refuses an unsupported card with the reason (older than Turing: the open modules and GSP need Turing or newer); never installs without a supported GPU | Not started |
| b. Clean up | Finds older Quasar and Nebula packages, non-packaged copies (the list in `tools/install.sh`), stray Vulkan ICD and EGL vendor files, `VK_DRIVER_FILES` in `UserSetupEnvironment`, and Haiku's own `nvidia` driver and accelerant for the card. Shows what it found. Old Quasar or Nebula files go into a dated backup folder; system files are never deleted: Haiku's driver is set aside through driver choice (R-27 a) | Not started |
| c. Install | `quasar` through the package kit (home packages, as `tools/install-package.sh` does), after a restore point (package_daemon makes one; R-27 c asks for a reason line) | Not started |
| d. Verify | Now and after the restart: driver attached, GSP booted, accelerant and modes, NVK enumerates (a `vulkaninfo`-style summary), GL through Zink on NVK, a short render test, no driver errors in the syslog. A pass/fail report, saved for Renga Doctor (R-27 b) | Not started |
| e. Roll back | When verification fails after the restart: driver choice's switch-verify-revert with `quasar-setup verify --after-restart` as its verifier (R-27 a); keeps the report and says what to send | Waiting on R-27 |
| f. Repair and remove | Reinstall the same version; remove `quasar` and every file Setup put down (settings only on request); a test checks nothing is left | Not started |
| g. Command line | `quasar-setup detect\|scan\|install\|verify\|repair\|remove`; exit codes proposed in R-27 | Not started |

### Look and feel (M-36 item 1)

- An HVIF icon for Setup in the Renga style, made like the Graphics
  preferences' icon (`tools/make-graphics-icon.py`): Renga and Quasar
  shapes only.
- The name "Quasar, graphics driver for NVIDIA GPUs" in the package
  summaries, Setup, About, the Graphics preferences and the README.
- Version and build in About (Setup and Graphics preferences), in what
  Devices and drivers and Renga Doctor read, and release notes in the
  package.
- No NVIDIA logos, trademark artwork or styling. NVIDIA is named only to
  say which GPUs are supported.
- About, Setup and the package carry: "NVIDIA and GeForce are trademarks
  of NVIDIA Corporation. Quasar is an independent project, not affiliated
  with or endorsed by NVIDIA."
- The licences of the open kernel modules (MIT and GPL-2.0 parts, as
  `COPYING` says) and of the GSP firmware are installed with the package
  and shown in About. **Open:** the repository has no licence text for
  `firmware/570.133.07/gsp_*.bin`, and the package declares only MIT and
  GPL v2. Where the files came from and the licence that came with them
  must be found and recorded (`docs/THIRD-PARTY-IMPORTS.md`) before the
  package is published. Until then nothing is claimed about it.

### Tests (M-36 item 4)

In the build VM (QEMU; no NVIDIA GPU there), with a stubbed GPU: Setup's
detection reads a fake `listdev`, and verification's checks are replaced
by stand-ins. Covered: install, verify, repair, remove, cleanup of a fake
old install (Nebula package, non-packaged copies), a forced verification
failure that rolls back (once R-27 exists), and nothing left after
remove. The supported-list generator and the scan rules are also
host-tested. The real verification goes into the RTX 5070 run
(`HANDOVER-LOCAL.md`).

## Order of work

1. Supported list (generator from the README, host test), detection and
   the scan, with `quasar-setup detect|scan` and host tests on a fake root.
2. Install, repair and remove through the package kit, with backups;
   QEMU tests with stub packages.
3. Verification: the checks `renga-test.sh` already has (gpu-report,
   display-report, the Vulkan and EGL renderer checks, the driver lines),
   as library code with a report.
4. The window: the steps above as pages, About with the notice and
   licences, the icon; Graphics preferences gets an "Open Quasar Setup"
   button.
5. Packaging: `quasar_setup` beside `quasar` in `tools/make-package.sh`
   and the RengaPorts recipe.
6. Rollback and the Renga Doctor report, once R-27 is answered.
