# Quasar on Renga: status

Branch `renga`, created from `rtx5070-event-sync` at `13cae8c`. This branch
targets Renga only; the other branches remain the stock Haiku branches.

Each area has one of these states:

- **Tested**: run on the GeForce RTX 5070 (`10DE:2F04`, GB205), with the date
  and the Quasar revision.
- **Built**: compiles for Renga, not run on the card.
- **Written**: code exists, not built for Renga.
- **Blocked**: with what it waits on.
- **Not started**.

**Since 2026-12-16** Quasar's session runs locally on the maintainer's Renga
PC, beside the Renga architect's session; `docs/HANDOVER-LOCAL.md` has the
state at the hand-over, the build and test commands, known problems and
next steps. That PC has no GPU passthrough: the session syntax-checks, runs
host tests and, since 2026-12-17, builds for Renga and runs programs in
Quasar's build VM (QEMU on a Renga image, R-22), where nothing reaches an
NVIDIA GPU. Every result on the RTX 5070 comes from a run by the maintainer.
Questions for the maintainer are at the end of this file.

**Disk (M-47, M-48), 2026-12-24:** `disk: C: 172 GB free (floor 15), WSL
826 GB free (floor 60)`: above the floor again after the maintainer's
compaction (2026-12-20 to 24 below it: no build, VM run or kit build). Quasar's trees, kit v5 on
C: and the build VM's data disk were checked after the 07:01 stop: no
damage found.

