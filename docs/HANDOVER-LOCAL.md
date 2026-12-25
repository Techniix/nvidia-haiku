# Handover to the local Quasar session (2026-12-16)

This file is for the session that continues Quasar on the maintainer's Renga
PC. It covers what is not already in the other documents. Read it together
with, in this order:

1. `docs/RENGA-STATUS.md`: states of each area, and the standing decisions
   (including the rules for AI-written Mesa/NVK changes).
2. `docs/RENGA-REQUESTS.md`: requests to Renga (R-1 to R-21) and the answers
   to Renga's `docs/design/gpu-stack.md`.
3. `docs/APP-INTEGRATION.md`, `docs/RENGA-TESTING.md`, `docs/RENGA-WSI.md`,
   `docs/VIDEO.md`, `docs/event-sync.md`, `docs/hardware-cursor.md` as
   needed.
4. Renga's side: `docs/partners/QUASAR.md` in `Techniix/haiku` (branch
   `ce/main`; the Status line first), `3rdparty/ce/PORTING.md`,
   `docs/design/gpu-stack.md`, and in `RENGA_MASTER_ROADMAP.md` only the
   top, section 1.2, decision rows that mention Quasar, F-35, F-47, F-58 and
   the batch 20 GPU item. Renga's note update of 2026-12-15 was on branch
   `batch/20-partner-status` and had not reached `QUASAR.md` on `ce/main`
   (`e506087`) when this was written: check which is current.

## State at handover

- Quasar: `Techniix/nvidia-haiku`, branch `renga`. The handover commit is
  the latest; before it, `8a434a4`.
- Mesa: `Techniix/mesa`, branch `renga-26.3`, at `97b1cade` (the
  `mesa-nvk` submodule pin) at handover; pinned at `920f4e87` since (per-program hang timeouts in `e238e5db`; bounded GPU name copies and no `DRF_MASK` warning in `920f4e87`).
  The `mesa-nvk` gitlink is the current pin.
- No work in progress: everything is committed and pushed. There is no
  `renga-wip-handover` branch, and no uncommitted change in either
  repository.
- Nothing from 2026-12-14 on has been run on the RTX 5070. At handover none
  of it had been built for Renga either; since 2026-12-17 Quasar's build VM
  (R-22) builds all of it (`Build.sh` exits 0, no warnings in Quasar's own
  sources), so RENGA-STATUS marks it "Built".
  The last hardware run was 2026-11-20 on image `143b8c30` (results in
  `RENGA-STATUS.md`).

## What was done since the last hardware run (2026-12-14)

All on `renga` unless noted; each commit message has the details.