The last run on the RTX 5070 was on 2026-12-20, with kit v5
`20261220-d0abebae58` on Renga `bf96ad32` (image `2026.12.16-batch19-audio-preview`,
verbose driver log), twice: `test.sh` (report `quasar-report-20261220-192514`)
and `test.sh --risky` (`-193045`), both in `C:\Quasar\reports\`. Every step
passed, the three that froze the machine on 12-19 included
(`vk-process-phases`, `vk-external-share`, `vk-wayland-present`); no driver
error in the syslog. Skipped: `retrace-probe` ("Sync drawing to the
screen's refresh" off), `renga-surface` (the image predates Renga's GPU
step 3a), OBS (no `--obs` build given). Entries marked "Tested on the RTX
5070 2026-12-20" below. The run before, 2026-12-19, kit
`20261219-0f788aa1e9` on the same image ("Tested on the RTX 5070
2026-12-19"). Before that, a run on
2026-11-20, Renga image `143b8c30` ("Tested on Renga"). Everything since (batch 17/18
requirements, R-20, futex and the rest) is Built in the build VM, not run on
the card, and waits for a run on image `2026.12.14-batch18` or newer. Entries marked "Tested on stock Haiku" are
inherited results on hrev60368, recorded in `docs/event-sync.md`.

**Hardware test kit (M-37, M-42, M-45, M-49): v6 ready 2026-12-24.**
- **Where:** `C:\Quasar\kit\quasar-kit-20261224-38cf6947c4\`, and the same as `quasar-kit-20261224-38cf6947c4.tar.gz` beside it (WSL `/mnt/c/Quasar/kit/`).
- **Version:** kit `20261224-38cf6947c4` (Quasar `38cf6947c4`, Mesa `7fcdbc00df`, packages `quasar` and `quasar_setup` 570.133.07-1).
- **New since the first run:**
  - the `fork()` fix (row 5a) and the driver's load check and logging (row 5b);
  - executable bits restored;
  - a skip list, `--only`, `--soak <minutes>`;
  - the tests that froze only with `--risky`;
  - synced progress and a live kernel log;
  - v5: Setup's Vulkan check through `quasar-vk-check` (no `vulkaninfo` needed), its output in the report as `vk-check.txt`;
  - v6: gpu-report says why the GPU load is unknown (row 10).
- **Steps:** 7 in its `README.txt`: copy, install, restart, test, the report, uninstall, and uninstalling from a boot with "Disable user add-ons".
- **Report:** `test.sh` writes `quasar-report-<date>.txt` to the Desktop, with every log in `quasar-report-<date>.tar.gz`. The maintainer puts it in `C:\Quasar\reports\`, which Quasar reads at each hourly check.
- **Build:** for image `2026.12.16-batch19-audio-preview`, built in the build VM on Renga `e5060875` (`tools/make-kit.sh`).
- **QEMU Tested** with a stubbed GPU (`tests/kit/qemu.sh`, 26 checks): install refused without a GPU, installed with an RTX 5070 stubbed for Quasar Setup, installed again, the report on the Desktop with every step and Setup's verification, and uninstall leaving no package, command or kit settings.
- The first kit, `20261219-0f788aa1e9`, ran on the RTX 5070 on 2026-12-19 (the results below). Kit v5 is QEMU Tested 2026-12-20 (all checks, with `--only`, the skip list, `--soak` and `collect`; sha256 of the copy on C: checked) and ran on the RTX 5070 on 2026-12-20 (normal and `--risky`: every step passed). Kit v6 is QEMU Tested 2026-12-24 (all checks; the copy on C: matches its sha256); v5 was removed from C:. Kit v4 was removed from C:.

"Syntax-checked" below means `tools/crosscheck/run.sh`: clang compiles the
kernel driver, the SDK wrappers and the accelerant with `-fsyntax-only`
against Renga's kernel headers and NVIDIA's headers. For the Mesa tree,
`tools/crosscheck/mesa.sh` does the same for NVK's RM back end and the Renga
WSI, with Mesa's generated headers made by Mesa's own generators. It finds
wrong types and signatures; it does not find link errors or GCC-only errors,
and says nothing about behaviour.

## M-27 checklist

The maintainer's goal (M-27, 2026-12-17): by the end of Renga's batch 20,
every item is at least **Built** (compiled for Renga against the current
image in Quasar's build VM, packaged, installable beside Renga's Mesa), with
host or QEMU tests wherever they can run, so that only checks on the RTX 5070
remain. The target is parity with Linux's open NVIDIA stack (NVIDIA's open
kernel modules plus Mesa NVK); what that stack lacks too is marked "Not on
Linux's open stack either" and not forced. The sections after this one are
the detailed record.

Build path: `~/quasar/buildvm.sh` (R-22), a Renga VM of `ce/main` (batch 18
system) under QEMU+KVM on the maintainer's PC. A "Built" below names the
Quasar revision that built there. "Tested" always means the RTX 5070.

| # | Item | State | To reach Built / next |
| --- | --- | --- | --- |
| 1 | Kernel driver, accelerant, NVK, RengaWsi build and package on Renga | Tested on the RTX 5070 2026-12-19 (kit `20261219-0f788aa1e9`, Renga `bf96ad32`): installed with the kit (Quasar Setup, home packages, beside Renga's Mesa), and after the restart the GSP firmware (GB20x) boots, `RmInitAdapter` succeeds, app_server runs `nvidia_gsp.accelerant` and sets the mode, 7 display outputs, no driver errors in the syslog over five boots | — |
| 2 | Futex path (Mesa `d214eccd`, `97b1cade`; `tests/futex-basic`) | Tested on the RTX 5070 2026-12-20 (kit `20261220-d0abebae58`, Renga `bf96ad32`): all 12 cases again (futex 4.61 us per round trip, pthread 4.55 us). Tested on the RTX 5070 2026-12-19 (kit `20261219-0f788aa1e9`, Renga `bf96ad32`): `futex-basic` passes all 12 cases twice (futex 4.25 us per round trip, pthread 4.62 us); the NVK tests that wait on it pass | R-21 for the last re-checks |
| 3 | NVK beside Renga's Mesa and Zink, linking Renga's `libwayland-client-renga` | Tested on the RTX 5070 2026-12-20 (kit `20261220-d0abebae58`, Renga `bf96ad32`): the same tests pass again, with EGL threads in all four modes and `vk-wayland-present`. Tested on the RTX 5070 2026-12-19 (kit `20261219-0f788aa1e9`, Renga `bf96ad32`): NVK finds "NVIDIA GeForce RTX 5070 (NVK GB205-A)" (SM 120, 12227 MiB, 16 GiB BAR1); `vk-binary-wait-reuse` (both modes), `vk-sync-fd` and `vk-map-placed` pass; GL through Zink on NVK, OpenGL 4.6 with Renga's Mesa 26.3.0, and Quasar Setup's render test pass. `vk-external-share` hangs and the machine freezes (Known problems, 2026-12-19) | `vulkaninfo` (not in Renga, R-29); the tests after `vk-external-share` |
| 4 | OBS hang analysis tooling (`push_sync` run, probe matrix) | Built (scripts) | Hardware: one `renga-test.sh run` |
| 5 | Hang recovery: a stuck channel recovered without taking down app_server; no freeze on exit | Built (Quasar pins Mesa `54d147ad`): after 10 s without GPU progress NVK stops the stalled channels (`STOP_CHANNEL`, immediate) and reports the device lost, as nouveau's 10 s job timeout does on Linux; teardown then frees a stopped channel. Per-program timeouts Built 2026-12-17 (Mesa `e238e5db`, Graphics preferences list; file format checked against driver_settings in QEMU). Reachable panic stubs removed (row 11). Freeze on exit, 2026-12-18: a descriptor freed with interrupts disabled (a team's last reference dropped under a spinlock) now has its RM cleanup run on the release queue, logged once; the hardware run tells whether that was the cause | Hardware: the OBS run (`NVK_NVRM_HANG_TIMEOUT=30` there), then closing OBS; the Graphics panel setting with row 10 |
| 5a | `fork()` in a program that uses the GPU: the GPU mappings must stay shared | Tested on the RTX 5070 2026-12-20 (kit `20261220-d0abebae58`, Renga `bf96ad32`, `test.sh --risky`): `vk-process-phases` completes every phase (E, a fork child that used the GPU and exited; B to D, a child signalling a shared semaphore), `vk-external-share` passes (the parent's wait on the child's semaphore completes), `vk-wayland-present` passes; no freeze, no driver error. Built 2026-12-19: the driver maps GPU memory into programs with `B_SHARED_AREA`. QEMU Tested 2026-12-19 by a test driver mapping memory the same way (`tests/fork-device-map`): with the flag, writes after `fork()` reach the memory and the exit is clean. Without it, they are lost and the exit panics the kernel, which accounts for the freeze too. QEMU Tested 2026-12-20: the same with `posix_spawn()` plus a file action, OBS's way of starting `obs-ffmpeg-mux` (the exit panics without the flag, clean with it). Before, `fork()` made the parent's mappings copy-on-write, so its next doorbell and GPFIFO writes never reached the GPU: `vk-external-share` hung and froze the RTX 5070 machine on 2026-12-19 (HANDOVER known problem 2a; Renga R-30) | Hardware: OBS (known problem 1), which starts programs through the same path |
| 5b | M-42: what the driver does at load and logs | Tested on the RTX 5070 2026-12-20 (kit `20261220-d0abebae58`, Renga `bf96ad32`, verbose): every program's RM cleanup is logged and takes 5.4 to 5.5 ms; no Xid and no channel stop in either run; the load check found GSP not left running (it logs only when it is), so the reset was not exercised. Built 2026-12-19, crosschecked and built in the build VM: at load, RM's own "GSP left running" check (WPR2) before RM starts; if it is up, a PCIe function-level reset with the configuration space saved and restored, logged. Xid lines worded as on Linux and always logged; with `verbose`, channel stops and each program's RM cleanup (start, end, time). No shutdown hook in Renga: R-31, a BLOCKER for M-45 item 1 (teardown at shutdown) | Hardware: the reset after an unclean stop |
| 6 | R-18: GPU fences and syncobjs in NVK | Designed 2026-12-17 (`docs/gpu-fences.md`); ioctl forwarding Built; step 0, NVKMS-KAPI clients on Haiku, Built; steps 1 and 2, kernel fence contexts (`FENCE_CREATE`/`ATTACH`/`WAIT`, timeouts, syncobjs on the modeset descriptor), Built, queue logic host-tested; step 3, NVK `SYNC_FD` export/import of semaphores and fences (Mesa `2ee91f1c`), Built, `tests/vk-sync-fd` Built | Wayland explicit sync and syncobj mode for `OPAQUE_FD` (designed in `gpu-fences.md`) come with zero-copy presentation (item 7): Mesa's DRM image path, which carries explicit sync, needs libdrm or a replacement and a render node. Wayland presentation itself: Mesa `e3ddc32d` (wl_shm for GPU devices without libdrm; before it every NVK Wayland swapchain hit an unreachable image type), Built; `tests/vk-wayland-present` Built, QEMU reaches only its skip (Renga's lavapipe has no Wayland surface). Renga's module already has the driver API, so nothing waits on Renga |
| 7 | Zero-copy presentation; GPU path (render nodes) for Linux programs | Measured on the RTX 5070 2026-12-20 (kit `20261220-d0abebae58`, `vk-wayland-present`, a 256x256 swapchain through Renga's compositor; this image has no GpuSurface): median interval 16.00 ms, but 20.5 fps over the first 120 presents (p95 243 ms, p99 798 ms, max 1.10 s) and 47 fps after (p99 about 100 ms, max 0.47 s): stalls, not a steady 60. To measure again on an image with Renga's GPU step 3a/3b. Measurement first: `QUASAR_FRAMETIMES` frame-time summaries in Mesa's WSI (Mesa `b4696288`), Built, statistics host-tested (`tests/frametimes`); `renga-test.sh` collects them for `vk-wayland-present` and OBS (`frametimes.txt`). Presentation through Renga's `GpuSurface` (GPU item step 3a, Renga PR #228, not merged): Mesa's Renga WSI presents a headless swapchain into a `BView` named by a private struct (`wsi_common_renga_surface.cpp`, Mesa `f9b87a08`, `7fcdbc00df6`). It handles release, discard, resize and lost events, and `vkWaitForPresentKHR` waits for the frame on screen. Buffers are areas until step 3b, which needs one CPU copy on NVK until R-5. Built: compiled in the build VM against the PR's headers, and Mesa links against the image's headers (stub). Not run: the image's app_server has no `GpuSurface` and the VM has no Vulkan driver. `tests/renga-surface` and the `renga-surface` step of `renga-test.sh` wait for an image with step 3a. Zero-copy itself Not started (driver half of R-1 Built) | With Renga's batch 20 GPU item |
| 8 | Eglantine Vulkan completeness | Extension parity with NVK on nouveau, read from the source (2026-12-17): the table is shared, and the RM back end differed only in its `kmd_info` flags. Mesa `920f4e87` (2026-12-18, Built, no warnings): GPU name and chipset name copied bounded (were `strcpy` into 64- and 16-byte fields), the `DRF_MASK` redefinition warning of every RM back-end file gone (same definition wins). `VK_EXT_map_memory_placed`: Built (kernel `NV_HAIKU_MAP` with `B_EXACT_ADDRESS`, Mesa `54278800`), `tests/vk-map-placed` Built, Haiku reservation semantics QEMU-checked. Still missing: `VK_EXT_external_memory_host` (R-5), image compression Built 2026-12-17, opt-in (Mesa `43f89073`: NIL's compressible kinds with RM's compression tags and 64 KiB pages, uncompressed kind as fallback; "Image compression" in the Graphics preferences or `NVK_NVRM_COMPRESSION=1`; to be made the default after a hardware run), `VK_KHR_display`/`VK_EXT_display_control` (no DRM KMS; row 9) | `vulkaninfo` from the card; R-5; compression on the RTX 5070 (a game or `vkcube` with `NVK_NVRM_COMPRESSION=1`, no fallback line on stderr, no corruption) |
| 9 | Display: hot-plug, VRR, high refresh, MST, HDMI/DP audio, per-output cursor | Partly Built (multi-head, hot-plug events, cursor). VRR, driver side Built 2026-12-17: `B_OUTPUT_CONFIG_ALLOW_VRR` allows G-SYNC/Adaptive-Sync at mode set (as nvidia-drm), flips with `B_GPU_FLIP_VRR` refresh variably. DisplayPort MST displays Built 2026-12-17: numbered after the static outputs when first seen (load, or `count_outputs()` after a hot-plug event), number kept on unplug and reused at the same DP address. Several NVIDIA GPUs Built 2026-12-18: the accelerant drives the GPU whose node app_server opened (it always took RM device 0 and cloned `nvidia0`), maps video memory through that GPU's node, and reports video memory (was a fixed 512 MiB); host-tested with two fake GPUs, natively in QEMU too | VRR: app_server setting the flags and a Screen preferences switch (R-7, batch 20); MST on hardware with a hub; audio: R-23 (Renga's PCI fixup and `hda` codec support; NVKMS already writes the ELD) |
| 10 | Power, monitoring, Graphics panel page, quiet logs | Load gap (M-49): on the RTX 5070 2026-12-20 gpu-report and the GPU page show graphics, memory and video load "unknown". RM's utilization control (`NV2080_CTRL_CMD_PERF_GET_GPUMON_PERFMON_UTIL_SAMPLES_V2`, non-privileged, answered by GSP) needs nothing switched on in RM's open source, so whether it fails or returns an empty ring is for the card: since 2026-12-24 (Built, no warnings) gpu-report prints a "load unknown:" line with RM's status, or the ring's count and tracker. Quiet logs Built. Graphics preferences Built (`docs/graphics-prefs.md`; fits the screen at a 20-point font on 1024x768 since `2ece25f`, checked with Renga's layout audit in the build VM): GPU page (name, PCI, video memory in use, graphics/memory-bandwidth/video-decoder load from RM's monitoring samples, performance state, driver version; PCI Express link now and at most, 2026-12-18, host-tested decoding); Displays page (2026-12-17: each connected display's name and connector, colour depth now and at most, HDR and variable-refresh support, from NVKMS) and settings for hang recovery (Mesa `6c18c01d`), hardware video decoding (Mesa `6ada7a9c`), image compression (Mesa `43f89073`), hardware cursor and the detailed log; QEMU-checked window and saving. Translatable 2026-12-17 (`25255ff`): every string through Haiku's catalogs, English keys in `GraphicsPrefs/locales/en.catkeys`, application signature in the executable; a test catalog showed in the window in QEMU; no language yet. Kernel driver's progress lines only with `verbose` (`2444e74`). Power and temperature Not started (the open RM headers have no thermal or power-reading control) | R-13 (monitoring interface), the panel |
| 11 | Remaining RM panic stubs implemented or logged refusals | Built `16461bb`: none left outside NVLink/NVSwitch/IBM NPU/SPDM (two were reachable: the IMEX flag, `nv_get_event`). `os_get_pid_info`/`os_find_ns_pid` fixed 2026-12-17 (`6b17bbe`): they named the caller instead of the client's team. Empty OS hooks found the same day and Built: the rc timer (`c7df4f9`; RM's 1 Hz callbacks, among them its channel watchdog and GSP log polling, never ran) and the CPU count/number (`bd0115a`; RM's per-CPU interrupt state). On the hardware: the syslog after a minute of use (no new RM errors from the watchdog), and the OBS hang run again | The NVLink/NVSwitch/NPU/SPDM group (about 111), unreachable without those links Also, 2026-12-17: the conditional rwlock acquires in `os-haiku.cpp` (`os_cond_acquire_rwlock_read`/`_write`), which panicked outside `stubs.c`, now try the read lock without waiting and report the write lock busy; RM reaches them only through a conditional API-lock acquire, which nothing in this release requests. Also 2026-12-18, Built (build VM): RM's descriptor references (`nv_get_file_private`) now hold the descriptor as Linux's `fget` does, released on a queue of their own (Linux defers the last `fput`: RM may release with its API lock held), refuse a descriptor of another driver (live-handle list, as the modeset driver) or of the wrong kind (nvidiactl vs. GPU); RM's `NV_ESC_REGISTER_FD` no longer redirects our handle lookup (it overwrote the field we used), and `nv_match_gpu_os_info` is implemented. The module interface NVKMS uses now lists the GPUs (`enumerate_gpus` returned none) and keeps NVKMS's suspend/resume callbacks (`set_callbacks` refused them), as Linux's `nv-modeset-interface.c`; the callbacks wait for the suspend path (F-37). The boot console RM reserves video memory for (`nv_get_screen_info`) was sized width × pitch instead of height × pitch (1.8 times too much at 2560×1440, too little on a portrait screen) and claimed by every NVIDIA GPU; it is now height × pitch and only the GPU whose frame buffer BAR holds it, as Linux checks (`NV_IS_CONSOLE_MAPPED`). Hardware check: the boot screen stays intact until the first mode set, and with `verbose true` no "boot frame buffer ... is not this GPU's" line on a single-GPU machine. Nothing in Quasar's stack uses `REGISTER_FD` or exported memory objects yet; the hardware check is the row 1 run (NVK maps memory through these lookups) |
| 12 | Hardware video decode, H.264 first | Built (NVK video in row 1). Media Kit back end Built 2026-12-17 (`VideoAccel/`, add-on `nvk.so`: FFmpeg's Vulkan hwaccel on NVK, NV12/P010 copies), loaded in QEMU (no device there); on/off: "Hardware video decoding" in the Graphics preferences (Mesa `6ada7a9c`) | Decoding on the RTX 5070; zero-copy with R-1/R-12 |
| 13 | Hardware video encode | Not on Linux's open stack either (no NVENC without NVIDIA's user space) | — |
| 14 | GPU item step 1 (M-35): `GpuPresent.h` v2, `GpuSurface.h`, `generic/syncobj/v2` (Renga `batch/21-gpu-interfaces`, not merged) | Checked 2026-12-24 against Renga's `infra/merge-batch21-rest` (`ef1d93b974`, PRs #225 and #227-#230 merged, on its way to ce/main): no GPU, syncobj, multi-head or accelerant header changed since `1d4445f54c`, the revision Quasar's `NvPresent`, syncobj and render-node code follow; `tools/crosscheck/run.sh` against its headers: 36 files, 0 failed. Read 2026-12-19. Fits RM except `copy_buffer()`'s target, an area of app_server's that RM can only write with R-5's pinning: R-26 asks for a driver-allocated target beside it | GpuPresent v2 in `NvPresent` without what R-26 holds up, Built 2026-12-19: `B_GPU_EVENT_BUFFER_RELEASED` when a buffer leaves the screen or its plane is disabled; `B_GPU_EVENT_DISCARDED` for flips never shown; `B_GPU_FLIP_MAILBOX` (a flip waiting for rendering is replaced, one behind a flip NVKMS already has waits in a single slot that later mailbox flips replace); `B_GPU_EVENT_DEVICE_LOST` when the modeset descriptor breaks (UNVERIFIED: what the kernel reports on a lost GPU). Sync object points (`B_GPU_PRESENT_SYNCOBJ`, when `/dev/syncobj` opens): the acquire point becomes an eventfd from Renga's syncobj module (`DRM_IOCTL_SYNCOBJ_EVENTFD`) that the flip waits on like a `wait_fd`; the release point is signalled when the buffer is released, the flip discarded, refused or the device lost. Caps say `B_GPU_PRESENT_RELEASE_EVENTS`; `copy_buffer()` answers `B_NOT_SUPPORTED` until R-26 or R-5. Without this, a build against the v2 header would have claimed version 2 with a version 1 implementation; with a v1 header nothing changes. Compiled against both headers (crosscheck; GCC in the build VM, no warnings). Host-tested since 2026-12-19 against the fake kernel with the real `NvPresent` (`tests/accelerant-cursor`, the present test): flip completion through NVIDIA's notifiers, one flip in flight, release events, mailbox flips behind a submitted flip and over one waiting for rendering, `wait_fd`, the same buffer flipped again, `release_buffer()` while shown, `disable_plane()` of the main layer, sync object acquire and release points through a fake `/dev/syncobj`, device lost (a modeset descriptor reporting `POLLHUP`: the event, then flips and imports refused), and two outputs on their own hardware heads for Renga's step 3c (PR #230): flips, completions, events and `disable_plane()` on one output leave the other alone, and an output that is off is refused with `B_BAD_VALUE`. It passes on Linux (AddressSanitizer, UBSan) and natively in the build VM, against the version 1 header and against PR #229's version 2. Three mutations of `NvPresent.cpp` (no mailbox follow-up, no release point on discard, main layer refused) each fail it. For Renga's step 3b (PR #229, read at `640dc28d4c`), `disable_plane()` of the main layer flips back to app_server's frame buffer instead of refusing, and area buffers answer `B_NOT_SUPPORTED`, so full-screen surfaces stay composited until R-5 or R-26. Flip and vblank events carry `sequence` since 2026-12-19: RM's per-head vblank counter (`NV0073_CTRL_CMD_SYSTEM_GET_VBLANK_COUNTER`), widened to 64 bits. It is exact while frames or vblank requests come at least every 300 vblanks. After a longer idle stretch, the vblanks RM missed are estimated from the elapsed time and the measured period, as Linux's DRM core does; never backwards (`accelerant/VblankSequence.h`, `tests/vblank-sequence` 13 checks against a model of RM's counter). Built in the build VM, not run on the GPU |
| 15 | M-36: Quasar Setup, branding and delivery, due with the GPU phase | Tested on the RTX 5070 2026-12-20 (kit `20261220-d0abebae58`, Renga `bf96ad32`): all nine verify checks pass after the restart, Vulkan included (`quasar-vk-check`: "NVIDIA GeForce RTX 5070 (NVK GB205-A) | vendor: 0x10de | driver: NVK | api: 1.4.363"). Started 2026-12-19: install and `verify --after-restart` Tested on the RTX 5070 2026-12-19 (kit `20261219-0f788aa1e9`, Renga `bf96ad32`): every check passes (package, GPU, firmware, kernel driver, driver errors, accelerant, GL through Zink, render test) except Vulkan, skipped without `vulkaninfo` (R-29); since 2026-12-20 verify asks `quasar-vk-check` (quasar package, Renga's Vulkan loader) instead, Built and run in the build VM (llvmpipe found, `nvk: no`), host-tested (verify-test 32 checks), and the kit report saves its output as `vk-check.txt`. plan in `docs/QUASAR-SETUP.md`; R-27 asks Renga for driver choice per device, switch-verify-revert, a Renga Doctor drop-in and a restore point reason. The command line is Built and QEMU Tested with a stubbed GPU: `quasar-setup detect\|scan\|install\|verify\|repair\|remove` (`tests/quasar-setup`: 119 host checks, `qemu.sh` 24 checks); verify also checks GL through Zink on NVK and a render test (`quasar-gl-check`, in the quasar package, 2026-12-19) | Built: `quasar-setup` (detect, scan, install, verify, repair, remove) and its window, the trademark notice and licences, an HVIF icon; QEMU tests with a stubbed GPU |
| 16 | GPU item steps 2a, 2b and 2c (M-35): render nodes and `/sys/class/drm` for Linux programs (Renga `batch/21-gpu-render-nodes`, PR #227, not merged) | Read 2026-12-19 (2a at `17d7df9eda`, 2b at `fd00e6d13e`, 2c, the sandbox device allowlist, at `5089ba4e6b`: fits, Quasar's Haiku-only requests stay out of Linux programs' reach), answered in RENGA-REQUESTS. For 2b the node also takes kernel callers, follows Linux's `unique_len` rule and does no GPU work on open. Quasar publishes `dri/renderD<128+N>` (driver name `nvidia-drm`, unique `pci:...`, `GET_CAP`, syncobj), and its RM nodes accept Linux's `'F'` encoding. R-28 asks Renga for `mmap()` on a device descriptor (RM mappings). Written 2026-12-19: the render node `dri/renderD<128+N>` (`nvidia/RenderNode.cpp`, `nvidia/DrmRenderNode.cpp`: VERSION, GET_UNIQUE, GET_CAP, syncobj; ENOTTY for nvidia-drm's own requests; no RM work on open; kernel and user callers) and Linux-encoded RM requests on `nvidiactl`/`nvidia<N>` (`'F'`, `NV_ESC_IOCTL_XFER_CMD`). `tests/drm-render-node`: 36 host checks (also in the VM), and `drm-node-probe` for the hardware run. Built 2026-12-19 in the build VM (0 warnings); not run on the GPU (QEMU has no NVIDIA GPU, so no node there) | Tested on the RTX 5070 with `drm-node-probe` |

## Decisions

- **Native driver, no LinuxKPI (2026-11-11).** NVIDIA's kernel code is ported
  by supplying its OS interface, and `nvidia_gsp/nvidia/os-haiku*.cpp` does
  that directly on the Haiku/Renga kernel. That interface changes little
  between NVIDIA releases (570.86.16 and 570.133.07 have the same prototypes),
  so running NVIDIA's Linux glue on LinuxKPI would save little on updates,
  while LinuxKPI's DMA path bounces through a per-device pool and its coverage
  follows one Wi-Fi driver. Quasar stays native; where the kernel lacks
  something, it is requested in `RENGA-REQUESTS.md`.
- **Mesa on a branch, not patch files (2026-11-11).** `mesa-nvk` is a branch
  of `Techniix/mesa` with X547's Haiku port and the former
  `tools/patches/mesa-nvk` series as commits.
- **AI-written Mesa commits are labelled and stay in the fork
  (2026-11-13).** Mesa's `AGENTS.md` asks that AI-developed commits carry
  `Generated-by: LLM` and that published prose be the contributor's own.
  Commits on `Techniix/mesa` made with AI from now on carry that trailer
  (and the marker word Mesa's policy asks for), and none of this is sent to
  Mesa's GitLab as it is: anything offered upstream is rewritten and
  submitted by a person. Earlier commits on `renga` and `renga-26.3`
  predate the decision and lack the trailer; they are not rewritten, since
  both branches are published.
- **Standing rules for AI-written Mesa and NVK changes (2026-12-14,
  maintainer's decision).** Mesa's `AGENTS.md` asks AI agents not to change
  `src/nouveau`; the maintainer has decided that this fork continues to,
  under these rules, which later sessions follow without asking again:
  1. Nothing from `src/nouveau`, or anything else AI-written, is ever
     submitted to Mesa's GitLab or sent to nouveau developers. Anything
     that should go upstream is written or rewritten by the maintainer and
     sent in his own name.
  2. Every commit that touches `src/nouveau` carries `Generated-by: LLM`
     (and the marker word), and such changes stay on a clearly named
     Renga-specific branch (`renga-26.3` today), so they are easy to
     identify, review or drop.
  3. The footprint in `src/nouveau` stays as small as possible. Renga- and
     Haiku-specific logic goes outside it (Quasar's own code, Mesa's Haiku
     platform files, `src/util`, a Renga winsys layer); changes inside it
     are thin hooks, or confined to the RM back end
     (`src/nouveau/vulkan/nvkmd/nvrm`), which is Quasar's own. Each commit
     message states the reason for the change.
  4. NVIDIA's proprietary binaries are never disassembled or analysed, and
     no tool that does so is used. Sources are NVIDIA's open kernel
     modules, open headers and public documentation only.
- **Mesa 26.3 (2026-11-13).** The branch is now `renga-26.3`: the same
  commits re-applied on Mesa 26.3 (three build-file conflicts, described in
  its first commit), for NVK's Vulkan Video decode and the other NVK changes
  since 26.2. The 26.2.2 branch `renga` is left as it was.

## Workarounds, and what replaces each

Quasar is a native Renga driver: a gap in Renga's interfaces is a request to
Renga, not something to work around in the driver. These are the
workarounds still in the tree, why each exists, and what removes it.

| Workaround | Why it exists | Native replacement | Needs |
| --- | --- | --- | --- |
| RengaWsi Vulkan layer, with VideoStreamsWsi's surface ABI (`VKLayerSurfaceBase`, `BitmapHook`) | Renga has no Vulkan window surface of its own | A native surface in Mesa's Renga WSI platform, presenting through app_server (R-16) | Renga GPU stage, then Mesa |
| Swapchain images copied into a `BBitmap` on the CPU | app_server takes only bitmaps | Swapchain buffers given to app_server and flipped or composited on the GPU (R-1, R-12, R-16) | Renga GPU stage |
| `QUASAR_WSI=videostreams` fallback | Safety while the Renga WSI is new | Removed with the layer | First row |
| Flip `wait_fd` waited on by a helper thread in the accelerant | NVKMS can't wait on a file | Accelerant side done (Built): flips take `acquire`/`release` semaphores (Renga `f6b8442e`) and the display engine waits itself; `wait_fd` stays for fence-based drivers. The Renga WSI uses semaphores with R-16 | Mesa, with R-16 |
| ~~One NVKMS file descriptor per vblank request, re-armed in user space~~ | NVKMS's vblank notification is one-shot per descriptor | Done (Built): NVKMS's `NOTIFY_VBLANK` takes `repeat` (`570.133.07-renga`), and the KMS device counts notifications for the reader; one descriptor per repeating head | — |
| ~~`eventfd` from libgnu, with fallback declarations~~ | | Removed: `eventfd()` is in libroot (Renga `0b53eaf9`) | — |
| ~~Quasar's own declarations of `user_fd_kernel_ioctl()`~~ | | Removed: `<fs/fd.h>` is right since Renga `0b53eaf9` | — |
| ~~Copies of `GpuPresent.h` and `HardwareCursor.h`~~ | | Removed: Renga images from `2026.11.13-devel-vulkan` install both; `renga-setup.sh` checks for them | — |
| CPU waits in NVK's RM sync code: `VK_SYNC_WAIT_PENDING` polled every 250 us; Mesa's `util/futex` had no Haiku case | No futex | Built (in the pinned Mesa, compiled by every Build.sh in the build VM): `util/futex` uses Renga's `futex()` (`d214eccd`), and pending waits sleep on a per-device futex word (`97b1cade`). Still 250 us re-checks for a pending wait on a shareable sync signalled by another process (R-21) and a completion wait without a wake event. `tests/futex-basic` passes on Linux and, 2026-12-17, on Renga `e5060875` in QEMU (12 of 12; a QEMU result, not the hardware). R-3 becomes "Landed, tested" after the hardware run | Hardware run on batch 18; R-21 |
| ~~`<add-ons/graphics/MultiHead.h>` optional at build time (`QUASAR_HAVE_MULTI_HEAD`)~~ | | Removed 2026-12-14: version 2 is required (an older header is a build error), and `renga-setup.sh` checks for it | — |
| ~~`<syncobj_module.h>` optional at build time~~ | | Removed 2026-12-14: the header is required, and `renga-setup.sh` asks for image `2026.12.05-batch17` or newer | — |
| OBS Studio: GPU work stops about 3 s after startup (fence 13 of 14, no RC error, no pending acquire; re-ringing the doorbell does nothing), and closing OBS then froze the machine | Open | `renga-test.sh` now runs OBS under `NVK_DEBUG=push_sync` to print the hung commands, and packs the report before closing OBS | Next run |
| Doorbells rung again after a 3 s CPU stall | Recovery and diagnosis for a lost-doorbell bug | Removed once hardware shows the submit fences prevent it. First evidence 2026-11-20: 15 OBS-pattern runs, about 3.3 million frames, no stall and no re-ring report | One OBS session |

Not workarounds, though they may look like one: bounding GPFIFO reuse by the
channel fence instead of reading USERD `GPGet` (`0007`) is how NVIDIA's own
UVM driver tracks completed GPFIFO entries, and saves a read through BAR1 on
every submit; the accelerant's single event descriptor for flips, vblanks
and (with R-6) hot-plug is the interface R-1 defines.

## Changed on this branch

| Change | State | Notes |
| --- | --- | --- |
| RM assertion failures no longer panic the kernel (`os_dump_stack`) | Built 2026-12-17 (build VM, Renga `e5060875`) | Was a `panic()` stub reached from `osAssertFailed()` on every failed `NV_ASSERT` |
| `os_dma_buf_enabled`, `nvidia_caps_root`, `nv_parms` are data, as RM expects | Built 2026-12-17 (build VM, Renga `e5060875`) | Were function stubs, so RM read machine code as their values |
| 68 OS-interface stubs implemented, made no-ops as on Linux x86, or turned into logged refusals | Built 2026-12-17 (build VM, Renga `e5060875`) | `os-haiku-misc.cpp`; 130 panic stubs remain, 111 of them NVLink/NVSwitch/IBM NPU/SPDM |
| RM log level: warnings and errors by default, `verbose true` in the driver settings file for everything | Built 2026-12-17 (build VM, Renga `e5060875`) | `nv_printf()` printed every level before |
| `registry_dwords` driver setting (RM registry values without a rebuild) | Built 2026-12-17 (build VM, Renga `e5060875`) | |
| NVK: routine notices only with `NVK_NVRM_DEBUG` | Host tests pass | `RM reports SM version`, `deferring reuse of a sync slot` |
| `tools/renga-test.sh`: build, install, run tests, collect one report archive | `run` (also `--skip-tests`) and `collect` run end to end in the build VM 2026-12-18 (no GPU there: every GPU step fails or skips as it should); `setup --check` run there; `build`'s packaging staged there and its install scripts host-tested, the install itself not run (it would install the driver) | Since 2026-12-18: every GPU step loads Quasar's NVK only, home first (`7e24895`, `574a329`); EGL runs not on Zink with NVK are flagged; probes with nothing to check are SKIPPED and every FAIL(3) says why; `summary.txt` NOTE lines for the driver's diagnostics, per log in `collect` (`2f14117`). Since 2026-12-19 (`a55ad12`): host tests for Setup, the render node and the vblank sequence; on the GPU, `drm-node-probe` and Setup's strict verify (both ran in the build VM and failed as they must without an NVIDIA GPU) |
| GPU presentation interface, driver half (R-1) | Built 2026-12-17 (build VM, Renga `e5060875`) | Follows Renga's `<add-ons/graphics/GpuPresent.h>` (`744fa9b4`); `wait_fd` and repeating vblank events implemented; events on one eventfd; see Display |
| `nvkms_get_per_open_data()` (second-descriptor NVKMS ioctls) | Built 2026-12-17 (build VM, Renga `e5060875`) | Was `return NULL` |
| NVK: fence the USERD `GPPut` write and the doorbell; ring stalled channels again and report it | Tested on Renga 2026-11-20 | `egl-surfaceless-threads` (OBS's GL pattern) passes in every configuration: about 10,500 fps uncapped, a steady 30 fps paced, pbuffers too, with no stall reports. The test used to hang before this fix. Still to confirm with OBS itself |
| DRM sync object ioctls forwarded to Renga's `syncobj` module on every Quasar descriptor (R-18), one handle table per open descriptor; since 2026-12-17 also on `nvidia-modeset` descriptors, with the semaphore-surface fence ops (`docs/gpu-fences.md`, Built, not run) | Built 2026-12-17 (build VM, Renga `e5060875`); syntax-checked before against Renga a1a83da2 with and without the header | Not run: needs an image with the module |
| Several displays: Renga's `MultiHead.h` version 2 (Renga `a55e2329`) on NVKMS: output numbering, `set_configuration()` as one NVKMS SET_MODE over all heads (all or nothing, `TEST_ONLY` without committing), mirroring onto the source's surface, hardware heads assigned per output and mapped for `GpuPresent.h`, hot-plug from NVKMS's dpy events | Built 2026-12-17 (build VM, Renga `e5060875`) (compiled out against version 1); cursor test passes | Not run. MST displays and VRR at mode set are still open |
| RM caching type `UNCACHED_WEAK` maps uncached, not write-back | Built 2026-12-17 (build VM, Renga `e5060875`) | `to_haiku_cache_type()` fell through to 0 for it; unknown types now map uncached with a log line |

## Inherited from `rtx5070-event-sync`

| Area | State | Notes |
| --- | --- | --- |
| Boot, GSP firmware 570.133.07, modesetting | Tested on the RTX 5070 2026-12-19 (kit `20261219-0f788aa1e9`, Renga `bf96ad32`); before on stock Haiku and on Renga 143b8c30 (2026-11-20) | From the home packages; the RM log's "RM Access Sys Cap creation failed: 0x56" appears at every boot and is harmless |
| Vulkan through NVK (Mesa 26.2.2, X547 `nvrm-event-sync-r4` + patches 0001-0007) | Tested on stock Haiku | OpenCE through Zink runs |
| Vulkan through NVK on Mesa 26.3 (`renga-26.3`) | Tested on Renga 143b8c30 (2026-11-20) | Built with GCC 15.3 on Renga; the RTX 5070 is found (SM 120, 12227 MiB, 16 GiB BAR1); `vk-binary-wait-reuse` passes in both modes |
| H.264 video decode (Vulkan Video, `NVK_EXPERIMENTAL=video` or the Graphics preferences switch) | Built | NVDEC channels in the RM back end; `renga-test.sh run --video`; see `docs/VIDEO.md` |
| Video encode (NVENC) | Not possible | No public interface; OBS and Sunshine encode on the CPU. See `docs/VIDEO.md` |
| NVK patch 0008 (sync slot reuse, reset baseline) | Built | Mesa `80a158f3`, in the pinned fork; host tests pass |
| NVK patch 0009 (per-channel stall report) | Built | Mesa `fb01f0d1`, `49d2d892`, in the pinned fork; host tests pass |
| Zink from the Mesa 26.3 tree (X512's Haiku Zink support carried to `renga-26.3`, with the pbuffer fix); the separate X547 `mesa-zink` checkout is gone | Tested on Renga 2026-11-20 | Built with GCC 15.3; `egl-surfaceless-threads` passes surfaceless, paced and on a pbuffer, and `eglTerminate` is clean (the old tree's Zink crashed there). OBS initialises OpenGL 4.6 on it |
| OpenGL from Renga's mesa package (R-20): Quasar no longer builds or ships Zink, libglvnd or `libEGL_mesa`; its package requires `mesa >= 26.3.0` and provides only its own name | Tested on the RTX 5070 2026-12-19 (kit `20261219-0f788aa1e9`, Renga `bf96ad32`): Zink on NVK, "4.6 (Compatibility Profile) Mesa 26.3.0 (git-c330ab81de)", Quasar Setup's render test passes | `make-package.sh` in the build VM creates the package without them, requiring `mesa >= 26.3.0` |
| OBS Studio through Zink | Hangs | Lost-doorbell fix built, not tested. See `docs/event-sync.md`, Open issues |
| Presentation (VideoStreamsWsi, three rotating bitmaps) | Tested on stock Haiku | Two copies and two waits per frame; rare tearing. `GetFormats` fix (whole `VkSurfaceFormatKHR` entries) applies; not built |

## Display

| Area | State | Notes |
| --- | --- | --- |
| Mode list, mode setting, EDID | Tested on stock Haiku | High refresh rates and all reported modes not verified on a monitor. Built 2026-12-17 (`c9edf97`, `0e41b26`): high refresh modes listed and proposed, pixel clock limits separate interlaced modes, and clocks past 4.29 GHz (8K at 144 Hz) reach NVKMS unwrapped, in the fake-NVKMS test |
| DPMS on/off | Built | In the accelerant (classic and per output); not verified on a display |
| Hardware cursor | Host-tested | From `rtx5070-hw-cursor`; drag images up to 256×256 and Renga's `B_GET_CURSOR_MAX_SIZE` (`aa1cd0da`); fake-NVKMS test passes; not yet run on the RTX 5070 with Renga's drag change |
| Page flips with completion events (R-1 driver half) | Built 2026-12-17 (build VM, Renga `e5060875`) | `accelerant/NvPresent.cpp` against Renga's `<add-ons/graphics/GpuPresent.h>`: buffer import from an NVK memory descriptor (linear and block-linear), flips on any layer with position and scaling, completion through NVKMS notifiers and the modeset event queue, scanout export. Not run; app_server does not call it yet |
| Vblank events | Built 2026-12-17 (build VM, Renga `e5060875`) | `nvkms_get_per_open_data()` implemented (KmsDevice.cpp), so `NVKMS_IOCTL_NOTIFY_VBLANK` and the surface-grant and swap-group ioctls can resolve their second descriptor. `request_vblank` opens a one-shot descriptor per request; a helper thread merges vblank and flip events into one eventfd |
| Vertical retrace semaphore (`B_ACCELERANT_RETRACE_SEMAPHORE`), for Renga's tear-free drawing (M-30) | Built 2026-12-18 (build VM, Renga `e5060875`); host-tested and run natively in the build VM against the fake kernel (real Renga semaphores); off by default (Graphics preferences, `vertical_retrace`) | `accelerant/NvRetrace.cpp`: released at each vblank of the classic display's head, once per waiting thread, as Haiku's drivers do from their interrupt. Nothing accumulates with nobody waiting. One repeating NVKMS vblank request for as long as the semaphore exists: a thread wakeup per vblank while the switch is on. An idle-time version (request only while someone waits) put up to 50 ms on the first frame after idle once Renga's pacer waited longer (`ad9ee04664`), and was changed the same day. Renga's frame pacer (`batch/21-kasen-tearfree`, not merged) otherwise paces by a timer. Whether NVKMS keeps a repeating request across a mode set is unverified; without vblanks for 250 ms while someone waits, the request is made again. With several displays, only the classic display's copy is timed (see RENGA-REQUESTS, note of 2026-12-18) |
| Multihead | Built 2026-12-17 (build VM, Renga `e5060875`) | See `MultiHead.h` version 2 under "Changed on this branch"; app_server spans the desktop through it |
| Monitor brightness over DDC/CI (R-15) | Built 2026-12-17; off by default (Graphics preferences). 2026-12-18: a read within 500 ms of a write the monitor took answers with the written value, for app_server's read-back after each write and Renga's batch 21 Displays slider | Kernel: RM's I2C adapters registered (`nv_i2c_add_adapter`, as Linux's i2c adapters) and `NV_HAIKU_I2C_GET_ADAPTERS`/`NV_HAIKU_I2C_TRANSFER` on the GPU device, through `rm_i2c_transfer` (DisplayPort over the AUX channel). Accelerant: `NvDdc`, DDC/CI 1.1 Get/Set VCP 0x10 on the adapter whose EDID matches NVKMS's, behind `B_GET_BRIGHTNESS`/`B_SET_BRIGHTNESS` for the classic display. Wire format, EDID matching, retry, monitor change and refusals host-tested against a fake monitor (`tests/accelerant-cursor`, Linux and the build VM, where the 40 ms reply delay is checked too). `renga-test.sh` step `ddc-probe` (read only: adapters, EDIDs, DDC/CI brightness) for the hardware run; in QEMU it compiles warning-free and stops at the missing device. Per output since 2026-12-17 (`NvMultiHead::Brightness`, each output with its own bus search and command pacing; host-tested with two monitors). Not run on hardware; MST displays have no adapter (as on Linux), and outputs 1.. need a per-output call from Renga |
| Gamma ramps (R-11) | Driver side Built 2026-12-17; no caller until Renga's table has one (batch 20) | `NvMultiHead::SetGamma()`: any size from 2 to 4096 entries per channel, resampled to NVKMS's 1024-entry output LUT (as nvidia-drm's legacy gamma), `SET_LUT` at the next vblank, kept per output and carried in every mode set (classic, single-output and `set_configuration`), since NVKMS leaves a head's old LUT when the head moves to another output. Host-tested against a fake NVKMS (`tests/accelerant-cursor`, Linux and the build VM). `gamma_size` stays 0 until the hook exists. Night light and calibration need Renga's Screen preferences and SDL side |
| DisplayPort MST | Built 2026-12-17 (`3c6d9c6`, `850cffc`) | Outputs numbered after the static ones, kept across unplug, `B_OUTPUT_MST`. Numbering, unplug, replug at the same DP address and a new address are host-tested against a fake NVKMS (`tests/accelerant-cursor`, passes on Linux and in the build VM); needs an MST hub on the hardware |
| Variable refresh rate | Built 2026-12-17, driver half (`fea4e89`) | G-SYNC/Adaptive-Sync allowed at mode set from `B_OUTPUT_CONFIG_ALLOW_VRR`, flips with `B_GPU_FLIP_VRR`; app_server's half is R-7 (batch 20) |
| HDR | Signalling Built 2026-12-17 (build VM, Renga `e5060875`) and host-tested; not on hardware | `NvMultiHead::SetHdr`: HDR static metadata infoframe (PQ or HLG), BT.2100 colorimetry, NVKMS's choice of 10 bits per colour, as nvidia-drm does it. Refused for displays without HDR; SDR after a hot-plug to one. No public call yet (R-15, batch 20); HDR composition in app_server (10-bit or float buffers) is Renga's design |
| HDMI/DisplayPort audio | Waiting on Renga (R-23, filed 2026-12-17) | NVKMS already enables audio and writes the ELD; the GPU's HD Audio function needs Renga's PCI quirk and NVIDIA codec support in `hda` |

## 3D and compute

| Area | State | Notes |
| --- | --- | --- |
| Renga WSI | Layer host-tested; layer and Mesa platform Built 2026-12-17 (build VM, Renga `e5060875`) | `docs/RENGA-WSI.md`. Default on this branch; `QUASAR_WSI=videostreams` falls back to VideoStreamsWsi. No CPU wait in the application's thread, no shared queue, acquire signalled by the driver. Zero-copy waits on F-47/F-58 |
| `VK_EXT_external_memory_host` | Blocked | Needs long-term pinning of user pages (`RENGA-REQUESTS.md`, R-5); `os_lock_user_pages()` refuses cleanly and NVK does not offer the extension |
| External memory/semaphore sharing between processes | Built 2026-12-17 (inherited NVK code, compiled with Mesa in the build VM); test Built 2026-12-17 | NVK shares through RM's export-object-to-fd on an `nvidiactl` descriptor, not dma-buf. `tests/vk-external-share` (memory and a semaphore through opaque descriptors, parent and exec'd child; `renga-test.sh` runs it) passes its memory half on lavapipe in QEMU (no semaphore descriptors there); NVK needs the RTX 5070 |
| `VK_EXT_memory_budget` | Built (as NVK on nouveau) | NVK offers it on every kernel back end; the RM back end reports VRAM use (`get_vram_used`, RM's heap) |
| Extension coverage for Eglantine | Read from the source 2026-12-17 (row 8): NVK's extension table as on nouveau, except `VK_EXT_external_memory_host` (R-5) and DRM-only display extensions | `vulkaninfo` from the card at the next hardware run (`renga-test.sh` records it when installed) confirms it |
| Futex-based waits in Mesa | Tested on the RTX 5070 2026-12-19 (kit `20261219-0f788aa1e9`, Renga `bf96ad32`); before in QEMU 2026-12-17 | Renga's `futex()` landed (R-3); `util/futex` and the RM back end's pending waits use it (Mesa `d214eccd`, `97b1cade`), with no polling fallback (the RM back end does not build without it). See the futex row under Workarounds |
| OpenCL (rusticl) | Renga's choice (R-20) | Quasar builds no Gallium driver; OpenCL on NVIDIA would be rusticl on Zink from Renga's `mesa` package, running on NVK |
| Pipeline/shader disk cache | Built (Mesa's, as on Linux) | Compiled in (`ENABLE_SHADER_CACHE`); `$HOME/.cache/mesa_shader_cache`, `MESA_SHADER_CACHE_DIR` and `MESA_SHADER_CACHE_DISABLE` as on Linux; not yet checked on the hardware |

## Video

| Area | State | Notes |
| --- | --- | --- |
| Vulkan Video in NVK | Built (row 12) | H.264 decode on the RM back end's NVDEC channel (`docs/VIDEO.md`); on with "Hardware video decoding" or `NVK_EXPERIMENTAL=video` |
| Media Kit hardware video back end | Built 2026-12-17 (`VideoAccel/`, `docs/VIDEO.md`); add-on load and version check run in QEMU (no device there) | Decoding needs the RTX 5070 |

## Power and system

| Area | State | Notes |
| --- | --- | --- |
| Clock and power management through GSP | Built (GSP's own); runtime power-down not offered | GSP firmware manages clocks and performance states itself, as with the open driver on Linux (the Graphics preferences show the performance state). The OS interface reports "no runtime power management", as Linux without CONFIG_PM does, so RM never powers the idle GPU down (RTD3); its mmap-revocation hooks answer so that the GPU stays powered should the idle machine run (`16461bb`, no panics). Powering down an idle GPU would need Renga's suspend support (F-37) |
| Temperature, fan, clocks, utilisation, VRAM reporting | Utilisation and VRAM Built 2026-12-17 (Graphics preferences, `90390ca`) | Temperature, fans and power: no control in the open RM headers |
| Suspend/resume hooks | Not started | Renga F-37 |
| Recovery from channel and GPU faults | Built 2026-12-17 | An RC error becomes `VK_ERROR_DEVICE_LOST` during CPU waits (0009); a channel with no progress for `NVK_NVRM_HANG_TIMEOUT` s (10) is stopped and reported lost (Mesa `54d147ad`, `docs/APP-INTEGRATION.md`). Not run on the RTX 5070. GSP itself not answering (RPC timeouts of about 6 s each, Xid 119) is RM's own handling, as on Linux |
| Quiet logging by default | Built 2026-12-17 (build VM, Renga `e5060875`) (kernel and accelerant); host-tested (NVK); VideoStreamsWsi patch applies (not used on this branch) | `verbose true` in the driver settings file, `NVK_NVRM_DEBUG`, `VIDEOSTREAMSWSI_DEBUG`. The accelerant logged a line for every hook call (`NvAccelerant::GetDisplayMode` and the rest, 19 hooks) to the syslog; it now does so only with `verbose true`. The kernel driver's own progress lines (module, driver and device start and stop, `open_gpu`/`close_gpu` on every NVKMS device, console access, UVM interrupts) are printed only with `verbose true` too, read when the module loads; every remaining line carries the `nvidia_gsp:` prefix. Errors and one-off events (PCI devices and BARs, firmware loaded, outputs found, cursor state) are logged as before |
| Remaining panic stubs (`nvidia_gsp/nvidia/stubs.c`) | Built `16461bb` | None outside NVLink/NVSwitch/IBM NPU/SPDM: implemented, safe answers or logged refusals (see the commit). The IMEX flag was a variable defined as a function, read as true |

## Renga integration

| Area | State | Notes |
| --- | --- | --- |
| Build and run unchanged on Renga | Tested on Renga `143b8c30` (2026-11-20); not yet on image `2026.12.14-batch18` | Next hardware step: `HANDOVER-LOCAL.md`, "Building and testing" |
| Mesa on a branch of `Techniix/mesa` (replacing `tools/patches/mesa-nvk`) | Done | Now `renga-26.3`; host tests pass against it; not built for Renga |
| `eventfd`/`memfd_create`/`epoll` paths in NVK and the SDKs | Checked 2026-12-17 | Mesa's `epoll`, `eventfd` and `inotify` users (`os_file.c`, `os_file_notify.c`) are Linux-only and not built for Haiku. `memfd_create()` is in Renga's libgnu, which Mesa's check did not link, so anonymous files (Wayland `wl_shm` buffers) were unlinked files on disk; Mesa `ee190e71` finds it there. The accelerant's `eventfd` (hot-plug, vblank) is Renga's libroot `eventfd` (R-17) |
| Game mode hook | Blocked | Renga F-50 |
| Graphics settings panel | Built 2026-12-17 (`GraphicsPrefs/`, `docs/graphics-prefs.md`); window, no-driver page and saving checked in the build VM (QEMU); settings code host-tested | GPU page and the settings' effect need the RTX 5070 |
| RengaPorts recipes | Built 2026-12-17 in the build VM (`packaging/rengaports`); submitted after a clean hardware run (as promised in RENGA-REQUESTS) | One recipe, `x11-drivers/quasar`: Quasar and its two pinned submodules, plus SPIRV-LLVM-Translator, SPIRV-Headers, libclc and Mesa's Rust crates as extra sources (build-time only, so nothing else needs publishing; `build-clc-deps.sh` builds offline with `CLC_SOURCES`). HaikuPorter built it in its chroot on Renga `e5060875` (LLVM 21.1.8); provides (`renga_package = 1`), requires, `nebula` conflict and the 16 files match `make-package.sh` (15 since ModesetTool's Deskbar entry went, 2026-12-18). The publishing config needs `VENDOR="Techniix"` |

## Questions for the maintainer

Each question has options, a recommendation and the working answer this
session follows until the maintainer answers here. Answered questions move
to Decisions.

**Q-M1 (2026-12-16): the run on image `2026.12.14-batch18`.** Nothing
since 2026-11-20 has run on the GPU; since 2026-12-17 it is all Built in
Quasar's build VM (QEMU), and `HANDOVER-LOCAL.md` lists what each change
should show on the hardware. The next results need the RTX 5070:
`./Build.sh`, `tools/make-package.sh`, `tools/install-package.sh`, reboot,
`tools/renga-test.sh run` (the steps in `HANDOVER-LOCAL.md`).
- Options: (a) run it as soon as convenient; (b) wait until more is written.
- Recommendation: (a). `futex-basic` decides whether Mesa's futex commits
  stay (if it fails, `git revert 8a434a4` restores the previous Mesa pin),
  and the OBS `push_sync` dump decides the next kernel and NVK work.
- Working answer: (a); meanwhile this session works on what needs no
  hardware.

**Q-M2 (2026-12-16): telling a kernel freeze from a blocked app_server when
OBS closes.** On 2026-11-20 closing OBS (hung GPU channel) froze the
machine, with no log. The report is now packed before OBS closes, and a
kernel panic leaves a Renga crash report (`kdl_unattended_restart`). A
deadlock leaves nothing, and the screen cannot show whether the kernel
still runs or only app_server waits on RM's lock.
- Options: (a) before closing OBS, log in over SSH from a second computer
  and keep `tail -f /var/log/syslog` running, then press Enter; (b) a
  serial console, if the board has a header; (c) neither: rely on the
  packed report and crash reports.
- Recommendation: (a) if a second computer is at hand: whether that
  session keeps printing after the freeze answers the question, and its
  last syslog lines show where the teardown stopped.
- Working answer: (c), until the maintainer says (a) or (b) is possible.
- Update 2026-12-18: the syslog now also says whether a descriptor was
  freed with interrupts disabled (`fbdb680`, HANDOVER-LOCAL known problem
  2), one candidate cause. With (a) that line, or its absence before the
  freeze, would be seen even if nothing is written to disk afterwards.

**Q-M3 (2026-12-16): packages for the Mesa syntax check on the Renga PC.**
`tools/crosscheck/run.sh` runs here (29 files, 0 failed against Renga
`e506087`, 2026-12-16). `tools/crosscheck/mesa.sh`, which checks NVK's RM
back end and the Renga WSI, needs Python `mako` and `yaml` and `cbindgen`;
the WSL system has no pip, venv or cargo, and installing them needs sudo.
- Options: (a) the maintainer runs
  `sudo apt install python3-mako python3-yaml cbindgen`; (b) nothing is
  installed and Mesa changes are checked only by the build on Renga.
- Recommendation: (a): Mesa changes are the ones most often written ahead
  of a hardware run.
- Working answer: (b) until the packages appear; Mesa changes are marked
  "Written", not "Syntax-checked".
- Update 2026-12-17: mostly moot. Since the build VM (R-22, M-28) every
  Mesa change is built for Haiku before it is committed, so it is Built,
  not only Written; the packages would only add a quicker check on the
  host. Close this question unless the maintainer wants that.

**Q-M4 (2026-12-18): ModesetTool in the Deskbar.** The package put the
upstream driver's mode-setting test in Applications → Quasar. It sets a
mode without asking to keep it (a mode the monitor cannot show leaves the
screen dark until a reboot), offers 1-bit and 8-bit colour spaces, and is
not translated; Renga's batch 21 Displays page sets modes with a
confirmation.
- Options: (a) keep it installed for testing, without the Deskbar entry;
  (b) give it a keep-or-revert confirmation and keep the entry; (c) stop
  shipping it.
- Recommendation: (a): it helps when testing modes on the hardware, and
  users find mode setting in the Control Panel.
- Working answer: (a), since 2026-12-18 (`tools/make-package.sh`).

**Q-M5 (2026-12-19): the GSP firmware's licence, before publishing.**
M-36 asks that the licences of the open modules and the GSP firmware be
shown and kept, and that Quasar's packages be published in RengaPorts.
The firmware files (`firmware/570.133.07/gsp_ga10x.bin`, `gsp_tu10x.bin`)
were taken unmodified from NVIDIA's `NVIDIA-Linux-x86_64-570.133.07.run`
(`8d3c64f`). Their terms are those of NVIDIA's licence inside that
installer, which the repository does not carry, and the package declares
only MIT and GPL v2. RM needs firmware of exactly its own release.
- Options:
  - (a) carry the licence text from that installer with the package
    (`licenses`, About, `docs/THIRD-PARTY-IMPORTS.md`), after the
    maintainer has read its redistribution terms;
  - (b) don't ship the firmware: Quasar Setup fetches NVIDIA's installer
    for the matching release from NVIDIA's site and extracts the two
    files, with the user's agreement, as some Linux distributions do;
  - (c) move to a driver release whose GSP firmware is in linux-firmware
    under its redistribution licence (`LICENSE.nvidia`), if one matches
    an open-modules release.
- Recommendation: (a) if the terms allow redistribution in a free
  operating system's repository, otherwise (b). (c) ties Quasar's RM
  version to linux-firmware's choices.
- Working answer: packages are built and tested as before, but none is
  published (RengaPorts, Renga Depot) until this is answered. Quasar
  Setup's About shows the open modules' licences and names the firmware's
  origin without stating its terms.

**Q-M6 (2026-12-19): the name of the Renga Vulkan view surface.** Mesa's
Renga WSI can now present into a `BView` through Renga's `GpuSurface`
(Mesa `f9b87a08`, `7fcdbc00df6`). For now the view reaches Mesa in a private struct
chained to the swapchain (`0x52474103`). Applications and the RengaWsi
layer can only use it once it is a Vulkan surface extension
(`vkCreate…SurfaceKHR/EXT` taking a `BView`). A surface type is known to
the Vulkan loader, so the extension needs a registered name and
structure types, and a loader change in Renga's `vulkan_loader`.
Renga's `gpu-stack.md` decision 2 says the name is agreed with X547
(VideoStreamsWsi's author) and then registered with Khronos. Talking to
X547 and to Khronos is for the maintainer.
- Options:
  - (a) the maintainer asks X547 for one name for Haiku and Renga
    (for instance `VK_HAIKU_view_surface`), then registers it;
  - (b) a Renga-only name (`VK_RENGA_view_surface`), registered by the
    maintainer, without waiting for X547;
  - (c) no extension yet: the private struct stays, used by
    `tests/renga-surface` and by programs that opt in.
- Recommendation: (a). One name lets programs written for Haiku run on
  Renga unchanged, and X547's VideoStreamsWsi is what Haiku programs use
  today.
- Working answer: (c). Nothing outside Quasar's tests depends on the
  struct, so moving to (a) or (b) later breaks nothing. Quasar writes
  the extension's Mesa and loader parts once the name is decided.