1. `8b926c0` RENGA-REQUESTS caught up with Renga's status of 2026-12-14.
2. `6466f85` R-20, Quasar's step: Quasar no longer builds or ships Zink,
   libglvnd or `libEGL_mesa`. OpenGL on NVIDIA is Zink from Renga's own
   `mesa` package (26.3.0-102 or newer), running on NVK through the Vulkan
   loader. The package `provides` only `quasar`, and `requires`
   `mesa >= 26.3.0` (Renga's package guard M-4 refuses a package that
   provides a Renga package's `lib:` names). `tools/build-glvnd-deps.sh`
   is deleted. `tests/build.sh` builds `egl-surfaceless-threads` against
   the EGL headers in `mesa-nvk/include` and Renga's `libEGL.so.1`.
3. `6ef3918`, `2293139`: the temporary `__has_include` guards for
   `<syncobj_module.h>` and `MultiHead.h` v2 are removed (an older
   `MultiHead.h` is now a build error).
4. `tests/futex-basic.c` (in the batch 18 commit): checks Renga's
   `futex()` the way Mesa calls it, plus timeouts, wake counts, bitsets,
   requeue, a word shared with a forked child, and a ping-pong timing
   against a pthread mutex and condition variable (baseline, not
   pass/fail). Passes on Linux 6.x. `renga-test.sh` runs it first.
   `renga-setup.sh` now requires image `2026.12.14-batch18` or newer
   (checks `<sys/futex.h>`).
5. `a2ec5f4`: answers to the six decisions of `gpu-stack.md`, and five
   points Quasar would design differently (GPU compositor needed for
   "no CPU copy"; same-device syncobj waits stay on the GPU; release
   events separate from completion events; Linux programs on NVIDIA
   cannot use upstream NVK, so Quasar proposes its NVK-on-RM built for
   Linux as a Renguin GPU extension; hang recovery before NVK
   presentation is relied on). Renga said it will reply in `QUASAR.md`.
6. `8281d31`: the `user_fd_kernel_ioctl()` note. Renga's note of
   2026-12-15 asked Quasar to drop two hand-written C++ declarations in
   `BaseDevice.cpp` and `KmsDevice.cpp`; they were already removed in
   `497c213` (2026-11-13), and both files include `<fs/fd.h>`. Renga's
   note may still list them; nothing is left to change on Quasar's side.
7. Mesa `d214eccd` (`util/futex` uses Renga's `futex()` on Haiku, outside
   `src/nouveau`) and `97b1cade` (the RM back end's `VK_SYNC_WAIT_PENDING`
   waits sleep on a per-device futex word instead of polling every
   250 us); Quasar `8a434a4` pins it. Written at the maintainer's request
   before `futex-basic` had run on Renga.

## Decisions the maintainer gave (also recorded in RENGA-STATUS)

- Quasar is a native Renga driver, optimised for Renga. No workarounds for
  missing or wrong Renga interfaces: file a request in
  `RENGA-REQUESTS.md` with the next free number (R-22 is next), marked
  BLOCKER if it blocks. A temporary workaround only with the maintainer's
  agreement, naming the request, removed when Renga lands the fix.
- Ownership: Quasar owns the NVIDIA kernel driver, the accelerant, NVK's
  RM back end and the Renga WSI layer. Renga owns `GpuPresent.h`,
  `MultiHead.h`, the syncobj module, app_server, the compositor, Mesa
  packaging, Renguin and `/dev/dri`.
- Renga's Mesa is a protected package. NVK ships as an add-on (an ICD
  next to Renga's Mesa). Never ship a replacement mesa, libglvnd or
  `libEGL_mesa`.
- Work on `renga` only. Never touch `master`, the stock Haiku branches or
  upstream tags; never force-push; never delete branches. Never push to
  `Techniix/haiku`.
- Commits: explicit paths (`git add -- <paths>`, `git commit -- <paths>`;
  a submodule pin needs `git add` and then a plain `git commit` with
  only the intended paths staged), detailed messages, ending with the
  attribution trailers the sessions have used.
- Test labels: "Tested on the RTX 5070" (date and revision), "Built",
  "Written", "Blocked (on what)", "Not started". QEMU or build-only
  results are never reported as hardware results. Measure before and after
  every performance change.
- Every user-facing feature ships with its GUI and an on/off setting with a
  sensible default.
- Docs professional and impersonal; the handle "Techniix" in docs, commits
  and package metadata. Upstream reports are written by the maintainer.
- Licences: open source preferred and named; MIT/BSD/ISC fine; no GPL in
  the kernel core; record every import.
- Keep `RENGA-STATUS.md`, `RENGA-REQUESTS.md` and `APP-INTEGRATION.md`
  current after every piece.
- **NVK and `src/nouveau` (2026-12-14):** Mesa's `AGENTS.md` asks AI agents
  not to change `src/nouveau`; the maintainer decided the fork continues,
  under these rules:
  1. Nothing from `src/nouveau`, or anything else AI-written, goes to
     Mesa's GitLab or to nouveau developers. The maintainer writes or
     rewrites anything for upstream and sends it himself.
  2. Every commit touching `src/nouveau` carries `Generated-by: LLM` and the
     marker line (`Biblioklept: ...`, as in the existing commits), on a
     clearly named Renga-specific branch (`renga-26.3`).
  3. Smallest possible footprint in `src/nouveau`: Renga/Haiku logic goes
     in Quasar's code, Mesa's Haiku platform files, `src/util` or a Renga
     winsys layer; inside `src/nouveau` only thin hooks or the RM back end
     (`src/nouveau/vulkan/nvkmd/nvrm`, Quasar's own). The reason for each
     change goes in its commit message.
  4. Never disassemble or analyse NVIDIA's proprietary binaries, and never
     use tools that do. Only NVIDIA's open kernel modules, open headers and
     public documentation.
- Mesa: nothing goes to Mesa's GitLab, and all Mesa fork commits carry
  `Generated-by: LLM` and the marker line.

## Done in the local session (2026-12-16 to 18), all Built, none run on the GPU

Built in the build VM (`~/quasar/buildvm.sh`, QEMU, no NVIDIA GPU); what
QEMU could check is in each commit. On the next hardware run,
`renga-test.sh` covers the new steps; the rest is listed per row in
`RENGA-STATUS.md`.

- Presentation: Wayland windows from NVK without libdrm (Mesa `e3ddc32d`,
  `0c4bbe1`); `QUASAR_FRAMETIMES` frame-time summaries (Mesa `b4696288`,
  `0d5664c`).
- Vulkan: `VK_EXT_map_memory_placed` (kernel `34e03a6`, Mesa `54278800`);
  image compression, opt-in (Mesa `43f89073`, `517a88c`).
- Display: VRR at mode set (`fea4e89`); DisplayPort MST outputs
  (`3c6d9c6`, `850cffc`); HDMI/DP audio filed as R-23 (`3f9c67b`).
- Graphics preferences (`45124d6` and later): GPU page with load
  (`90390ca`); settings for hang recovery, video decoding, image
  compression, hardware cursor, detailed log.
- Media Kit video back end `nvk` (`46788b9`, Mesa `6ada7a9c`).
- Kernel OS hooks that were empty: rc timer, so RM's 1 Hz callbacks and
  channel watchdog run (`c7df4f9`); CPU count and number (`bd0115a`);
  pid info (`6b17bbe`); write-combine flush (`f714dab`). These change
  runtime behaviour on the GPU: read the syslog of the next run for new
  RM messages.
- Later on 2026-12-17: MST numbering host-tested (`4f45e06`); gamma ramps
  per output, driver side waiting for Renga's call (R-11, `8ac181f`);
  monitor brightness over DDC/CI, opt-in, with RM's I2C adapters now
  registered in the kernel (`551981f`) and a read-only `ddc-probe` step
  (`df8bc79`); `make-package.sh --stage` for a future RengaPorts recipe
  (`c11c0eb`); Mesa's `memfd_create` from libgnu (Mesa `ee190e71`).
  Registering the I2C adapters is also new runtime behaviour: RM now
  keeps them, and the syslog of the next run should show no I2C errors.
- Still later on 2026-12-17: the RengaPorts recipe builds with
  HaikuPorter in the build VM (`6450bcd`, not submitted); Quasar's own
  sources build without warnings, and the last two RM panics outside
  `stubs.c` are gone (`9554deb`); accelerant hook traces only with
  `verbose` (`42cbd6a`); HDR signalling per output, driver side waiting
  for Renga's call (R-15, `d8290b1`). With an HDR monitor on the next
  hardware run, `SupportsHdr` should be true for it (nothing turns HDR
  on until Renga's call exists). The Graphics preferences gained a
  Displays page (`4b328c8`); `renga-test.sh`'s `display-report` step
  prints the same for the report (name, bits per colour now and at most,
  HDR, variable refresh): compare it with the monitors actually attached.
  A kernel module of another release (an update not yet rebooted into)
  now makes the accelerant fail at load with "the kernel module is
  release X, not 570.133.07 (reboot after an update?)" in the syslog
  (`7d78e00` and the RM check after it), instead of running on.
- 2026-12-18, runtime changes for the next hardware run to watch:
  - RM's descriptor references hold the descriptor and are released on
    a queue of their own ("nvidia file release" thread), RM refuses
    another driver's or the wrong kind of descriptor (`e8d9d10`). Every
    NVK memory mapping goes through this: `vkcube` and the OBS run must
    map memory as before; a failure shows as NVK mapping errors.
  - The modeset interface lists the GPUs and keeps NVKMS's suspend
    callbacks (`ca85185`).
  - The boot console RM reserves is height x pitch and only on the GPU
    showing it (`ea18be7`): the boot screen must stay intact up to the
    first mode set; with `verbose true` no "boot frame buffer ... is not
    this GPU's" line on a one-GPU machine.
  - The accelerant drives the GPU app_server opened and reports video
    memory (`839ecb4`); one GPU behaves as before.
  - The Graphics preferences show the PCI Express link (`98901a7`): an
    RTX 5070 in a PCIe 5 x16 slot reads "at most 5.0 x16" (lower "now"
    when idle). Graphics panel icon (`3ab1688`). R-24 filed.
  - `renga-test.sh` has a `gpu-report` step (`tests/gpu-report`): the GPU
    page's data in the report (video memory, load, performance state,
    PCI Express link), built against the SDK the build installed.
  - `summary.txt` ends with NOTE lines for the driver's diagnostic lines
    found after the tests (console judged not this GPU's, a descriptor
    freed with interrupts disabled, a reference released without the
    queue, RM events with data, a release mismatch, Xid errors, `[!]`
    errors): read them first.
  - The GPU tests load NVK only (`7e24895`): `summary.txt` starts with
    "NOTE GPU tests use NVK only (<manifest>)", or "FAIL nvk-manifest" if
    the package's manifest is missing. A "FAIL egl-threads… ran on …, not
    Zink on NVK" line means Mesa fell back to llvmpipe: that run's PASS
    says nothing about the GPU. In the build VM, without NVK, every
    Vulkan and EGL test had passed on llvmpipe before this.
  - After a freeze: `tools/renga-test.sh collect` once rebooted. Its
    `summary.txt` has the same NOTE lines for each log, labelled
    (`syslog`, `previous_syslog`, `syslog.1`): a "freed with interrupts
    disabled" line in the previous boot's is the known-problem-2 lead.
  - Graphics preferences with the driver loaded, by hand: the GPU and
    Displays pages show their data (the build VM only reaches "The NVIDIA
    driver is not loaded"). Then the same at a large font: Appearance, all
    fonts at 20 points; the window must fit the screen and nothing may be
    cut off (the Settings page fits since `2ece25f`); put the fonts back.
    The notes follow a dark palette since `493de5b`.
  - The accelerant has a vertical retrace semaphore
    (`B_ACCELERANT_RETRACE_SEMAPHORE`, `accelerant/NvRetrace.cpp`), opt-in:
    Graphics preferences, Settings, "Sync drawing to the screen's refresh
    (experimental)", then restart the desktop. Renga's tear-free drawing
    (`batch/21-kasen-tearfree`, M-30, not merged on 2026-12-18) copies
    each frame right after it; without the semaphore it paces by a timer
    and can still tear. On a Renga image with that batch, with the switch
    on: a window dragged quickly shows no tear line, and app_server's
    private `front_copy_stats` report the pacing as `B_TEAR_FREE_RETRACE`
    (`_TIMER` with it off; Renga's `front_copy_test` reads them). The
    syslog has
    "vertical retrace semaphore enabled", and no "NVKMS refused vblank
    events" line. With the switch on, app_server's team has a thread that
    wakes at every vblank; the first keystroke after an idle moment must
    show at once.
    `renga-test.sh run` has a `retrace-probe` step
    (`tests/retrace-probe`): SKIPPED while the switch is off; with it on
    and the desktop restarted, it waits on `BScreen::WaitForRetrace` 120
    times and passes when the median interval is the mode's refresh period
    (within 10 %) with at most 5 waits timed out. So for this check, run
    once more after turning the switch on. In the build VM only the skip
    was run (QEMU's driver has no retrace semaphore).
  - Renga's composited desktop (Kasen phase 2, `batch/21-kasen-compositor`,
    PR #224, not merged on 2026-12-19) waits on the same semaphore once
    per frame, through `WaitForRetrace()`. It builds the frame, waits for
    the retrace and copies; without the semaphore it paces by a timer. On
    an image with that batch, the syslog says "app_server: compositor
    paced by the vertical retrace" with the switch on, and "... by a
    timer" with it off. Whether the switch should default to on is decided
    after this run.
- **DRM render node and Linux-encoded RM requests (GPU item step 2,
  2026-12-19).** `nvidia_gsp` publishes `dri/renderD<128+N>` for GPU N
  (`nvidia/RenderNode.cpp`). It answers `DRM_IOCTL_VERSION` (nvidia-drm,
  20160202, "NVIDIA DRM driver", 0.0.0), `GET_UNIQUE`
  (`pci:0000:<bus>:<slot>.<fn>`, Linux's length rule), `GET_CAP`
  (sync objects and timelines with Renga's module; no PRIME yet) and the
  syncobj requests (`nvidia/DrmRenderNode.cpp`, host-tested by
  `tests/drm-render-node/run.sh`). Opening it does no RM work. It takes
  kernel callers (Renguin) as well as programs. nvidia-drm's own requests
  answer `ENOTTY`. `nvidiactl` and `nvidia<N>` also take RM requests in
  Linux's encoding (`_IOWR('F', NV_ESC_*, size)` and
  `NV_ESC_IOCTL_XFER_CMD`), for Linux RM clients under Renguin. Mapping
  their memory waits on R-28 (no `mmap()` on a device yet). On the RTX
  5070: `ls /dev/dri` shows `renderD128`, and
  `tests/drm-render-node/run.sh` on Renga builds `drm-node-probe`. Run it
  as `drm-node-probe /dev/dri/renderD128`: every line PASS. Then NVK and
  Graphics must work as before, since the native RM path is unchanged.
- **Event sequence numbers (2026-12-19).** `<GpuPresent.h>` flip and
  vblank events carry `sequence`, the head's vblank count from RM; it was
  always 0 before (`accelerant/NvPresent.cpp`, `Sequence()`).
  - On the RTX 5070, with a client of repeating vblank events (Renga's
    composited desktop, or its GpuPresent tests): consecutive events'
    `sequence` goes up by 1 per vblank, and a flip's completion carries
    the count of the vblank it landed on.
  - If the syslog says "NvPresent: no vblank counter", RM refused the
    display object: events carry 0 again, and the reason follows.
- **Quasar Setup (M-36, 2026-12-19; `docs/QUASAR-SETUP.md`).**
  `quasar-setup` (detect, scan, install, verify, repair, remove) and the
  "Quasar Setup" window are in the `quasar_setup` package
  (`tools/make-package.sh --setup`). Host-tested (114 checks) and QEMU
  Tested with a stubbed GPU (`tests/quasar-setup/qemu.sh`).
  - On the RTX 5070, after a run's driver install, check these:
    - `quasar-setup detect` names the card as supported.
    - `quasar-setup scan` lists only what is really left over.
    - `quasar-setup verify` gives PASS for package, GPU, firmware,
      kernel driver, driver errors, accelerant and Vulkan.
    - "GL (Zink)" names Zink on NVK (`zink Vulkan ...(NVIDIA GeForce
      RTX 5070 (NVK ...))`); "render test" passes.
  - Report any FAIL with its line. The report is saved as
    `~/config/settings/quasar/verify.txt`.
  - Installing with Setup itself (`quasar-setup install <hpkg>`, then a
    restart and `quasar-setup verify --after-restart`) is the full path.
    Its backup and journal are in `~/quasar-backups` and the settings
    folder.

## Open requests to Renga

Full table in `RENGA-REQUESTS.md`. The ones that matter next:

| Request | Status at handover |
|---|---|
| R-3 `futex()` | Landed (Renga `08402b1570`, image `2026.12.14-batch18`). Quasar uses it (Mesa `d214eccd`, `97b1cade`). Not yet "tested": mark "Landed, tested" once `futex-basic` passes on the RTX 5070 |
| R-18 GPU fences in the syncobj module (kernel side) | Open; Quasar's NVK use of syncobjs follows it |
| R-7 to R-13, R-15 | Decided for batch 20 with the GPU stack (Renga's A-13) |
| R-20 Mesa and libglvnd from Renga | Renga's side done (batch 17); Quasar's side Built 2026-12-17 (no Zink, libglvnd or `libEGL_mesa` in the package; requires `mesa >= 26.3.0`), packaged in the build VM |
| R-21 `futex()` on a driver-mapped page shared between processes | Asked 2026-12-14, a question, not a blocker. Answer decides whether the last 250 us re-checks in NVK's pending waits can go |
| gpu-stack.md | Answered 2026-12-14 (`a2ec5f4`); Renga's reply expected in `QUASAR.md` |
| R-23 HDMI and DisplayPort audio | Filed 2026-12-17 (P2): Renga's PCI quirk for the GPU's HD Audio function and NVIDIA codecs in `hda`; Quasar's side needs nothing |
| R-24 Control Panel pages from add-on packages | Filed 2026-12-18 (P2): Renga's batch 21 Control Panel lists Quasar's Graphics preferences as "a preference app from Haiku" and its search finds none of its settings; asks for a page file an add-on package installs |
| R-25 Uninstall without autoremove, for one call | Filed 2026-12-18 (P3): Renga's unmerged `batch/21-renku-pkgkit` autoremoves dependencies on uninstall; Quasar's install and restore scripts uninstall then install, so a restore without network would fail; asks for `--keep-dependencies` or a one-transaction replace, and confirmation that a package installed from a file counts as explicit |
| R-26 `copy_buffer()` targets the driver allocates | Filed 2026-12-19 (P1, before Renga's GPU item step 3): `GpuPresent.h` v2 copies into an area of app_server's, which on RM needs R-5's long-term pinning; asks for a driver-allocated target hook beside it. The rest of v2, `GpuSurface.h` and `generic/syncobj/v2` checked and fine for RM |
| R-27 What Quasar Setup needs from Renga | Filed 2026-12-19 (P1 for M-36): driver choice per device (disable Haiku's `nvidia` for the card; switch-verify-revert with Quasar's verifier), a Renga Doctor drop-in report, a reason on the install's restore point |
| R-28 Renguin `mmap()` on a device descriptor | Filed 2026-12-19 (P2, before any Linux program uses the GPU): RM clients map with `mmap()` on `nvidiactl` or `nvidia<N>`; Haiku devices have no mmap hook. Quasar's own part of step 2a: publish `dri/renderD<128+N>` (VERSION as `nvidia-drm`, GET_UNIQUE, GET_CAP, syncobj) and accept Linux's `'F'` encoding on the RM nodes |

## Building and testing

**Disk floor (M-47, M-48, 2026-12-20).** On 2026-12-20 at 07:01 EST the
whole WSL VM stopped because Windows' C: was full (ext4.vhdx could not
grow). Since then:

- Before every build, build VM start or run, and kit build:
  `~/renga/disk-guard.sh check`. Exit 1 means below the floor (C: 15 GB,
  WSL 60 GB): start nothing; free space you created first.
- Status lines carry `~/renga/disk-guard.sh status`.
- Never `wsl --shutdown`; the maintainer compacts the virtual disk when
  both sessions are idle.
- Never delete an unprocessed file in `C:\Quasar\reports\`; keep only the
  newest kit in `C:\Quasar\kit\`.
- A Windows task ("Renga session watchdog") restarts the sessions when a
  tmux window is missing; after that, recreate the hourly re-prompt and go
  on from these notes.
- Checked after the stop (2026-12-20): `git fsck` clean, no empty files in
  the tree, kit v5 on C: matches its sha256, the build VM's `data.qcow2`
  passes `qemu-img check`. The VM was running (idle) at 07:01; at its
  next boot (2026-12-24, above the floor again) `checkfs -c` found /boot
  and /Ports sound (0 blocks not allocated or set twice; 8 and 5 blocks
  that could be freed), and the build and install trees have no empty or
  non-ELF objects.

On the Renga PC (image `2026.12.14-batch18` or newer, `haiku_devel`
installed):

```sh
cd nvidia-haiku && git pull
tools/renga-test.sh setup  # once: checks the image, installs build deps (FFmpeg's
                           # for the video back end too), submodules, builds
                           # libclc/SPIRV deps into deps.x86_64
tools/renga-test.sh build  # Build.sh, make-package.sh, install-package.sh
                           # (replaces nebula/older quasar), verbose driver log
# reboot
tools/renga-test.sh run    # the tests; packs ~/quasar-report-<date>.zip
                           # (run --video adds GPU video decode, last and
                           # after the report is packed: it can hang the
                           # machine)
# after a freeze, once rebooted:
tools/renga-test.sh collect
```

Since 2026-12-19, `run` and `collect` put the report on the Desktop:
`quasar-report-<date>.txt` (the file to send) and every log in
`quasar-report-<date>.tar.gz`.

**Hardware test kit (M-37).** The maintainer's run needs no build on the
Renga PC. To make a new kit:
1. Commit.
2. Run `~/quasar/buildvm.sh sync`, then `./Build.sh` in the VM.
3. Run `KIT_REVISION=<git short revision> KIT_MESA_REVISION=<mesa-nvk
   revision> tools/make-kit.sh` in the VM (the synced tree has no `.git`).
   It makes `kit.x86_64/quasar-kit-<date>-<revision>/` and a `.tar.gz`.
4. Run `tests/kit/qemu.sh <the .tar.gz>` in the VM: 26 checks with a
   stubbed RTX 5070, install to uninstall.
5. Copy the `.tar.gz` out (`buildvm.sh get`) and unpack it into
   `/mnt/c/Quasar/kit/`, replacing the older kit: C: is nearly full, so
   keep one kit there.
6. Update the kit line in `RENGA-STATUS.md`.

The kit's scripts are in `packaging/kit/`. From a kit, `renga-test.sh`
takes its programs from the kit's `bin/` and `quasar-setup` from the
installed package.

Without a mode, `renga-test.sh` only prints its usage. The steps
`build` runs can also be run by hand: `./Build.sh`,
`tools/make-package.sh`, `tools/install-package.sh`.

- `DEBUG_BUILD=1 ./Build.sh` builds -O0 with assertions.
- `tests/build.sh` builds the user-space tests on their own
  (`futex-basic`, `vk-binary-wait-reuse`, `vk-sync-fd`, `vk-map-placed`,
  `vk-external-share`, `vk-wayland-present`, `egl-surfaceless-threads`);
  `tests/build.sh run` also runs them all, for a quick check outside
  `renga-test.sh` (without its NVK-only setting or its summary).
- `renga-test.sh` runs OBS with `NVK_DEBUG=push_sync` and
  `NVK_NVRM_PUSH_SYNC_TIMEOUT=10` (Mesa `97591822`) and packs the report
  before killing OBS (closing OBS froze the machine last time).
- Syntax checks on any machine with clang (no Haiku needed):
  `HAIKU_TREE=<Renga checkout> tools/crosscheck/run.sh [files]` for the
  kernel driver and accelerant (needs the `open-gpu-kernel-modules`
  submodule), and `MESA_TREE=<mesa checkout> HAIKU_TREE=<Renga checkout>
  tools/crosscheck/mesa.sh [files]` for NVK's RM back end and the WSI
  (needs python3 `mako` and `pyyaml`, and `cbindgen`). Without the
  `mesa-nvk` submodule checked out, `run.sh` without arguments reports
  failures for files needing Vulkan headers; that is the missing
  submodule, not the code.
- Toolchain: Renga's system GCC and meson/ninja from the image, Mesa
  configured by `Build.sh` (`-Dplatforms=wayland -Degl=disabled
  -Dglvnd=disabled`, NVK only); `renga-setup.sh` names anything missing.
- Hardware: RTX 5070 (GB205, `10DE:2F04`), Ryzen 5 7600X. NVIDIA open
  kernel modules 570.133.07.

## Known problems

1. **OBS hangs the GPU:** the exec channel stops at fence 13 of 14, with no
   RC error and no pending acquire; ringing the doorbell again does nothing
   (2026-11-20). The next run's push_sync dump should show the push buffer
   that hangs.
   **Probably the `fork()` bug (2a), fixed since 3204db68b9:** same
   signature, one fence short, no RC error, the doorbell does nothing,
   and a freeze on close. OBS starts subprocesses with `posix_spawn()`
   plus file actions (`libobs/util/pipe-posix.c`, e.g. `obs-ffmpeg-mux`
   when recording starts), and Haiku's `posix_spawn()` forks when given
   file actions (OBS's own `gl-haiku.c` says so). Read in OBS's `renga`
   branch at `d85e4a6`. QEMU Tested 2026-12-20:
   `tests/fork-device-map/run.sh --plain spawn` shows that the
   `posix_spawn()` path panics at exit without `B_SHARED_AREA`, like
   `fork()`. Confirm with an OBS run on kit
   v4: no hang after a recording starts, and no freeze on close.
2. **Freeze when a process with a hung channel exits** (closing OBS froze
   the machine). Kernel/RM teardown; hang recovery must not take
   app_server down. Read from the code (2026-12-18): Haiku removes a dead
   team's address space first and frees its descriptors when the last
   team reference goes (`Team::~Team`), in whichever thread drops it; RM's
   cleanup of a hung channel then runs there and can wait seconds. If that
   thread had interrupts disabled, that would look like a freeze. Since
   `fbdb680` such a free goes to the release queue, and the syslog
   says "a descriptor was freed with interrupts disabled" the first time:
   if the freeze recurs without that line, the cause is elsewhere (RM's
   own channel teardown with the GPU hung; the rc timer from `c7df4f9` is
   also new since the freeze).
2a. **Fixed, Tested on the RTX 5070 2026-12-20** (kit v5, `test.sh
   --risky`: `vk-process-phases`, `vk-external-share` and
   `vk-wayland-present` pass, no freeze). The history:
   **`vk-external-share` hangs, then the machine freezes** (RTX 5070,
   2026-12-19, kit `20261219-0f788aa1e9` on Renga `bf96ad32`; twice,
   reports `quasar-report-20261219-125639` and `-131312` in
   `C:\Quasar\reports\quasar-runs3-20261219.zip`). The child imports the
   parent's semaphore, signals it from its queue (done) and exits. The
   parent's wait on it then never completes:
   - NVK's stall report shows the parent's exec channel at fence 1 of 2;
   - its acquire on the shared page's payload reads 1 from the CPU, so it
     is satisfied there;
   - ringing the doorbell again does not help.
   The machine froze at about 10 s, when NVK's hang recovery or the
   test's own timeout ends the process. Nothing after 8 s reached the
   disk, and no crash report was kept. Known problem 2 (a freeze when a
   process with a hung channel exits) reproduced by a small test.
   **Cause found, fix Built (kit v3):** the test is the only one that
   calls `fork()`. Renga's `fork()` copied the parent's GPU mappings
   copy-on-write (they lacked `B_SHARED_AREA`). After that, the parent's
   doorbell and GPFIFO writes went to private RAM pages, and the GPU
   never saw the second submit. The driver now maps with `B_SHARED_AREA`
   (`nvidia_gsp/nvidia/BaseDevice.cpp`, `NV_HAIKU_MAP`); Renga request
   R-30. To confirm on hardware: `vk-process-phases`, where phase E is
   the first GPU job after a fork, and `vk-external-share` should pass.
   **The freeze, too (QEMU Tested 2026-12-19):** `tests/fork-device-map`
   reproduces both halves with a test driver. Without `B_SHARED_AREA`, the
   write after `fork()` is lost, and the program's exit panics the kernel
   ("page still has mappings", in `team_delete_team()`). With it, both
   are fine. On the RTX 5070 the kernel debugger sat on a screen the GPU
   owned, which looked like a freeze; R-30 is now P1. Known problem 2
   (the OBS freeze on exit) may be the same if OBS forks; the kit v4
   run tells. `bash tests/fork-device-map/run.sh` runs the shared case;
   `--plain` also runs the unshared one, which panics the VM.
3. **Unverified:** whether NVIDIA's version-matched Linux user space would
   run under Renguin on `/dev/nvidiactl` and `/dev/nvidia<N>`. A design
   idea in the gpu-stack answers only.
4. **If `futex-basic` fails** on batch 18, the futex Mesa commits will make
   NVK misbehave too: `git revert 8a434a4` restores the previous Mesa pin,
   then report the failure to Renga (R-3).
5. `tests/build.x86_64` is a committed build output directory from earlier
   sessions; leave it unless the maintainer says otherwise.

## Ideas not yet written down elsewhere

- Once R-21 is answered yes, move a shareable sync's pending wait to a
  futex word in its shared GART page and drop `NVRM_SYNC_POLL_US`.
- `futex-basic`'s ping-pong numbers, and `vk-binary-wait-reuse` plus OBS
  frame times before and after `97b1cade`, are the measurements for the
  futex change (the previous run on 2026-11-20 is the "before").
- Offer `d214eccd` (`util/futex` on Haiku) to Renga for its own mesa
  package once it is tested; it is Renga's choice.

## Next steps, in order

**Paused 2026-12-24 about 18:25 EST** at the maintainer's request (passed
on by the Renga session): no builds, VM runs or hourly checks until the
maintainer says to resume. Stopped at a clean point: everything committed
and pushed, the build VM stopped, kit v6 (`20261224-38cf6947c4`) on C:,
the hourly re-prompt removed. On resuming: recreate the hourly re-prompt,
check `C:\Quasar\reports\` newest-first, then Renga's PR #232 and the
integration merge (`infra/merge-batch21-rest`, not merged at the pause).
Neither `~/quasar/keepalive.sh`'s idle line ("Continue with the next item
...") nor the session-start line after a restart is the maintainer's
resume: stay paused, and do not recreate the hourly re-prompt, until he
says so himself.


Updated 2026-12-19 from `RENGA-STATUS.md`'s M-27 checklist. Everything
below that needs no hardware is either Built or waiting on Renga or the
maintainer, so the hardware run comes first.

**On the RTX 5070 (the maintainer's run):**

0. First kit run done 2026-12-19 (RENGA-STATUS: the driver boots and
   verifies, GL through Zink and five GPU tests pass, `vk-external-share`
   hangs and freezes the machine; known problem 2a). Kit v2: the test
   programs run from copies (the copy through Windows and USB dropped
   their executable bits, so the first run skipped every probe),
   `vk-process-phases` and `vk-external-share` last, after the report.
   Kit v3 adds the `fork()` fix (known problem 2a). M-42 (Renga's
   QUASAR.md, 2026-12-19, highest priority) is done on Quasar's side
   (RENGA-REQUESTS' M-42 note; RENGA-STATUS rows 5a and 5b). Kit v4 adds
   a skip list, `--only`, `--risky` (the tests that froze), `--soak
   <minutes>`, synced progress, a live kernel log, and the driver's WPR2
   check with a function-level reset, plus its logging. Addenda 9-11: the
   PC also reset under Windows, so draw no conclusion from the second
   reset until the maintainer's power-off check. M-47/M-48: no build or
   VM run below the disk floor (see "Building and testing"). R-31 asks Renga for a
   shutdown hook. M-45 (2026-12-20, QUASAR.md `45230ff31e`: do not wait
   for the kit run): items 2-4 done (RENGA-REQUESTS' M-45 note); item 1's
   teardown at shutdown waits on R-31, now a BLOCKER.
1. Kit v5 ran on 2026-12-20 (normal and `--risky`): every step passed
   (RENGA-STATUS' last-run paragraph). For the next run, ask for: "Sync
   drawing to the screen's refresh" on in the Graphics preferences and a
   desktop restart (for `retrace-probe`), `--obs <OBS bin dir>` with a
   recording (known problem 1), and `--soak 30`. In gpu-report, read the
   "load unknown:" line (RENGA-STATUS row 10, M-49's load gap).
   The maintainer runs the M-37 test kit
   (`C:\Quasar\kit\quasar-kit-20261224-38cf6947c4\`, its README's 7
   steps) on image `2026.12.16-batch19-audio-preview`, and puts the report
   in `C:\Quasar\reports\` (WSL `/mnt/c/Quasar/reports/`). Look there at
   every hourly check. Record what a report shows as Tested on the RTX
   5070 (the maintainer's run), and file Renga requests from it. Read the
   report in this order:
   - `futex-basic`;
   - NVK beside Renga's Mesa and Zink (`vulkaninfo`,
     `vk-binary-wait-reuse`, `egl-surfaceless-threads`);
   - the new steps: `drm-node-probe` and `quasar-setup-verify`;
   - the OBS push_sync dump.
   Report anything that breaks on the batch 18 image in
   `RENGA-REQUESTS.md`.
2. If `futex-basic` passes:
   - mark R-3 "Landed, tested";
   - mark the futex row of `RENGA-STATUS.md` "Tested on the RTX 5070",
     with the date, the revision and the before/after numbers.
3. The checks listed above under "Done in the local session", each
   recorded in `RENGA-STATUS.md` as Tested or with its failure:
   - the retrace switch and `retrace-probe`, and the compositor pacing
     line;
   - Quasar Setup (detect, scan, verify; the full install path);
   - the render node;
   - event sequences;
   - Mesa's `GpuSurface` swapchain (`renga-surface`; SKIPPED until the
     image has Renga's GPU step 3a);
   - GPU fences;
   - hang recovery;
   - video decode.
4. OBS hang:
   - analyse the push_sync dump;
   - check hang recovery (a stuck channel recovered without taking down
     app_server) and the freeze on exit.

**Waiting on Renga or the maintainer (read `QUASAR.md` each hour):**

5. GpuPresent v2 in `NvPresent`: events, mailbox, device lost and sync
   object points are Built and host-tested against the fake kernel (the
   present test in `tests/accelerant-cursor`). What Quasar's kernel
   reports on the modeset descriptor when the GPU is lost is for the
   hardware. `copy_buffer()` waits on R-26.
6. Presentation (row 7). The step 3a path (Mesa `f9b87a08`,
   `tests/renga-surface`) is Built. Run it on an image with step 3a.
   Zero-copy comes with step 3b (driver buffers through `copy_buffer()`,
   R-26) and with R-5 for NVK.
7. Quasar Setup's rollback and its Renga Doctor report: after R-27.
8. Linux programs rendering on the GPU: R-28 (`mmap()` on a device), then
   an RM back end for NVK in the Linux root.
9. Display: VRR switch (R-7), HDMI/DP audio (R-23); MST needs a hub on
   the hardware.
10. Monitoring interface (R-13) and its Graphics page.
11. `VK_EXT_external_memory_host` (R-5); capture (R-2).
12. Answers to Q-M1 to Q-M6 (end of `RENGA-STATUS.md`). The working
    answers are being followed meanwhile.
