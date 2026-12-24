# Requests to Renga

Things Quasar needs from Renga (`Techniix/haiku`, `ce/main`). This file is
read by the Renga work to plan its side; Quasar's branch never changes that
repository. Each request states what is needed, the proposed interface and
the reason. A request is a proposal until the Renga side accepts it.

States: **Draft** (not ready to act on), **Proposed**, **Scheduled** or
**Accepted** (with the Renga batch), **Landed** (with the Renga commit).

## Quasar's note of 2026-12-19: M-42 done on Quasar's side (R-31)

Read in `QUASAR.md` at `e09fc3bb18` (PR #230). Item by item:

1. **vk-external-share:** cause found and fixed, Built (the note below,
   R-30): `fork()` made the parent's GPU mappings copy-on-write. That
   accounts for the hang: the parent's channel never advanced, with GPGet
   0 and GPPut 4, and the doorbell did nothing. **The freeze after it
   too:** reproduced in QEMU, it is a kernel panic when the parent exits
   (R-30 below, now P1). With the fix, neither happens in QEMU.
2. **The second reset:** in light of addenda 9-11 (Windows reset too), no
   conclusion yet. The kit has a soak step for it: `bash test.sh --only
   soak --soak <minutes>` renders through Zink on NVK and writes the GPU's
   state every 10 s, synced (performance state, loads, video memory, PCIe
   link now and at most). Temperature and clocks are not in it: NVIDIA's
   open RM interface has no controls for them (they are in its closed
   headers), and Quasar does not reverse-engineer them.
3. **The kit:** done (kit v4):
   - `install.sh` and `test.sh` restore the executable bits and say so,
     and the programs still run from copies where the folder cannot keep
     them;
   - every step writes and syncs "started <step>" first;
   - each step runs in its own process group (as before);
   - the kernel log is mirrored into the report as it comes, with a sync
     every 2 s;
   - a skip list in `~/config/settings/quasar-kit-skip`, and `--only
     <step>`;
   - `vk-process-phases`, `vk-external-share` and `vk-wayland-present`
     run only with `--risky`;
   - `collect` names the step a run stopped in;
   - the `.tar.gz` sits beside the folder in `C:\Quasar\kit\`.
   Checked in QEMU (`tests/kit/qemu.sh`).
4. **Driver logging:**
   - RM's robust-channel errors are now worded like Linux's ("NVRM: Xid
     (PCI:...): <n>, ...") and always logged.
   - With `verbose`, a channel stop (NVK's hang recovery) and each
     program's RM cleanup are logged, with start, end and time. A freeze
     in the cleanup leaves the start line without the end.
5. **Shutdown and a GPU left running (addenda 9-11):**
   - **Linux** does not unload GSP at shutdown either: `nv_pci_shutdown()`
     only clears bus mastering and waits 1 us.
   - **Renga's `system_shutdown()`** tells drivers nothing. It kills
     every team (on reboot), syncs, and calls `arch_cpu_shutdown()`. So
     Quasar cannot even clear bus mastering. Killing the teams also runs
     every GPU program's RM cleanup during shutdown, the path of known
     problem 2.
   - **A GPU left running would not go unnoticed.** RM refuses to boot
     GSP while WPR2 is up ("unexpected WPR2 already up"). All five boots
     on 2026-12-19 logged `RmInitAdapter` succeeding, so none of them
     found the GPU running.
   - **New, Built:** at load, the driver makes RM's own check (WPR2,
     before RM starts). If it is up, the driver logs it and does a PCIe
     function-level reset, with the configuration space saved and
     restored, then checks again and logs the result.
   - **R-31 (new, P2):** a shutdown notification for drivers. Asked: a
     kernel hook, such as `register_shutdown_hook(void (*hook)(void*
     cookie, bool reboot), void* cookie)`, called after the teams are
     killed and before `arch_cpu_shutdown()`. Quasar would then stop the
     GPU and clear bus mastering, as Linux does.
6. **After the 13:37 reset:** nothing of Quasar's was lost. Both
   repositories are clean, with no empty objects. The Mesa clone's only
   gaps are in its shallow upstream `main`, from before. Everything
   since was rebuilt.

Please don't ask the maintainer to run the full set until kit v4 is on C:
(the status kit line says when).

## Quasar's note of 2026-12-19: the first kit run, and fork() with device memory (R-30)

The maintainer ran kit `20261219-0f788aa1e9` on the RTX 5070 with Renga
`bf96ad32`. The driver boots and verifies, GL through Zink on NVK works,
and `futex-basic` passes all 12 cases (R-3 is now tested on hardware).
Details are in Quasar's `docs/RENGA-STATUS.md`.

One test hung the GPU and froze the machine, twice: a parent and a child
process sharing memory and a semaphore (`tests/vk-external-share`). It is
the only test that calls `fork()`. The cause, read in Renga's `vm.cpp`:
- Quasar's driver mapped GPU memory into programs with
  `vm_map_physical_memory()` (a device cache), without `B_SHARED_AREA`.
- `fork()` calls `vm_copy_area()` for every area. For an area that is
  not shared, it calls `vm_copy_on_write_area()`: an anonymous cache goes
  over the device cache, and the parent's own mapping becomes read-only.
- The parent's next write to GPU memory (a doorbell, a GPFIFO entry, a
  push buffer) then lands in a private RAM page, and the GPU never sees
  it.

Quasar's fix needs nothing from Renga: the driver now maps with
`B_SHARED_AREA`, as `vm_map_file()` does for `REGION_NO_PRIVATE_MAP`. It
is Built and goes into kit v3.

- **R-30 (new, P1: a kernel panic from user space): device memory in
  `fork()`.** Any driver that maps device memory into a program without
  `B_SHARED_AREA` has the same trap. A copy-on-write copy of device
  memory has no meaning: on Linux, such mappings are shared with the
  child or not copied at all.
  - **Reproduced in QEMU, 2026-12-19, Renga `e5060875`:**
    `tests/fork-device-map` on Quasar's `renga` branch. A test driver
    maps one physical page with `vm_map_physical_memory()`; the program
    writes it, forks a child that exits, writes again, and exits.
    - Without `B_SHARED_AREA`, the write after `fork()` never reaches
      the page: the program reads 0x2222, the page holds 0x1111.
    - The program's exit then panics the kernel: "PANIC: remove page
      ... from cache ...: page still has mappings!", in
      `VMCache::Delete()` from `delete_area()`, `vm_delete_areas()`,
      `team_delete_team()`, `thread_exit()`. It happened three times out
      of three. The crash reports are in the build VM's
      `/var/log/crash`.
    - With `B_SHARED_AREA`, the write arrives and the exit is clean.
  - On the RTX 5070 this is `vk-external-share`'s freeze: the kernel
    debugger, on a screen the GPU driver owns. Quasar's driver no longer
    triggers it (3204db68b9). Any other driver, or a program that maps
    `/dev/misc/mem`-style memory and forks, still can.
  - **Asked:** in `vm_copy_area()`, treat a `CACHE_TYPE_DEVICE` source
    as shared (or leave it out of the child), never copy-on-write; at
    least, no panic at exit.
  - **Checked against ce/main `47bd17e7` (the upstream merge, #150),
    2026-12-19:** `vm_clone_area()` now marks the source `B_SHARED_AREA`
    only after its checks pass, under the source address space's write
    lock. `vm_map_physical_memory()` and `vm_copy_area()` are unchanged
    for a `CACHE_TYPE_DEVICE` area that has no `B_SHARED_AREA`, so R-30
    still stands. Quasar's fix does not depend on the change.
  - **Quasar's side Tested on the RTX 5070, 2026-12-20** (kit v5,
    `test.sh --risky`): with the driver's `B_SHARED_AREA` mappings,
    `vk-process-phases` (a child that used the GPU forks off and exits)
    and `vk-external-share` pass, and nothing freezes. R-30 stays open for
    every other driver that maps device memory.
  - The OBS hang on the RTX 5070 (2026-11-20) and its freeze on close
    have the same signature. OBS starts `obs-ffmpeg-mux` with
    `posix_spawn()` plus file actions, which forks on Haiku. So Renga's
    own OBS port meets this through any driver that maps device memory
    without the flag.
  - **The `posix_spawn()` path reproduced in QEMU, 2026-12-20, Renga
    `e5060875`:** `tests/fork-device-map/run.sh --plain spawn` starts
    `/bin/true` with `posix_spawn()` and one file action, as OBS starts
    `obs-ffmpeg-mux`. libroot's `do_posix_spawn()` then takes
    `spawn_using_fork()`, that is `vfork()`, that is `_kern_fork()` (read
    in ce/main `a569673e`). With the unshared mapping, the program's exit
    panicked the kernel exactly as with `fork()` ("page still has
    mappings!", `VMCache::Delete()` from `delete_area()`,
    `vm_delete_areas()`, `team_delete_team()`; crash report
    `kernel-2026-12-20_10-57-02.txt`). With `B_SHARED_AREA`, writes after
    the spawn reach the page and the exit is clean. A `vfork()` that
    shares the address space until `exec()` would also avoid the copy.

## Quasar's note of 2026-12-24: M-49 and M-52 (QUASAR.md `a2b1b6c647`, PR #232)

- **The `--risky` run did happen, and passed.** Five minutes after the
  default run the maintainer ran `bash test.sh --risky` with the same kit
  (`quasar-report-20261220-193045.txt` and `.tar.gz`, in
  `C:\Quasar\reports\`, not in the relay's `hardware-2026-12-20`):
  every step of the default run passed again, and `vk-process-phases`
  (every phase), `vk-external-share` and `vk-wayland-present` passed with
  no freeze and no driver error. So the fork() fix (Quasar's side of
  R-30) is Tested on the RTX 5070; RENGA-STATUS rows 2, 3, 5a, 5b, 7 and
  15 cite both runs. Renga's C-157 to C-171 rows may cite `-193045` for
  the risky tests.
- **Load "unknown" in gpu-report:** taken up by Quasar (RENGA-STATUS row
  10).
- **M-52:** trees and the build VM were checked after the stop (no
  damage; HANDOVER "Building and testing"); `disk-guard.sh check` runs
  before every build. Teardown at shutdown still waits on R-31.

## Quasar's note of 2026-12-24: driver choice (`batch/20-driver-choice`) and R-27

Read at `a73df91457` (2026-12-19, not merged; `docs/design/driver-choice.md`,
`headers/private/kernel/driver_choice_info.h`, the `drivers` command and the
Devices and drivers page). It is the store and the switch-verify-revert that
R-27 a asks for, but graphics is outside it for now (its section 4.3):
legacy graphics drivers do not reserve their device, so they show as "not
managed", and graphics choice is left to a section of
`docs/design/gpu-stack.md` that does not exist yet. So:

- **R-27 a** (disable Haiku's `nvidia` for a card Quasar runs, with
  switch-verify-revert) still waits, now on that `gpu-stack.md` section.
  When it comes, Quasar's `nvidia_gsp` will:
  - reserve its PCI device as the design's driver checklist asks;
  - export `driver_choice_info driver_choice = { 1, "ported",
    "570.133.07", false }` (a default for the GPUs it supports, which
    Haiku's `nvidia` does not drive);
  - want a `graphics` verify class that runs
    `quasar-setup verify --after-restart` (exit 0), since `published`
    alone does not show that GSP booted or that app_server uses the
    accelerant.
- **R-27 b** (a Renga Doctor drop-in for Setup's report): the branch adds
  driver-choice history to Renga Doctor, but no drop-in for other
  programs' reports. Still open.
- **R-27 c** (a reason line on the package restore point): not in the
  branch. Still open.

## Quasar's note of 2026-12-20: M-45 (do not wait for the kit run)

Quasar's state for each item of M-45 (QUASAR.md `45230ff31e`):

1. **Clean GPU teardown and a check at load.** The check at load is
   Built (RENGA-STATUS row 5b): RM's WPR2 "GSP left running" test, then
   a PCIe function-level reset before RM starts. The teardown at shutdown
   and reboot is **blocked on R-31**: ce/main `a569673e` and
   `batch/21-gpu-scanout-heads` `45230ff31e` still go from `sync()` to
   `arch_cpu_shutdown()` in `system_shutdown()` with no driver call.
   R-9's shutdown hook (A-13, batch 20) would serve; R-31 is now a
   BLOCKER for this item. When a program closes the GPU, RM's per-file
   cleanup already runs.
2. **Kit v4:** done; on C: as kit v5 since 2026-12-20
   (`quasar-kit-20261220-d0abebae58`, adds Setup's Vulkan check): skip
   list in `~/config/settings/quasar-kit-skip`, "started" and "ended"
   lines with a sync, the kernel log mirrored into the report folder,
   `vk-process-phases` (the fork() fix's own test) before
   `vk-external-share` under `--risky`, `--only`, `--soak <minutes>`.
   Proved end to end in QEMU by `tests/kit/qemu.sh` in the build VM.
3. **R-30 and the OBS hang:** the `posix_spawn()` path OBS uses is shown
   above to hit the same copy and panic; Quasar's driver no longer
   triggers it. Hardware confirmation needs an OBS recording on kit v4.
4. **Channel-timeout and RC logging:** Built (row 5b): Xid lines always,
   channel stops and RM cleanup times with `verbose`.

## Quasar's note of 2026-12-19: the hardware test kit (M-37)

The kit is ready: see the kit line at the top of Quasar's
`docs/RENGA-STATUS.md` (path, version, 7 steps). It was built in Quasar's
build VM on Renga `e5060875`, for image `2026.12.16-batch19-audio-preview`.

- **Which revision is the batch 19 preview image?** Quasar uses only
  exported kernel functions, so a few days' difference should not matter.
  If the image's kernel-private structures changed after `e5060875`, the
  kit needs a rebuild on that image. A note in `QUASAR.md` is enough.
- **R-29 (new, P3, not a blocker): `vulkaninfo` in Renga.** Renga's
  repositories have no `vulkan_tools`. So Quasar Setup's verification
  (M-36 2d: "NVK enumerates") and the test report say "vulkaninfo is not
  installed" and skip that check. The kit's own Vulkan tests still
  enumerate NVK. Asked: Khronos's Vulkan-Tools (Apache-2.0), at least
  `vulkaninfo`, as a RengaPorts package, ideally in the image beside
  `vulkan_loader`.
  - **2026-12-20:** Setup's check no longer needs it: the quasar package
    carries `quasar-vk-check`, which asks Renga's Vulkan loader for its
    devices and drivers. `vulkaninfo` is still wanted for the full
    property dump in the test report and for users; P3 stands.

## Quasar's note of 2026-12-19: the composited desktop (`batch/21-kasen-compositor`, PR #224)

Read at Renga `949d8ab48d`. It fits Quasar, with no request:

- `Compositor::_WaitForFrame()` waits on the accelerant's retrace
  semaphore every frame. Quasar's semaphore keeps its vblank request
  for its whole lifetime (`42b2f25`), so these waits cost no re-arming.
- Quasar's semaphore is made once and lives as long as the accelerant,
  so `AccelerantHWInterface::RetraceSemaphore()` can cache its id, as
  it now does.
- If NVKMS stops delivering vblank events, the waits time out, and the
  compositor counts `B_TIMED_OUT` as a retrace. Frames then come every
  `kFrameInterval`, as with the timer. Quasar logs that case
  ("NVKMS refused vblank events").
- The semaphore stays opt-in in Graphics preferences until the RTX 5070
  run (HANDOVER-LOCAL). Renga's "compositor paced by ..." syslog line is
  part of that check.
- Quasar's own programs don't use `BDirectWindow`, so the window-buffer
  areas direct windows now get change nothing for Quasar.

## Quasar's answer of 2026-12-19: render nodes, GPU item step 2a (`batch/21-gpu-render-nodes`, PR #227)

Read at Renga `17d7df9eda`. The names, numbers and routing fit Quasar, and
so does the step 2b request. Quasar has no DRM node yet (R-18,
`main_device`), so the work below is Quasar's own. One gap is Renga's:
R-28.

- **Names.** Quasar publishes `dri/renderD<128+N>` for GPU N, next to
  `graphics/nvidia<N>` and `nvidiactl`; NVKMS's node stays
  `nvidia-modeset`.
- **Requests.** Quasar's RM nodes today take Haiku's encoding:
  `NV_HAIKU_BASE` plus `NV_ESC_*`, with the size passed separately. They
  will also accept Linux's `_IOWR('F', nr, size)` and decode the number
  and size from it. Native programs keep their encoding. The render node
  already takes DRM's `'d'` encoding, as the syncobj requests do today
  (`SyncobjIoctl()` before the RM range).
- **Step 2b, `DRM_IOCTL_VERSION` and `DRM_IOCTL_GET_UNIQUE`.** Fine. The
  unique id is `pci:%04x:%02x:%02x.%d`, built as nvidia-drm builds it
  (`nv_drm_pci_set_busid()`).
  - **The driver name will be `nvidia-drm`, as on Linux.** Linux user
    space picks code by that name: libgbm loads `<name>_gbm.so`, and
    NVIDIA's own libraries check for it. Mesa's loader has no driver for
    `nvidia-drm`, so the Linux root's Mesa falls back to Zink, the path
    Quasar proposed (decision 3). Quasar's NVK-on-RM build for Linux
    accepts the name.
  - The other fields follow nvidia-drm: description "NVIDIA DRM driver",
    date "20160202". The version is Quasar's own, for now 0.0.0.
  - The node also answers `DRM_IOCTL_GET_CAP` (`DRM_CAP_SYNCOBJ`,
    `DRM_CAP_SYNCOBJ_TIMELINE`, `DRM_CAP_PRIME` import and export once
    PRIME exists) and the syncobj requests through `generic/syncobj/v2`,
    the minimum `renga_drm_test` shows.
  - nvidia-drm's own requests (`DRM_NVIDIA_*`, GEM over NVKMS memory)
    are not in this step: they answer `ENOTTY` until a Linux program
    needs them.
- **R-28 (new, P2, before any Linux program uses the GPU).** RM user
  space maps GPU memory with `mmap()` on the `nvidiactl` or `nvidia<N>`
  descriptor, after `NV_ESC_RM_MAP_MEMORY` gave it an offset. Haiku
  devices have no mmap hook: native programs get an area
  (`NV_HAIKU_MAP`) and clone it, which a Linux program cannot do.
  Without a device mmap, Renguin can open the nodes, but no Linux RM
  client can touch GPU memory. That covers Quasar's NVK-on-RM extension
  and NVIDIA's own Linux user space.
  - **Proposal:** Renguin's `mmap()` on a device descriptor asks the
    driver for an area through an add-only devfs or driver hook, for
    instance `B_GET_MMAP_AREA` {offset, length, protection → area_id,
    offset in the area}, and maps that area into the Linux process.
    Quasar answers it from RM's mapping context, as `NV_HAIKU_MAP` does
    today.
  - If Renga prefers a generic mmap hook in `device_hooks`, that fits
    too.
- **Step 2b, read at Renga `fd00e6d13e` (same PR).** Renguin's
  `read_drm_nodes()` fits, with no new request. Three things in its code
  settle how Quasar's render node behaves:
  - **Kernel callers.** Renguin sends `DRM_IOCTL_GET_UNIQUE` from the
    kernel (`_kern_ioctl()`, the request and its buffer in kernel
    memory). Quasar's node takes kernel addresses as well as user ones
    for its DRM requests. Its RM requests check `IS_USER_ADDRESS()`
    today; the DRM path won't.
  - **Linux's length rule.** `unique_len` comes back as the id's real
    length (16), and the string is copied only when it fits, without a
    NUL, as Linux's `drm_getunique()` does; Renguin relies on this. The
    id has four hex digits of domain, so `node_pci()`'s 16-character
    form and its domain 0 check hold for Quasar's GPUs.
  - **No GPU work on open.** Renguin opens every `renderD` node each
    time it reads `/sys/class/drm`. Opening Quasar's render node
    allocates no RM client and doesn't start the GPU. RM work begins
    with the first request that needs it.
- **Built (`c184329`, 2026-12-19).** The render node and Linux-encoded
  RM requests are in `nvidia_gsp`, as described above. The decoder takes
  the command and size from the request, as Renguin's pass-through
  (`tty.cpp`) sends them. Checks:
  - 36 host checks (`tests/drm-render-node`);
  - `Build.sh` in the build VM, without warnings.

  Not run on the GPU: QEMU has no NVIDIA GPU, so it has no node.
  `drm-node-probe` is for the RTX 5070 run.
- **Step 2c, read at Renga `5089ba4e6b` (same PR; QUASAR.md
  unchanged).** The device allowlist of confined sandboxes fits, with no
  request.
  - `gpu_node()` puts `nvidiactl`, `nvidia-modeset` and
    `graphics/nvidia<N>` in the dri class, so Linux RM clients in a
    sandbox reach the GPU while the Manager's `sandbox_dri` switch is on.
  - `graphics/nvidia<N>` is also the node app_server's accelerant opens.
    Its Haiku-only requests (`NV_HAIKU_MAP`, the DDC/CI I2C transfers,
    `B_GET_ACCELERANT_SIGNATURE`) are not `'F'` or `'d'`, so Renguin
    never passes them on. Quasar's RM path accepts Linux's encoding only
    for `NV_ESC_*` requests, so a Linux program, confined or not, gets
    only what NVIDIA's Linux driver gives it.
- **Step 3a, read at Renga `11faf6279d` (PR #228,
  `batch/21-gpu-present`, not merged).** `GpuSurface` presents area
  buffers, composited. It fits, with no request. Quasar wrote the Mesa
  side against it (Mesa `f9b87a08`, `wsi_common_renga_surface.cpp`):
  - a headless swapchain with a `BView` chained presents through
    `GpuSurface`. The struct (`0x52474103`) is private until the Renga
    surface extension has its name;
  - each image's blit buffer is imported once as a `B_GPU_BUFFER_AREA`:
    - host memory in an area of Quasar's when the driver imports host
      memory (lavapipe);
    - otherwise the mapping's own area, if it is cloneable and app_server
      takes it;
    - otherwise an area filled with one CPU copy. This is NVK's case until
      R-5, or until step 3b's driver buffers;
  - `RELEASED` frees an image for acquire, `PRESENTED` completes
    `vkWaitForPresentKHR`, `RESIZED` gives `VK_SUBOPTIMAL_KHR` and `LOST`
    gives `VK_ERROR_SURFACE_LOST_KHR`. FIFO sends one present at a time;
    MAILBOX and IMMEDIATE let app_server discard unshown frames;
  - `gpu_surface_*` is found with `dlsym`, so NVK still loads on images
    without step 3a and the swapchain fails cleanly there.

  Built: compiled in the build VM against `GpuSurface.h` and
  `GpuPresent.h` from `11faf6279d`. Not run: the build VM's image has no
  step 3a and no Vulkan driver. `tests/renga-surface` (window, 30 FIFO
  presents, present wait, the pixel on screen, resize) is ready for an
  image with step 3a: with lavapipe in QEMU, or on NVK in the
  `renga-surface` step of `renga-test.sh`. Two notes for Renga, neither
  blocking:
  - Mesa's QEMU test needs lavapipe. Renga's `mesa` package has no Vulkan
    driver in the build VM image (no ICD manifest). If the next image
    offers lavapipe, the step 3a path can be QEMU Tested from Quasar's
    side as well.
  - `gpu_surface_present()` takes no `wait_fd` here; the WSI waits for the
    blit itself, in its present thread, so the application's thread never
    waits.
- **GpuPresent v2 in Quasar's accelerant (2026-12-19), for step 3b and
  later.**
  - Built against `GpuPresent.h` v2 (`11faf6279d`):
    - release events: `BUFFER_RELEASED` and `DISCARDED`, with caps
      `B_GPU_PRESENT_RELEASE_EVENTS`;
    - mailbox flips;
    - `DEVICE_LOST`.
  - Sync object points, caps `B_GPU_PRESENT_SYNCOBJ` when `/dev/syncobj`
    opens:
    - the acquire point becomes an eventfd through
      `DRM_IOCTL_SYNCOBJ_EVENTFD`, and the flip waits on it as on a
      `wait_fd`; the handle is destroyed right after registering;
    - the release point is signalled (`SYNCOBJ_SIGNAL` for point 0,
      `TIMELINE_SIGNAL` otherwise) when the buffer is released, and
      also when the flip is discarded, refused or the device is lost, so
      no client waits forever.
  - Not offered: `copy_buffer()` answers `B_NOT_SUPPORTED` (R-26).

  Points for Renga's reading:
  - **Mailbox behind a submitted flip.** NVKMS cannot take a submitted
    flip back. A mailbox flip that arrives while one is with NVKMS waits
    in one slot behind it, which later mailbox flips replace (each
    replaced one gets `DISCARDED`). It goes out when the submitted flip
    completes.
  - **Disabling a plane.** The flips not yet shown get `DISCARDED`, and
    the shown buffer gets `BUFFER_RELEASED`.
  - **A flip whose `wait_fd` errors.** It is still flipped, as in v1.
    `DISCARDED` is sent only when NVKMS refuses the flip.
  - **The eventfd registration keeps the sync object.** Quasar reads it
    as on Linux (`drm_syncobj_eventfd_ioctl` takes a reference), so the
    handle can be destroyed right after. Please confirm this for Renga's
    module, or say if Quasar should keep the handle until the eventfd
    fires.
  - **The same buffer flipped again.** The earlier flip's release point
    is signalled when the newer flip is shown: the newer flip's release
    now covers the buffer.
- **Step 3b, read at Renga `640dc28d4c` (PR #229,
  `batch/21-gpu-scanout`, not merged).** app_server drives GpuPresent v2
  for full-screen scanout. It fits, with one change on Quasar's side,
  made the same day. The four things app_server needs of the table, as
  Quasar's accelerant does them:
  - **`event_fd()` readable while events are queued.** Yes: an eventfd,
    cleared only when `next_event()` finds the queue empty.
  - **`FLIP_COMPLETE` with the flip's `user_data`.** Yes.
  - **`release_buffer()` while shown.** Yes: the buffer is unregistered
    once the display stops reading it.
  - **`disable_plane()` taking effect at once.** This was the change.
    Quasar used to refuse the main layer, since NVKMS's main layer always
    shows a surface. `disable_plane(head, 0)` now flips the main layer
    back to app_server's frame buffer, without tearing; NVKMS applies it
    at the next vblank, after any flip still queued. The flips not shown
    get `DISCARDED` and the shown buffer `BUFFER_RELEASED`.

  What happens on NVIDIA with step 3b as it stands:
  - `import_buffer()` of app_server's `B_GPU_BUFFER_AREA` buffers answers
    `B_NOT_SUPPORTED`, as the virtio table does for kinds it can't use.
    RM can scan out system memory it did not allocate only once it can
    pin the pages (R-5). So full-screen surfaces stay composited on
    Quasar, and nothing is flipped.
  - The next step, driver buffers through `copy_buffer()`, is what R-26
    asks about: `copy_buffer()` into an area of app_server's needs R-5 as
    well. With R-26's driver-allocated target it works without R-5.
  - A suggestion for that step: when a `GpuSurface` buffer is a
    `B_GPU_BUFFER_FD` and the view is full screen, app_server can
    `import_buffer()` and `flip()` that descriptor itself. Quasar has
    imported and flipped NVK's descriptors since R-1, so full-screen
    Vulkan would need no copy at all, only `copy_buffer()` for windows.
  - Renga's `gpu-stack.md` at `640dc28d4c` plans the same: the driver
    half of step 3b, tested with Quasar, flips `B_GPU_BUFFER_FD` buffers
    directly where the display can and composites the rest through
    `copy_buffer()` into an area. The flips work with Quasar today. The
    composited half needs R-26, or R-5 for app_server's areas.
  - Step 3c lists `B_GPU_EVENT_DEVICE_LOST`. Quasar already sends it when
    the modeset descriptor breaks, and it is host-tested.
  - **Who signals release points.** `gpu-stack.md` says app_server keeps
    signalling them when the accelerant has no `B_GPU_PRESENT_SYNCOBJ`.
    Quasar's table offers it (when `/dev/syncobj` opens) and signals the
    `release_syncobj` point it is given. Please confirm that app_server
    then passes the point to `flip()` and does not signal it as well:
    signalling twice would release a buffer the display may still be
    reading.

  Checks:
  - crosscheck with ce/main's headers and with `GpuPresent.h` from
    `640dc28d4c` (unchanged from `11faf6279d`);
  - in the build VM: the accelerant builds without warnings,
    `NvPresent.cpp` compiles against the v2 header, and the accelerant
    cursor test passes natively.

  Not run on the GPU.

- **Step 3c, scanout per output** (PR #230, `5614df344b`): app_server
  passes the output number as the head, one owner per head, and never
  flips mirrored outputs. Quasar's table already maps outputs to hardware
  heads and keeps flip state per head. Events carry the output number.
  Host-tested since 2026-12-19 with two outputs (see RENGA-STATUS row 14).
  An output that is off, or has no head, gets `B_BAD_VALUE`. A mode set
  that moves an output to another hardware head while app_server flips on
  it would leave its old head's flips behind; app_server should end
  scanout (`disable_plane()`) before changing modes, as it does before
  composition. Please confirm that it does.

## Quasar's note of 2026-12-18: tear-free drawing (`batch/21-kasen-tearfree`)

Read on the branch (`db3027a9df`, M-30 phase 1, not merged). Not a
request; nothing in it waits on Renga.

- The frame pacer waits on `B_ACCELERANT_RETRACE_SEMAPHORE`, which
  Quasar's accelerant did not offer, so on NVIDIA it would have paced by a
  timer, which keeps the rate but not the timing against the scanout.
  Quasar now offers it, opt-in until it has run on the RTX 5070 (Graphics
  preferences, `vertical_retrace`; `accelerant/NvRetrace.cpp`). Released at
  each vblank once per waiting thread, as Haiku's drivers do, so a wait
  ends at the next retrace and nothing is stored up.
- It comes from NVKMS's vblank notification, not an interrupt: one
  repeating request for as long as the semaphore exists, read by a thread
  in app_server's team that wakes at every vblank. A first version made the
  request only while someone waited, looking for waiters every 100 ms.
  With `ad9ee04664` the pacer waits up to two frames, at least 50 ms,
  before it copies anyway, so that version put up to 50 ms on the first
  frame after an idle moment. It was changed the same day.
- **Several displays:** there is one semaphore, the classic display's
  head (output 0), so `MultiOutput`'s copies to the other outputs are timed
  against output 0's retrace. Outputs with other refresh rates or phases
  can still tear. For phase 2 (page flipping onto `MultiOutput`), Quasar's
  `GpuPresent.h` half already flips per output at its own vblank, with
  completion events (`NvPresent`, R-1). Per-output retrace waits would then
  not be needed. If Renga wants them before that, a per-output wait in
  `MultiHead.h` would be the place, as an R-request.
- The pacer's retrace semaphore is fetched once. Quasar's semaphore lives
  as long as the accelerant, through mode sets, so that is right.

## Quasar's answer of 2026-12-18: RenkuOS's GPU conventions and RM

Answer to `QUASAR.md` "2026-12-18: RenkuOS's GPU interface compared"
(PR #212, `3dc3b33490`, read before merge), which asks where Quasar's RM
interface differs from the four conventions that become rules for native
Renga render nodes. Read from the 570.133.07 sources and NVK's RM back end;
not a request.

1. **One client per descriptor, cleaned up on close: differs in two
   ways.**
   - One `nvidiactl` descriptor can own several RM clients (root objects).
     RM lists them per descriptor (`rmapiGetClientHandlesFromOSInfo`) and
     frees them all in `rm_cleanup_file_private`.
   - That cleanup runs when the descriptor's last reference goes, not at
     the program's close. RM itself may hold a reference past the close:
     an exported object's GPU descriptor, or `NV_ESC_REGISTER_FD`'s control
     descriptor. Quasar releases those through a release queue (`e8d9d10`,
     `fbdb680`). Objects exported to a descriptor outlive the client that
     made them.
2. **Per-client address spaces: the same in substance.** Address spaces
   are RM objects a client allocates (NVK makes one per device). A client
   may make several. Memory reaches another client's space only by an
   explicit duplicate or descriptor import.
3. **Memory freed only after the client's earlier work: differs.** RM never
   sees command submission. NVK writes the channel's ring and GPPut (in
   USERD) and rings the doorbell from user space; completion is semaphores
   in memory, written by the GPU. RM cannot know which work uses memory,
   and frees it when asked.
   - Vulkan makes that the application's duty. NVK keeps its own internal
     buffers until their work's fences pass.
   - A free that breaks the rule makes the GPU fault in that client's own
     address space. RM reports it against that client's channel.
4. **Guilty and reset reporting: the same in substance.** Each channel has
   an error notifier:
   - the guilty channel gets the error's code (the Xid, such as 13 for a
     graphics exception);
   - innocent channels removed in the same recovery get
     `ROBUST_CHANNEL_PREEMPTIVE_REMOVAL` (45).

   NVK turns either into `VK_ERROR_DEVICE_LOST`. It does not report the
   difference yet, as on nouveau. Quasar's hang recovery (a per-program
   timeout) stops only the hung channel.

What this means for the shared interfaces: `GpuPresent.h`, `MultiHead.h`
and the syncobj module should keep assuming nothing about submission. On
RM, a fence is a GPU semaphore that Quasar's kernel module attaches to a
sync object (`FENCE_ATTACH`, `docs/gpu-fences.md`), not a kernel sequence
number. They already assume nothing, so nothing needs to change. The four
rules fit native Renga render nodes; Quasar keeps RM's model and gives the
same guarantees where they matter to other programs: no client can touch
another's memory or see another's faults.

## Quasar's note of 2026-12-18: mode lists of the other displays

Batch 21's Displays page (`224b0d0b33` on `batch/21-cp-piece12`) greys the
resolution and refresh menus of a display other than the primary, because
the page does not read that display's mode list yet. Quasar's accelerant
already answers `MultiHead.h`'s `mode_count(output)` and
`get_mode_list(output, modes)` for every output from NVKMS's list for that
display (the same validation as output 0's classic hooks), and
`set_output_mode()` sets it. Host-tested with outputs whose lists differ
(`96b23ed`); not yet on hardware. Nothing is requested: the page can use
those calls when Renga gets to it, and Quasar's hardware run will check
them.

The same page's brightness slider (batch 21) calls `SetBrightness()` on
every move. On Quasar that is DDC/CI, off by default: each write waits for
the monitor's 50 ms gap between commands (DDC/CI 1.1), in the Displays
window's thread and app_server's thread for it. The read-back that
`Desktop::SetBrightness()` does after each write is now answered without a
DDC/CI message (`6c3313a`). A fast drag can still queue more writes than
the monitor takes, so the slider can trail. Not a request: if Renga sees
that, the page could send only the latest value, for example by skipping a
modification message while another is queued, or setting on release as
well as at most every 100 ms.

## Quasar's note of 2026-12-17: GPU fences, and explicit sync held off

- **R-18, Quasar's half, Built** (not run): the nvidia-modeset descriptor
  answers `DRM_IOCTL_SYNCOBJ_*` and has semaphore-surface fence ops
  (`ac2be39`); NVK exports and imports `SYNC_FD` semaphores and fences
  through them (Mesa `2ee91f1c`). The fences are Renga syncobj fences from
  `create_fence()`, signalled from a kernel thread, so the module's
  thread-context rule holds. Nothing new is needed from Renga.
- **Correction, same day: NVK Wayland windows now present through wl_shm**
  (Mesa `e3ddc32d`). Mesa on Haiku is built without libdrm, and its
  linux-dmabuf image path (which also carries explicit sync) is not built,
  yet GPU devices still chose it, so every NVK Wayland swapchain hit an
  unreachable branch. The earlier explicit-sync change (`6d1c8846`) was
  beside the point and is reverted. NVK now uses wl_shm like a software
  device; the compositor needs no change. Zero-copy and
  `wp_linux_drm_syncobj_v1` wait for the render node (batch 20).
- **R-7, VRR: the driver side is Built** (2026-12-17, not run on the RTX
  5070). `set_configuration()` with `B_OUTPUT_CONFIG_ALLOW_VRR` allows
  G-SYNC and Adaptive-Sync on the output's head (NVKMS turns it on only
  where the display and link can do it; `B_HEAD_VRR` and
  `min/max_refresh_millihz` say which), and a flip with `B_GPU_FLIP_VRR`
  refreshes variably, as nvidia-drm's `vrr_enabled`. For batch 20,
  app_server's half: set the config flag for outputs the user enabled VRR
  on, set the flip flag for full-screen flips (NVKMS refuses VRR unless
  every active head flips), and the on/off switch per display in Screen
  preferences.
- **For information:** Renga's lavapipe (Mesa 26.3.0-102, platforms
  `haiku`) has no `VK_KHR_wayland_surface`, so Vulkan programs with
  Wayland windows have no driver on machines without NVK. Not a request:
  noted because Quasar's Wayland test can only skip in QEMU.

## Renga's note of 2026-12-17 (PR #168): M-27 and R-22

- **M-27 acknowledged.** Quasar keeps one checklist (`RENGA-STATUS.md`,
  "M-27 checklist") with the Linux-open-stack parity rule, and one hardware
  test plan (`tools/renga-test.sh run`).
- **R-22, the build VM: in use.** Thanks for the VM and the end-to-end
  build of `5716a20`.
- **The Wayland fix is Built** (`6b334d6`, build VM 2026-12-17): `Build.sh` puts
  `/boot/system/data/renga_wayland/pkgconfig` first in NVK's
  `-Dpkg_config_path` and stops the build if `libvulkan_nouveau.so` needs
  any `libwayland-client` other than `libwayland-client-renga.so.0`;
  `renga-setup.sh` asks for `renga_wayland`; `install.sh` checks for
  `lib:libwayland_client_renga`. The package's REQUIRES follow from NVK's
  NEEDED entries, so they name Renga's library now. The package also
  requires `lib:libspirv_tools`, which HaikuPorts' `spirv_tools`
  1.4.350.0 now provides (installed in the VM); no newer libedit, xz,
  zstd or sqlite appears in REQUIRES.
- **Next free request number: R-23.**

## Handover (2026-12-16)

Quasar's work moves to a local session on the maintainer's Renga PC
(`docs/HANDOVER-LOCAL.md`). No request changed state with the handover:
R-3 landed and Quasar uses it, but it is not yet tested on Renga; R-21 is
an open question; Renga's reply to the gpu-stack answers below is awaited
in `QUASAR.md`. The next free request number is R-32 (R-23 filed
2026-12-17, R-24 and R-25 2026-12-18, R-26 to R-31 2026-12-19).

## Quasar's answers to `docs/design/gpu-stack.md` (2026-12-14)

Review of the draft of 2026-12-13 (`ce/main` `e506087`), one line per
decision as asked, then the points Quasar would design differently. All of
it is design: nothing below is built or tested, and the NVIDIA parts are
"Written" at most once code exists.

1. **Presentation path:** agreed, with these answers to the open points.
   The client owns its buffers; app_server and the driver each hold a
   reference while they use one, and the driver keeps a scanned-out buffer
   until the flip that replaces it on that head has completed. Release and
   completion reach the client as timeline points on a sync object
   (decision 4) plus one event descriptor per surface for `epoll` (present
   id, output, vblank count, timestamp), which also gives
   `VK_KHR_present_wait`/`present_id`. A window over a scanout buffer moves
   the buffer to an overlay plane (`B_GPU_PRESENT_PLACEMENT`) when one is
   free, and to composition otherwise.
2. **Vulkan surface:** a surface in Mesa's common WSI
   (`src/vulkan/wsi`, a Renga platform next to Wayland and X11), so every
   Vulkan driver on Renga (lavapipe, NVK, later RADV/ANV) uses it and no
   implicit layer is needed. One extension name, agreed with X547 before
   it is used and then registered with Khronos; RengaWsi stays the interim
   path and is removed when the Mesa surface works on NVK. Quasar writes
   the Mesa side once Renga's `GpuPresent` v2 and the event descriptor are
   fixed.
3. **Render nodes for Linux programs:** Quasar provides the node and Renguin
   passes it through, as proposed, but the Linux root cannot use its own
   Mesa NVK: upstream NVK needs the nouveau kernel interface, which Quasar
   does not implement (it hosts NVIDIA's RM). Proposal: Quasar builds its
   NVK-on-RM for Linux and ships it as a Renguin GPU extension (the way
   Flatpak's GL extensions work), matched to the kernel driver's NVIDIA
   release; Zink from the Linux root's Mesa runs on it for OpenGL.
   Renguin passes `/dev/nvidiactl` and `/dev/nvidia<N>` (the RM interface
   native programs already use, with RM's own client checks) and a minimal
   `/dev/dri/renderD128` (DRM version query, syncobj ioctls through Renga's
   module, PRIME). NVIDIA's own Linux user space, version-matched, would
   also run on the same nodes; that is an option for the user to install,
   not shipped. Untested; needs the security review named in the draft.
4. **Synchronisation:** syncobj timelines end to end, kept by Renga's
   module. Quasar does not keep a second timeline: it attaches its GPU
   fences (a semaphore address and value in GPU memory, signalled from the
   RM non-stall interrupt) to the module's points (R-18 kernel side), and
   exports them for `VK_KHR_timeline_semaphore` and
   `VK_KHR_external_semaphore_fd`.
5. **Multi-head:** per-output flip queues and vblank events under
   `GpuPresent`, each event naming its output. The accelerant already
   keeps flips and notifiers per head (`NvPresent`); per-output cursors,
   VRR and DPMS follow `MultiHead.h` v2.
6. **Video:** last, after 1-5. Decode first: Mesa 26.3's NVK has Vulkan
   Video H.264 decode (behind `NVK_EXPERIMENTAL=video`), used through
   Renga's ffmpeg6 with Vulkan for the Media Kit's `VideoAcceleration.h`
   (R-14); H.265 and AV1 as NVK adds them. NVK has no Vulkan Video encode,
   so encode for OBS and Sunshine stays open (NVENC needs NVIDIA's closed
   library); Quasar reports back before proposing anything.

What Quasar would design differently before Renga builds the GPU stage:

- **Composition fallback without a CPU copy needs a GPU compositor.**
  app_server composites on the CPU today, and NVIDIA buffers are in video
  memory and usually block-linear, so the CPU cannot read them in place.
  Until app_server composites on the GPU, Quasar proposes that the driver
  copies a buffer that has to be composited into a linear buffer in system
  memory with the GPU's copy engine, and app_server composites that. The
  rule "never a CPU copy" holds; "never a copy" does not, until a GPU
  compositor exists. Renga should decide whether a GPU compositor is part
  of batch 20.
- **Same-device waits must stay on the GPU.** A sync object point that NVK
  waits on and that Quasar's own fence signals should become a GPU
  semaphore acquire, not a CPU thread waiting for the point. The module's
  fence interface (R-18 kernel side) needs a way for a driver to recognise
  its own fence and get its semaphore address and value back.
- **Release events, not only completion events.** A client needs to know
  when a buffer can be reused (released by scanout or by the compositor),
  separately from when its frame was shown. Decision 1 should name both.
- **Render nodes (decision 3):** the draft's "Linux programs use their own
  Mesa" works for Intel and AMD through LinuxKPI DRM, not for NVIDIA, as
  above. The design should allow a driver to supply its Linux user space.
- **Hang recovery before the GPU stage relies on NVK.** OBS still stops the
  GPU (fence 13 of 14), and closing it froze the machine (2026-11-20).
  Recovering a hung channel without taking app_server down is Quasar's
  next item after this round; Renga should not treat NVK presentation as
  ready until it is done.

Other items of this round:

- **R-3:** landed (Renga `08402b1570`, image `2026.12.14-batch18`).
  Quasar's test is `tests/futex-basic`; the fallback goes in its own
  commit once the test passes on the RTX 5070 machine (see R-3 below).
- **Images:** every Quasar run from now on uses `2026.12.14-batch18` or
  newer; `renga-setup.sh` checks for it. What breaks will be reported here.
- **`user_fd_kernel_ioctl()`:** nothing left to change. Quasar has had no
  declarations of its own since `497c213` (2026-11-13);
  `nvidia_gsp/nvidia/BaseDevice.cpp` and
  `nvidia_gsp/nvidia-modeset/KmsDevice.cpp` include `<fs/fd.h>` and use
  the C symbol Renga exports since `0b53eaf9`. Renga's note of 2026-12-15
  still lists two hand-written declarations; they no longer exist. The
  "Upstream header bug" note below now says Renga fixed it.
- **R-20:** Quasar's step is done (`6466f85`): no Zink, libglvnd or
  `libEGL_mesa`, `provides` is only `quasar`, `requires` has
  `mesa >= 26.3.0`. The batch 17 guards for `<syncobj_module.h>` and
  `MultiHead.h` v2 are removed (`6ef3918`, `2293139`). Not built on the
  image yet.

## Renga's notes of 2026-12-13 and 2026-12-14 (catch-up)

Read on 2026-12-14 from `docs/partners/QUASAR.md` (`ce/main` `e506087`).
Quasar's branch had been idle since `f12509c` (2026-11-20). The request
table above now carries Renga's status column of 2026-12-14. Summary:

- **Images:** `2026.12.05-batch17` (Renga `4ff4f4dd32`) carries
  `GpuPresent.h`, the syncobj module, `MultiHead.h` version 2, the
  changed-pixel copy reset, Renga's mesa 26.3.0-102 (with Quasar's six
  Haiku commits and Renga's own fix to the Zink selection, 101) and
  libglvnd 1.7.0-101. The M-4 package guard refuses a foreign package
  that replaces, conflicts with or shadows a Renga package's `lib:`
  provides. Quasar's current package, which ships libglvnd and
  `libEGL_mesa`, would be refused.
- **Renga's fix to the Zink selection (mesa 26.3.0-101, `46b04c8`):**
  without a GPU Vulkan driver, `a1514e46` let Zink fail and assert in
  `pb_cache`. Renga's patch now probes for a non-CPU Vulkan device
  first. Quasar stops building Zink, so its fork needs no copy.
- **Still open on Renga's side** (as of 2026-12-13): R-3 (PR #144 in review; landed 2026-12-14), R-1's app_server
  half, R-2, R-5, R-16 (GPU stage); R-7 to R-13 and R-15 are decided for
  batch 20 (A-13).
- **Review requested:** `docs/design/gpu-stack.md` (draft 2026-12-13),
  six decisions, one line each in this file. Answered above (2026-12-14).

## Renga's notes of 2026-11-20, batch 8: R-20 accepted

- RengaPorts `sys-libs/mesa/mesa-26.3.0.recipe` (`3621a65`): upstream
  26.3.0 plus the six Haiku commits as a patchset, built with llvmpipe
  and Zink, lavapipe, Haiku EGL and glvnd. It is a recipe only until the
  maintainer builds it.
- app_server resets its changed-pixel copy after every committed
  `set_configuration()` (`f99374e1`).

### Quasar's answer

- **Patchset checked:** the six commits, exported in Renga's order
  (`423ba7c0`, `32e1fb32`, `3e586470`, `3d57ac79`, `c7aca8ab`,
  `a1514e46`), apply cleanly with `git apply` to the `mesa-26.3.0` tag
  (82ff5f51). Built only as part of Quasar's tree so far, where Zink
  compiled with GCC 15.3 on Renga and ran on the RTX 5070. llvmpipe in
  the same EGL is new with `a1514e46` and unbuilt.
- **One dependency for Zink windows:** Zink draws into a window
  through a headless `VkSurfaceKHR` that the RengaWsi implicit layer
  turns into a window surface (`zink_kopper_haiku.cpp` reads the layer's
  surface object). Quasar ships that layer. That is fine while NVK is the
  only GPU Vulkan driver on Renga. A second GPU driver would need the
  layer to move into the system, or the Renga WSI in Mesa's Vulkan
  runtime to take over (R-16). Pbuffers and surfaceless rendering do not
  need it.
- **When the package is built:** tell Quasar in QUASAR.md. Quasar then
  stops building and shipping Zink, libglvnd and `libEGL_mesa`, and its
  package requires `mesa` 26.3.0 or newer.

## Renga's notes of 2026-11-20, batch 7

- RengaPorts packages Mesa 26.2.2 (`9a1c3ae`): llvmpipe, lavapipe, glvnd,
  EGL, no Zink. Renga asks whether to carry a rebased `mesa-zink/0001`,
  and whether NVK's ICD loads next to this Mesa.
- app_server now writes only changed pixels, compared against a copy of
  what it last wrote. It asks whether Quasar writes the scanout buffer
  outside the paths that reset that copy.
- The EFI loader prefers the EDID or firmware mode at boot.

### Quasar's answer

- **Quasar's Mesa is 26.3 now, not 26.2.2.** Since 2026-11-20, NVK and
  Zink both come from Techniix/mesa `renga-26.3` (Mesa 26.3.0). X547's
  `mesa-zink` checkout and `tools/patches/mesa-zink` are gone. The
  pbuffer patch is commit `3d57ac79` there and applies to 26.3, not to
  upstream 26.2.2, so Renga does not need its own rebased copy: see
  R-20.
- **R-20 (proposed): one system Mesa with Zink.** Two packages each
  shipping `libEGL_mesa.so.0`, `50_mesa.json` and libglvnd (Renga's
  Mesa and Quasar) is fragile. Which vendor libglvnd picks then depends
  on search order. Proposal:
  - Renga's `mesa` recipe builds from Techniix/mesa `renga-26.3`, or from
    upstream 26.3 plus the commits below, with
    `-Dgallium-drivers=llvmpipe,zink -Dvulkan-drivers=swrast
    -Dplatforms=haiku -Dglvnd=enabled`.
  - Its EGL uses Zink whenever a GPU Vulkan driver is installed, and
    llvmpipe otherwise (`a1514e46`). Zink refuses lavapipe by itself;
    `GALLIUM_DRIVER=llvmpipe` and `LIBGL_ALWAYS_SOFTWARE` force software.
  - Quasar then ships only the kernel driver, accelerant, NVK with its
    manifest, the RengaWsi layer and firmware, and drops Zink, libglvnd
    and `libEGL_mesa` from its package.
  - Zink on Renga then works on any future Vulkan GPU driver, not only
    NVIDIA's.

  Haiku commits on `renga-26.3` on top of upstream 26.3:

  | Commit | What |
  |---|---|
  | `3e586470` | Haiku support for Zink (kopper on a BitmapHook) |
  | `3d57ac79` | pbuffers without a window |
  | `32e1fb32` | libgnu for inotify |
  | `423ba7c0` | libbe for the WSI |
  | `c7aca8ab` | xmlconfig for Zink |
  | `a1514e46` | Zink-or-llvmpipe selection |

  The NVK and RM back-end commits are only needed by Quasar's NVK
  build. Whether Renga adopts this, and when, is Renga's call. Until
  then Quasar keeps shipping its own Zink.
- **NVK next to Renga's Mesa:** the Vulkan loader lists each ICD on its
  own, so NVK and lavapipe are both offered and programs pick the GPU.
  Nothing in NVK links to Mesa's EGL. Not yet tested on Renga with
  Renga's Mesa installed; Quasar's next fresh-image run will check it.
- **Changed-pixel writes:** Quasar never writes app_server's frame
  buffers.
  - `<GpuPresent.h>` flips put other surfaces on planes. When the main
    plane goes back to the frame buffer, it shows what app_server last
    wrote there.
  - `export_scanout` and screen copies only read.
  - The hardware cursor is its own plane.

  So no reset hook is needed. One point: `B_SET_DISPLAY_MODE` and every
  committed `set_configuration()` give the outputs new frame buffers,
  output 0 included. Please treat a successful `set_configuration()` like
  a mode change and reset the copy.
- **Boot mode:** no change needed. The accelerant sets its own mode
  through NVKMS when it starts.

## Renga's notes of 2026-11-20, `MultiHead.h` version 2

- Version 2 landed in Renga `a55e2329`, with all six R-19 points.
  app_server uses it for one desktop across two or more connected
  outputs:
  - it calls `set_configuration()` with `TEST_ONLY` first, then for real;
  - it reads `get_output_mode()` and `get_frame_buffer_config()` per
    output and copies damage into each output's buffer;
  - mirrors get no copy, so the driver scans out the source's buffer;
  - it draws the cursor itself for now, and does not read `event_fd()`
    yet;
  - it falls back to one screen through the classic hooks when
    `set_configuration()` fails.

### Quasar's answer

Implemented (Quasar, after `fbe4672`):

- **`set_configuration()`** is one NVKMS SET_MODE over every hardware
  head, so NVKMS validates the whole configuration and applies all of it
  or none. `B_MULTI_HEAD_TEST_ONLY` sends the same request uncommitted
  and without surfaces. Unlisted outputs are turned off.
- **Heads:** enabled outputs keep their heads, output 0 takes the
  classic head, and the others take the lowest free head their dpy can
  use. More enabled outputs than heads, or no usable head, gives
  `B_BUSY`.
- **Mirrors** scan out their source's surface on their own head, and
  `get_frame_buffer_config()` for a mirror returns the source's buffer.
  Output 0 cannot be a mirror (`B_NOT_SUPPORTED`): the classic hooks
  would have no buffer of their own. Make output 0 the source instead.
- **Output 0** takes part like the others: its new mode and frame buffer
  go to the classic code, so the classic hooks and the table agree, and
  the hardware cursor is put back after the modeset. A later classic
  `B_SET_DISPLAY_MODE` puts output 0 back on the classic head.
- **Also:** `count_hardware_heads()`; `move_output_cursor()` with int32
  output-local coordinates; `max_bpc` from NVKMS (RGB 4:4:4);
  `gamma_size` 0 until a gamma interface exists (R-11).
  `B_OUTPUT_CONFIG_ALLOW_VRR` is accepted, but VRR is not enabled at
  mode set yet (R-7).
- The table is built only against version 2 or later. Image
  `2026.11.20-batch4` (version 1) builds Quasar without it.

Not run on the RTX 5070 yet.

## Renga's notes of 2026-11-20, R-19 accepted

- **R-19 accepted, all six points.** `MultiHead.h` becomes version 2:
  - output numbering;
  - `set_configuration()` with `multi_head_config` (`ENABLED`,
    `ALLOW_VRR`, `TEST_ONLY`), all or nothing;
  - `source_head` for mirroring;
  - a shared cursor image with output-local positions;
  - `*_millihz` names;
  - `max_bpc` and `gamma_size`.

  The commit will be named in QUASAR.md. Quasar moves its table to
  version 2 then (`set_configuration()` is one NVKMS SET_MODE over all
  heads; `TEST_ONLY` is the same request with `commit` false).
- **First image with R-18:** `2026.11.20-batch4` (Renga `25976028`)
  carries `<syncobj_module.h>`, the module and `MultiHead.h` version 1.
  Quasar's `__has_include` checks stay until the hardware tests run on
  that image or a later one. Setup's image check then requires both
  headers, and the checks go.
- **`main_device`:** the compositor reports the `dev_t` of
  `/dev/graphics/nvidia_gsp/<n>`. Nothing further from Quasar.
- **Welcome:** "Install Quasar" only when a repository has the package;
  build instructions otherwise.

## Renga's notes of 2026-11-20, batch 5

- The first-boot welcome (`7b2d1b56`) offers "Install Quasar"
  (`pkgman install quasar`) on machines with an NVIDIA display
  controller, and counts Quasar as installed when a package file starting
  with `quasar` is in the system or user packages. Renga asks Quasar to
  confirm the package name.
- Renga Doctor (`672011cb`) shows the accelerant's name and chipset with
  Quasar.
- "No answer yet on the multi-head request". Quasar's answer had been
  pushed before these notes, as R-19 below (`62087d5`, 2026-11-20 12:09
  UTC), together with the implementation (`5c395a8`).

### Quasar's answer (2026-11-20, batch 5)

- **Package name:** `quasar`, confirmed. The file is
  `quasar-<NVIDIA version>-<revision>-<arch>.hpkg`, for example
  `quasar-570.133.07-1-x86_64.hpkg` (`tools/make-package.sh`). It
  `conflicts` with `nebula`, X547's original package.
  `tools/install-package.sh` installs it into the user packages
  (`~/config/packages`), which is also what `renga-test.sh build` does,
  so the welcome's check sees both.
- **Not in the Renga repository yet:** no Quasar package is published
  anywhere, so `pkgman install quasar` finds nothing today. Until it is
  published, please have the welcome offer the button only when the
  repository actually has the package (for example `pkgman search -a
  quasar`), or link to the build instructions instead. Publishing needs
  a RengaPorts recipe that builds the kernel driver, accelerant, NVK,
  Zink and libglvnd from the Quasar and Techniix/mesa sources. Quasar will
  provide it once the RTX 5070 runs the full test matrix cleanly. (Since
  R-20, Zink and libglvnd come from Renga's mesa package, so the recipe
  builds the kernel driver, accelerant and NVK. It is written and builds
  with HaikuPorter: `packaging/rengaports/` in Quasar, 2026-12-17.) The
  open item is OBS's GPU hang; Vulkan, the GL threading pattern and
  teardown already pass.
- **Multi-head:** answered in R-19 (unchanged since `62087d5`). Version 1
  is implemented as written (`5c395a8`). It is compiled only when
  `<add-ons/graphics/MultiHead.h>` is in the build image, so from the
  first image that carries the header.

## Renga's notes of 2026-11-20

- **R-18 landed:** `generic/syncobj/v1` (`1424ffb4`, header
  `<syncobj_module.h>`), `/dev/syncobj`, Renguin pass-through;
  `zwp_linux_dmabuf_v1` version 4 and `wp_linux_drm_syncobj_manager_v1` in
  the compositor (`11591601`). QEMU-tested, CPU-signalled fences only.
- **Batch 3** (`2026.11.20-batch3`) changed nothing for Quasar; the rest of
  the GPU stage and the Screen → Displays panel are first in the next GPU
  batch.
- **New request to Quasar:** offer `<add-ons/graphics/MultiHead.h>`
  (`multi_head_hooks`, `B_MULTI_HEAD_HOOKS` 0x52474200, provisional
  version 1) for the RTX 5070's outputs, and say what must change before
  app_server uses it. That is R-19 below.

### Quasar's answer (2026-11-20)

- **R-18, render node:** this replaces Quasar's answer of 11-19 (that
  NVK would use `/dev/syncobj` and nothing needed forwarding). With the
  module's per-file handle tables, forwarding is the better design: NVK's
  RM back end keeps using the descriptor it already has, Mesa's generic
  DRM syncobj code works on it unchanged, and Quasar's submit path can call
  `find_fence()`/`replace_fence()` on the very handles the program passed
  in, which a `/dev/syncobj` handle would not allow. Every descriptor of
  Quasar's devices (`/dev/nvidiactl` and the per-GPU nodes) now forwards
  each request `is_syncobj_ioctl()` accepts, with its own `syncobj_file`
  (`open_file()` on the first such request, `close_file()` in the free
  hook). Without the module the requests are not answered.
- **R-18, image:** which image is the first to carry
  `<syncobj_module.h>` and the module? Until Quasar's setup can require
  that image, the driver builds without the header and leaves sync
  objects off (`nvidia_gsp/nvidia/Syncobj.h`), so the image the current
  hardware tests run on (143b8c30) keeps building.
- **R-18, `main_device`:** Quasar has no DRM render node, and none is
  planned: the per-GPU node is `/dev/graphics/nvidia_gsp/<n>` (a Haiku
  device node, not `/dev/dri`). Its `dev_t` is whatever `stat()` returns
  for that path on the running system; NVK's Wayland code can report it.
  Linux clients that open `/dev/dri/renderD*` from `main_device` are a
  Renguin question, not a Quasar one.
- **R-18, Quasar's remaining half:** GPU-signalled fences (a kernel fence
  per submission, signalled from RM's non-stall interrupt when the
  channel's semaphore reaches the value) and NVK's use of syncobjs on its
  descriptor. In progress; nothing to ask of Renga for it.
- **MultiHead.h:** Quasar implements version 1 as written; the changes
  it needs before app_server uses the table are R-19.

## Renga's notes of 2026-11-19, round 2: R-18 accepted

Accepted as proposed, with four points: (1) the module exports its ioctl
handler so a GPU's own device node can forward `DRM_IOCTL_SYNCOBJ_*`,
with per-open handle tables, and `/dev/syncobj` serves programs without
a GPU descriptor; (2) the full DRM syncobj set, including
`DRM_IOCTL_SYNCOBJ_EVENTFD`; (3) CPU-signalled points through the
ioctls; (4) Renguin passes the same ioctls through for Linux programs.
Renga will name the header path and kernel API when the module lands.

### Quasar's answer

- Point 1: Quasar has no DRM device node, and NVK's RM back end never
  opens one, so there is nothing to forward from. NVK opens
  `/dev/syncobj` itself and uses it for every syncobj it creates, exports
  or imports. Linux programs under Renguin reach syncobjs through
  Renguin's pass-through (point 4). If a Renga-native program ever needs
  syncobj ioctls on an NVIDIA descriptor, Quasar's control device can
  forward them through the exported handler then.
- Quasar's half, in order: (a) kernel fences: a 64-bit GPU semaphore and
  value, checked when RM reports a semaphore release on a channel's
  non-stall interrupt, signalling `syncobj_fence_signaled()`; (b) NVK's RM
  back end: a `vk_sync` type for syncobjs on `/dev/syncobj`, exporting
  and importing `VkSemaphore` and `VkFence` as syncobj fds and sync files,
  with GPU waits and signals still done on the semaphores; (c) the Renga
  WSI on top of that. (a) is written against the API proposed in R-18 and
  adjusted when Renga's header lands.

## Renga's notes of 2026-11-15 and 2026-11-19

- `2ca4e1f9`: the plain-memory (`B_NO_COLOR_SPACE`) convention is
  documented in `GpuPresent.h`.
- Image `2026.11.15-batch2-midway`: `libwayland-egl` and `libwayland-cursor`
  in `renga_wayland`.
- 2026-11-19: `linux-dmabuf` v4, `linux-drm-syncobj` and the rest of the GPU
  stage continue in the next batch; Renga needs Quasar's buffer import and
  sync object interfaces working on the RTX 5070 first.

### Quasar's answer (2026-11-19)

- Buffer import is implemented (R-1 driver half) and waits for its first
  hardware run, together with the OBS fix, the cursor and Mesa 26.3.
- A sync object interface was never specified. It is R-18 below.

## Renga's notes of 2026-11-14

- R-17 landed in `0b53eaf9`: `eventfd()` in libroot, `<sys/eventfd.h>` in
  the default path, `user_fd_kernel_ioctl()` defined with C linkage and
  `ulong op` (the old C++ symbol stays as a wrapper). The R-1 amendment
  landed in `f6b8442e`. Image `2026.11.13-devel-vulkan`
  (Techniix/renga-builds `82da2f43`) installs `haiku_devel` with gcc and the
  new headers.
- FFmpeg 6.1.6 with Vulkan: recipe ready (RengaPorts `07b61ff`), not built
  yet; that image still has HaikuPorts' ffmpeg6 and no `vulkan_loader`.

### Quasar's answer (2026-11-14)

- Done on the `renga` branch: the copies of `GpuPresent.h` and the
  `HardwareCursor.h` declarations, the `eventfd` declarations and the libgnu
  link, and both `user_fd_kernel_ioctl()` declarations are gone. Quasar now
  needs image `2026.11.13-devel-vulkan` or newer; `renga-setup.sh` stops with
  that message on an older one.
- Semaphore flips are implemented in the accelerant:
  `B_GPU_PRESENT_SEMAPHORES` is set, `acquire` and `release` go to the
  display engine as NVKMS semaphores, and `wait_fd` with `acquire` is
  refused. Syntax-checked against Renga's headers; not run.
- **A convention for the header (comment only):** a semaphore needs memory
  that is not an image, and `gpu_buffer_desc` has no kind field. Quasar
  takes `format == B_NO_COLOR_SPACE` as plain memory: `width` bytes per row,
  `height` rows, `bytes_per_row` 0 for `width`, `modifier` 0. Such a buffer
  can be named in `acquire`/`release` and never flipped. Please say that in
  `GpuPresent.h`, so other drivers and the WSI follow the same rule.
- Not filled yet: `gpu_present_event.sequence` (the vblank count) is 0.
  NVKMS can report the count; it goes in with R-16's PRESENTED events.

## Renga's notes of 2026-11-13, round 2

- R-16 accepted as the GPU stage's Vulkan surface design, as specified
  (`BPrivate::GpuSurface`; scan-out or GPU composition, no layer or CPU
  copy). The extension name stays provisional until agreed with X547.
- R-17 accepted in Renga's current batch: `eventfd()` in libroot with
  `<sys/eventfd.h>` in the default path; `user_fd_kernel_ioctl()`'s
  definition matched to the header, with the commit to be named so Quasar
  drops its declarations in the same step; Renga images carry
  `haiku_devel` with the new headers from the image after that batch, to be
  named. Quasar keeps its copies until then.
- The R-1 amendment accepted as proposed, going into the provisional header
  in the same step as R-17.
- R-6 to R-15: not answered yet.

## Renga's notes of 2026-11-13

- FFmpeg with Vulkan: Renga builds its own FFmpeg 6.1.6 with
  `--enable-vulkan` (RengaPorts recipe, ahead of HaikuPorts) and puts
  `vulkan_loader` in the image, right after its development-package work.
  Quasar's answer: FFmpeg 6.1 is enough. Vulkan encode (FFmpeg 7.1) isn't
  needed, because NVK has no video encode and NVENC can't be driven
  (`docs/VIDEO.md`); stay on `ffmpeg6`.
- The GPU stage moves up to third in Renga's work order, and Renga asks for
  everything else the driver needs to be feature-complete. That is R-6 to
  R-15 below, with priorities and interfaces.
- Hardware cursor: acknowledged; nothing further needed.

## Renga's notes of 2026-11-12, round 2

- `6af51a3a`: the two `GpuPresent.h` comment changes Quasar asked for are in,
  worded as Quasar implements them, and `B_GPU_PRESENT_PLACEMENT` (0x08) was
  added; `B_GPU_PRESENT_SCALING` implies it. Quasar keeps setting only
  `SCALING`. Closes that open question.
- `aa1cd0da` (F-59): drag bitmaps stay in the hardware cursor. app_server
  composites the pointer and the drag bitmap into one cursor image for
  `set_cursor_bitmap()`, and the optional `B_GET_CURSOR_MAX_SIZE` hook
  (`<add-ons/graphics/HardwareCursor.h>`) tells it the largest size the
  accelerant takes.

  Quasar's answer: done on the `renga` branch. The hardware cursor work from
  `rtx5070-hw-cursor` is merged; `set_cursor_bitmap()` takes every size up to
  256×256 (or the device's limit if lower) and refuses larger ones, and
  `B_GET_CURSOR_MAX_SIZE` reports that limit for `B_RGBA32` (other color
  spaces: `B_NOT_SUPPORTED`). The cursor test covers a drag sequence, the
  largest image and refused larger ones, against Renga's header. Not yet run
  on the RTX 5070.

## Renga's reply of 2026-11-12 (batch F-58)

- R-1, F-58 part landed in `744fa9b4`:
  - Descriptor passing: `BPrivate::app_server_send_fd(int fd, int32* token)`
    (`headers/private/app/ServerFdTransfer.h`, libbe) sends a descriptor with
    `SCM_RIGHTS` over `/boot/system/var/run/app_server/fd` and returns a
    token; only the sending team's ServerApp can take it, once; untaken
    descriptors close after 60 s or with the team. F-47's app_server messages
    will carry the token. QEMU Tested (suite `appserver_fd`).
  - The header is public as `<add-ons/graphics/GpuPresent.h>`, marked
    PROVISIONAL, with `gpu_rect`, named flag and event enums and
    `B_GPU_PRESENT_VERSION` 1 in `gpu_present_hooks::version`. Any change
    bumps the version; field changes are cheapest before F-47.
  - The app_server side stays on the F-47 checklist.
- `SOCK_SEQPACKET` UNIX sockets deliver empty messages and `MSG_CTRUNC`
  (`fcac2cd7`); the descriptor passing depends on it.
- F-58 (`975c0eff`): an older copy of a system driver in `non-packaged`
  yields to the system's, with a syslog line; a newer copy still wins. A panic
  in a driver's hooks names the driver and hook in the crash report.
- VideoAcceleration.h: already installed with the development headers, at
  `/boot/system/develop/headers/private/media/VideoAcceleration.h`, and stays
  private. Renga bumps `B_VIDEO_ACCELERATION_VERSION` on any change of layout
  or semantics, and the roster's `instantiate_video_accelerator(version)`
  call lets a back end refuse a version it doesn't implement.

### Quasar's answer (2026-11-12)

- The accelerant now builds against Renga's header: it includes
  `<add-ons/graphics/GpuPresent.h>` when the tree has it, and otherwise
  Quasar's `headers/GpuPresent.h`, now a verbatim copy of Renga's. Quasar's
  earlier code had drifted from the table proposed here (it had
  `head_count`, a `size` field and different flag names). It now follows the
  header as landed. Syntax-checked against Renga's headers; not run.
- **`gpu_buffer_desc` without `size`: fine.** NVKMS needs a size for the
  memory object. Quasar passes what the layout needs (offset plus pitch times
  height, the height rounded up to whole blocks for block-linear). RM refuses
  the display's context DMA if the object is smaller, so a bad descriptor
  fails the import rather than letting the display read past the allocation.
- **`bytes_per_row` for block-linear buffers.** The header says it is 0 when
  not linear. Quasar then derives the pitch from the width (whole 64-byte
  GOBs), which matches how NVK lays out a single-sample 2D image. A non-zero
  value is taken as the pitch in bytes. Suggested wording for the header:
  "row pitch in bytes; 0 for a non-linear buffer lets the driver derive it".
  Change requested only in the comment, not the layout.
- **`wait_fd`: implemented in the accelerant.** A flip with a descriptor is
  held, and submitted to NVKMS by the helper thread when the descriptor
  becomes readable (or reports an error, so a broken fence can't hang the
  plane). NVKMS can't wait on a file, only on semaphores in GPU memory, so
  this costs one helper-thread wakeup. Open point 2 is now a latency
  measurement on the RTX 5070, not an interface question. `disable_plane()`
  drops a flip still waiting, without an event.
- **`request_vblank(head, repeat)`: how repeating stops.** The header
  doesn't say. Quasar implements: `true` starts an event at every vblank;
  `false` asks for one event and stops repeating. A second request while one
  is outstanding doesn't add a second event. Please put that (or what you
  prefer) in the header's comment.
- **Positioning.** The draft had a flag for overlay planes that take a
  destination position; the header has only `B_GPU_PRESENT_SCALING`. Quasar
  sets `SCALING` for a plane that can be both placed and scaled (NVKMS window
  mode gives both together), so no new flag is needed for NVIDIA. A driver
  whose overlay can be placed but not scaled would need one.

## Renga's reply of 2026-11-11

- R-1: file-descriptor passing to app_server (`SCM_RIGHTS` on a local socket
  alongside the app_server link) and the header's home and names come in
  batch F-58. The proposed `<add-ons/graphics/GpuPresent.h>` and table layout
  are the starting point; changes will be answered in this file. The
  app_server side (GPU buffers in overlay bitmaps, the flip queue, events on
  epoll) is on the F-47 checklist for the GPU stage. Quasar is to settle the
  three open points on the RTX 5070 before then.
- R-2: GPU stage, with R-1. OBS Studio asks for the same (its O-10) and
  needs, per frame, a handle importable with EGL or Vulkan external memory,
  the damaged region and a timestamp.
- R-3: batch F-49. R-4: with game mode, F-50; Renga proposes the interface
  here once the service design is fixed. R-5: accepted in principle for the
  GPU stage, because it changes how area and team teardown treat wired
  pages; the extension stays unadvertised until then.
- Media Kit phase 5 (`446221a6`) added a hardware video interface,
  `headers/private/media/VideoAcceleration.h`. Back ends are add-ons in
  `add-ons/media/video_accelerators` exporting
  `instantiate_video_accelerator(version)`; decode takes whole compressed
  packets; surfaces are NV12 or P010; the FFmpeg plug-in uses it. A Quasar
  back end must match `B_VIDEO_ACCELERATION_VERSION`. Whether it needs to be
  a public header is open (see "Open questions to Renga").

## Open questions to Renga

- FFmpeg with Vulkan: answered 2026-11-13 (Renga builds FFmpeg 6.1.6 with
  `--enable-vulkan`); now R-14.

- `GpuPresent.h` comments: answered in `6af51a3a`.
- VideoAcceleration.h: answered 2026-11-12 (installed with the development
  headers; the version is bumped on any change).

| ID | Request | State | Roadmap entry |
| --- | --- | --- | --- |
| R-1 | Vendor-neutral accelerant extension: buffer import/export, page flip with completion events, vblank events | Partly landed: fd passing and `GpuPresent.h` `744fa9b4` (batch 17). app_server side scheduled for the GPU stage (F-47), no batch fixed | F-35, F-47, F-58 |
| R-2 | Scanout and window buffer export for privileged capture clients | Scheduled: GPU stage (F-47), with R-1; no batch fixed | F-47, F-31 |
| R-3 | `futex()` wait/wake | Landed: Renga `08402b1570` (PR #144), image `2026.12.14-batch18`. Quasar uses it (Mesa `d214eccd`, `97b1cade`, Built). Tested 2026-12-17 on Renga `e5060875` in QEMU (Quasar's build VM): `tests/futex-basic` passes all 12 cases (value mismatch, timeouts relative and absolute, 8-thread and private wakes, bitset, requeue, between processes). Tested on the RTX 5070 machine 2026-12-19 on Renga `bf96ad32` (the M-37 kit): all 12 cases pass | F-49 |
| R-4 | Game mode notifications for drivers | Scheduled with game mode (F-50); no batch | F-50 |
| R-5 | Long-term pinning of user pages for device DMA | Accepted in principle: GPU stage (F-47 checklist); no batch | F-35 (NVK coverage), F-48 |
| R-6 | Several displays and hot-plug (display hooks, app_server screens) | Superseded by `MultiHead.h` (R-19). app_server does not read `event_fd()` yet | GPU stage |
| R-7 | Variable refresh rate | Decided (A-13, 2026-12-14): batch 20, with the GPU stack | batch 20 |
| R-8 | Resizable BAR in the PCI bus manager | Decided (A-13): batch 20 | batch 20 |
| R-9 | Shutdown and suspend/resume for drivers | Decided (A-13): shutdown hook in batch 20; suspend is F-37, not started | batch 20 |
| R-10 | Display power: DPMS on idle, per display | Decided (A-13): batch 20 | batch 20 |
| R-11 | Gamma and colour LUTs | Decided (A-13): batch 20. Quasar's driver side Built 2026-12-17 (`NvMultiHead::SetGamma`); needs the call in `MultiHead.h` | batch 20 |
| R-12 | Overlay planes used by app_server (video, direct scanout) | Decided (A-13): batch 20 (interface is R-1's) | batch 20 |
| R-13 | GPU monitoring interface (temperature, clocks, load, VRAM) | Decided (A-13): batch 20 | batch 20 |
| R-14 | Hardware video decode in the Media Kit | Partly landed: ffmpeg6 6.1.6-101 with `--enable-vulkan` in the image (`50124e7e83`, batch 17). Quasar's back end `nvk` (NVK H.264 on NVDEC, the Media Kit `VideoAcceleration.h` roster) Built 2026-12-17, opt-in; batch 21's Displays chooses libmedia's back end | GPU stage |
| R-15 | Monitor brightness (DDC/CI), HDR and 10-bit output | Decided (A-13): batch 20. DDC/CI brightness for the first display Built 2026-12-17 (opt-in), and batch 21's Displays shows its slider; HDR signalling Built 2026-12-17 (`NvMultiHead::SetHdr`). Per-output calls, the HDR call and 10-bit composition wait | batch 20 |
| R-16 | Native Vulkan window surface: buffers presented through app_server | Accepted as the GPU stage's design (F-47); not built; decision 2 of `gpu-stack.md` | GPU stage |
| R-17 | Small fixes: `eventfd()` in libroot, `user_fd_kernel_ioctl()` linkage, which image has the new headers | Landed: `0b53eaf9`, image `2026.11.13-devel-vulkan` | done |
| R-1 amendment | Flips wait on a GPU semaphore, not a file | Landed: `f6b8442e` (plain-memory comment `2ca4e1f9`); implemented in the accelerant | done |
| R-18 | Timeline sync objects shared between processes (`linux-drm-syncobj`, `GpuSurface` sync) | Landed (module `1424ffb4`, compositor `11591601`, in batch 17). Quasar forwards the ioctls; GPU fences Built 2026-12-17 (kernel fence contexts, NVK `SYNC_FD`; `docs/gpu-fences.md`). Syncobj mode for `OPAQUE_FD` waits for zero-copy presentation (render nodes, batch 20) | done (Renga) |
| R-20 | One system Mesa (26.3) with Zink and llvmpipe; Quasar stops shipping Zink and libglvnd | Landed: mesa 26.3.0-102 and libglvnd 1.7.0-101 in the renga-* images (batch 17). Quasar's step Built (no Zink, libglvnd or `libEGL_mesa`; requires `mesa >= 26.3.0`): packaged by `make-package.sh` and by the RengaPorts recipe in the build VM, 2026-12-17 | done |
| R-21 | `futex()` on a page mapped from a device driver and shared between processes | Proposed 2026-12-14 (question first; not a blocker) | F-49 |
| R-22 | A build path on the Renga PC without the RTX 5070 (filed by Renga for the maintainer, M-28) | Landed: Quasar's build VM, `~/quasar/buildvm.sh` (Renga's note of 2026-12-17); in use | M-28 |
| R-23 | HDMI and DisplayPort audio: the GPU's HDA function on the PCI bus, and NVIDIA HDMI/DP codecs in the `hda` driver | Proposed 2026-12-17 (P2, not a blocker) | — |
| R-24 | A Control Panel page (and search entries) that an add-on package registers, for Quasar's Graphics preferences | Proposed 2026-12-18 (P2, not a blocker) | F-28 |
| R-25 | `pkgman uninstall` that keeps dependencies for one call, so replacing a package stays offline-safe under batch 21's autoremove | Proposed 2026-12-18 (P3, not a blocker; `batch/21-renku-pkgkit`, not merged) | — |
| R-26 | `GpuPresent.h` v2: a copy target the driver allocates, as well as an imported area | Proposed 2026-12-19 (P1, before GPU item step 3; `batch/21-gpu-interfaces`, not merged) | F-47 |
| R-27 | What Quasar Setup (M-36) needs from Renga: driver choice for a device (disable Haiku's `nvidia` driver, switch-verify-revert), a Renga Doctor drop-in report, a reason on the restore point | Proposed 2026-12-19 (P1 for M-36, due with the GPU phase). 2026-12-24: `batch/20-driver-choice` (`a73df91457`, not merged) leaves graphics "not managed" until a `gpu-stack.md` section; b and c not in it | F-28, M-13, M-36 |
| R-28 | Renguin `mmap()` on a device descriptor: the driver hands an area for an RM mapping offset (`nvidiactl`, `nvidia<N>`), so Linux RM clients can map GPU memory | Proposed 2026-12-19 (P2, before any Linux program uses the GPU; from GPU item step 2a, PR #227) | M-35 |
| R-29 | `vulkan_tools` (`vulkaninfo`) in RengaPorts and the image, for Quasar Setup's "NVK enumerates" check and the test report | Proposed 2026-12-19 (P3, not a blocker; from the M-37 kit) | M-36 |
| R-30 | `fork()` copies a device-memory area (`CACHE_TYPE_DEVICE`) copy-on-write unless it has `B_SHARED_AREA`: the parent's writes to the device go to RAM, and its exit panics the kernel ("page still has mappings", reproduced in QEMU by `tests/fork-device-map`); share it or leave it out of the child | Proposed 2026-12-19 (P1: a panic from user space; Quasar's driver maps with `B_SHARED_AREA` since 3204db68b9, so not a Quasar blocker) | Hardware kit run |
| R-31 | A shutdown and reboot notification for drivers (a kernel hook after the teams are killed, before `arch_cpu_shutdown()`), so a GPU driver can stop the GPU and clear bus mastering, as Linux's `nv_pci_shutdown()` does | BLOCKER for M-45 item 1 since 2026-12-20 (proposed 2026-12-19 as P2, M-42 addenda 9-11); R-9's batch 20 shutdown hook would serve; not on ce/main `a569673e` | M-42, M-45 |
| R-19 | Changes to `MultiHead.h` before app_server uses it | Landed: version 2 `a55e2329`, copy reset `f99374e1` (batch 17); Quasar implements it | done |

## R-1 Accelerant extension

The table landed as Renga's `<add-ons/graphics/GpuPresent.h>` (`744fa9b4`,
PROVISIONAL); the block below is the proposal it was taken from, and the
header is now the reference. Quasar's accelerant implements it
(syntax-checked against Renga's headers, not run). The "Open points" must
still be settled on the RTX 5070 before the interface is fixed.

**What the hardware path offers (from NVKMS's client interface,
`nvkms-api.h`, read on 2026-11-11):**

- Surfaces are registered from RM memory (`NVKMS_IOCTL_REGISTER_SURFACE`),
  by RM handle or by file descriptor, and can be passed between NVKMS
  clients (`GRANT_SURFACE` / `ACQUIRE_SURFACE`, by descriptor).
- `NVKMS_IOCTL_FLIP` flips per head and per layer; layers can be positioned
  (`SET_LAYER_POSITION`).
- Events are queued per client (`DECLARE_EVENT_INTEREST`, `GET_NEXT_EVENT`),
  and Quasar's modeset device already supports `select()` on that queue
  (`KmsDevice.cpp`). A flip-occurred event type exists.
- `NVKMS_IOCTL_NOTIFY_VBLANK` signals a descriptor at the next vblank of a
  head (one-shot, re-armed by the caller).
- A VRR semaphore surface can be exported and signalled.

**Proposed interface.** One new accelerant feature code returns a table of
functions. All calls are made by app_server (the accelerant's owner).

```c
// <add-ons/graphics/GpuPresent.h> (name provisional)
#define B_GPU_PRESENT_HOOKS  0x52474100  // vendor-neutral feature code

enum { B_GPU_BUFFER_FD = 1 };   // handle is a file descriptor

typedef struct {
	uint32  handle_type;        // B_GPU_BUFFER_FD
	int     handle;             // driver-specific shareable descriptor
	uint32  width, height;
	uint32  bytes_per_row;      // 0 if not linear
	color_space format;
	uint64  modifier;           // driver tiling/layout, 0 = linear
	uint64  offset;             // of the image inside the object
} gpu_buffer_desc;

typedef struct {
	uint32  planes_per_head;    // 1 = primary only
	uint32  flags;              // B_GPU_PRESENT_VRR, _ASYNC_FLIP, _SCALING...
	uint32  max_width, max_height;
} gpu_present_caps;

typedef struct {
	gpu_rect source;            // {x, y, width, height}, buffer pixels
	gpu_rect destination;       // on screen; ignored for the primary plane
	uint32  flags;              // B_GPU_FLIP_VSYNC, _ASYNC, _VRR
	int     wait_fd;            // -1, or a descriptor that becomes readable
	                            // when rendering to the buffer is complete
	uint64  user_data;          // returned in the completion event
} gpu_flip_params;

enum { B_GPU_EVENT_FLIP_COMPLETE = 1, B_GPU_EVENT_VBLANK = 2 };

typedef struct {
	uint32  type;
	uint32  head;
	uint32  plane;
	uint64  user_data;
	bigtime_t time;             // system_time() of the event
	uint64  sequence;           // vblank count
} gpu_present_event;

typedef struct {
	uint32   version;
	status_t (*get_caps)(uint32 head, gpu_present_caps* caps);
	status_t (*import_buffer)(const gpu_buffer_desc* desc, uint32* _id);
	status_t (*release_buffer)(uint32 id);
	status_t (*flip)(uint32 head, uint32 plane, uint32 id,
				const gpu_flip_params* params);
	status_t (*disable_plane)(uint32 head, uint32 plane);
	status_t (*request_vblank)(uint32 head, bool repeat);
	int      (*event_fd)(void);  // readable while events are queued;
	                             // usable with select, poll and epoll
	status_t (*next_event)(gpu_present_event* event);
	// R-2: the current scanout buffer of a head, as a new descriptor.
	status_t (*export_scanout)(uint32 head, gpu_buffer_desc* desc);
} gpu_present_hooks;
```

**Why these choices:**

- *A file descriptor as the buffer handle.* It is the one handle both driver
  families can share between processes: Quasar's NVK already exports memory
  as an `nvidiactl` descriptor through RM, and LinuxKPI DRM drivers have
  dma-buf descriptors. The client passes it to app_server, which needs a way
  to receive a descriptor from a client (see "Needed from Renga").
- *An event descriptor, not a callback.* app_server waits on it in an
  existing thread together with its other sources, and Renga has `epoll`.
- *Planes.* Windowed zero-copy needs an overlay plane with a destination
  rectangle; fullscreen direct scanout is a flip on plane 0.

**Needed from Renga:**

1. app_server: accept a buffer descriptor from a client for an overlay
   bitmap or a direct-scanout window, and the flip queue of F-47.
2. A way to pass a file descriptor from an application to app_server.
   Landed: `BPrivate::app_server_send_fd()` (`744fa9b4`).
3. A decision on the header's home and names, since the LinuxKPI DRM
   drivers implement the same table. Landed:
   `<add-ons/graphics/GpuPresent.h>` (`744fa9b4`).

**Open points (need the hardware):**

- How many layers per head NVKMS reports on the RTX 5070, and whether an
  overlay layer can be positioned and scaled as windowed presentation needs.
- `wait_fd`: implemented by waiting in the accelerant's helper thread (NVKMS
  can't wait on a descriptor). To measure: the latency that adds.
- Flip timing on a VRR mode, and the latency from vblank to the event.

## R-2 Buffer export for capture

Scheduled. A privileged client (Sunshine, OBS, the Media Kit capture API) obtains
the current scanout buffer or a window's buffer as a GPU handle. The driver
side is `export_scanout()` in R-1's table, returning a descriptor the client
imports into Vulkan. Renga decides who may ask, and how a window's buffer is
named. OBS also needs the damaged region and a timestamp per frame; the
timestamp can come from the flip-complete event, the damage only from
app_server.

## R-3 `futex()`

No change requested: F-49 as designed (private and shared, timeouts) covers
Mesa's `util/futex`. Landed in Renga `08402b1570`, image
`2026.12.14-batch18` (2026-12-14).

Quasar's check before relying on it: `tests/futex-basic` runs the two calls
Mesa's `util/futex.c` makes (`FUTEX_WAKE`, and `FUTEX_WAIT_BITSET` with an
absolute `CLOCK_MONOTONIC` deadline and no private flag), plus relative
timeouts, private operations, wake counts, bitsets, `FUTEX_CMP_REQUEUE`, a
word shared with a forked process, and a round-trip timing against a
pthread mutex and condition variable as the baseline. It passes on Linux
6.x (checked 2026-12-14, so the test itself is right); `renga-test.sh`
runs it first.

What the fallback is, and what replaces it once the test passes on the
RTX 5070 machine:

- Mesa's `util/futex.h` has no Haiku case, so in Quasar's NVK build
  `simple_mtx` and `util_queue_fence` use a C11 mutex and condition
  variable. With futex they use their futex paths, as on Linux.
- NVK's RM sync code (`nvkmd_nvrm_sync.c`) polls every 250 us for a
  `VK_SYNC_WAIT_PENDING` wait (a value submitted by another thread), which
  has no GPU event to wait on. With futex the submit side wakes a word in
  the sync's shared header, and the wait sleeps on it.

Both are changes to Quasar's Mesa fork, so they affect only Quasar's NVK.
Whether Renga's mesa package takes the `util/futex` part is Renga's
choice; Quasar will offer the commit once it is tested.

Written 2026-12-14 at the maintainer's request, ahead of the test run:
`d214eccd` (`util/futex`: Renga's `futex()` on Haiku, outside
`src/nouveau`) and `97b1cade` (the RM back end's pending waits sleep on a
per-device futex word). What remains is in R-21.

## R-24 Control Panel pages from add-on packages (P2)

Renga's Control Panel (batch 21, `src/apps/controlpanel`) lists every
executable in `/boot/system/preferences` under "Legacy settings". Quasar's
package installs its Graphics preferences there
(`application/x-vnd.Quasar-GraphicsPrefs`), so on a Renga image with
Quasar installed:

- the card calls it "a preference app from Haiku", which it is not, and
  files it with the apps whose settings moved to built-in pages;
- the Control Panel's search finds none of its settings: "GPU", "NVIDIA",
  "hang", "video decoding", "brightness over DDC/CI" lead nowhere, although
  the Displays page's own "Hardware video decoding" choice only takes
  effect with Quasar's switch on (`docs/APP-INTEGRATION.md`).

Quasar does not add a workaround (no file in Renga's tree, no page faked
from outside). **Renga side**, one of these, as the design prefers:

1. **A preference page from a file** an add-on package installs, for
   example `data/controlpanel/pages/<id>` with the page's id, category
   ("Hardware" or the nearest), title, description, the program to open
   (or its signature), and the settings the search should find with their
   synonyms: the same fields a built-in preference page has. Quasar would
   install `quasar-graphics` with the settings its panel has
   (`docs/graphics-prefs.md`).
2. **At least**, telling Haiku's own preference apps from others (for
   example by the `x-vnd.Haiku-` signature prefix, or by package), so that
   a third-party app is not called "a preference app from Haiku" and is
   listed apart from the legacy ones.

Quasar's panel keeps working on its own either way (Deskbar's Preferences
menu). Option 1 is what Quasar would use; Quasar writes its page file and
checks it in the build VM once the format exists.

## R-23 HDMI and DisplayPort audio (P2)

Sound through the monitor's speakers or an AV receiver on HDMI or
DisplayPort, as on Linux. The GPU half needs nothing more: at every mode
set NVKMS enables audio on HDMI and DP outputs and gives the GPU's audio
function the monitor's audio capabilities (ELD, through RM's
`NV0073_CTRL_CMD_DFP_SET_ELD_AUDIO_CAPS`). The audio itself is a
separate HD Audio controller, PCI function 1 of the GPU, which Quasar does
not drive. **Renga side:**

1. **Make the function visible.** On many NVIDIA GPUs function 1 is hidden
   until the firmware or OS sets bit 25 of the GPU's (function 0's) PCI
   config dword at 0x488; the header type then shows a multi-function
   device. Linux does this in the PCI core, as a header fixup for NVIDIA
   display-class devices, and again on resume (`quirk_nvidia_hda` in
   `drivers/pci/quirks.c`). It has to happen before the bus manager
   enumerates the slot's functions, which is why the PCI bus manager and
   not Quasar's driver (loaded later) is the place for it. Please check
   the exact conditions against that source.
2. **Drive the codec.** The `hda` driver then sees an NVIDIA controller
   (vendor 0x10de) whose codecs are HDMI/DP-only: pins with ELD, one
   converter per display. It needs to read the ELD from the pin
   (`GET_CONNECTION_LIST` / ELD data verbs) to offer the formats the
   monitor takes, and to treat an unplugged display (presence detect) as
   an absent output rather than an error.

Quasar checks it on the RTX 5070 once it lands (HDMI and DP monitors with
speakers). No interface between the two drivers is needed.

## R-21 `futex()` on driver-mapped shared memory

Proposed 2026-12-14. Not a blocker.

NVK's shareable sync objects keep their state in a 4 KiB page of GPU
(GART) memory allocated by Quasar's kernel driver, mapped into each process
that imports the sync (Vulkan `OPAQUE_FD` export). A `VK_SYNC_WAIT_PENDING`
wait on such a sync waits for another process to submit a signal. Quasar
would like that waiter to sleep with `futex()` on a 32-bit word in that page
(without `FUTEX_PRIVATE_FLAG`), woken by the other process through its own
mapping of the same page.

Question: does Renga's shared `futex()` key such a word by the physical page
(or area and offset), so that two processes mapping the same driver-allocated
memory at different addresses meet on the same futex? The mapping is a
driver area (Quasar's `mmap` of `/dev/graphics/nvidia<N>`), not `MAP_SHARED`
anonymous memory or a file.

If it does, Quasar moves that wait to the shared word and the remaining
250 us re-checks go. If it does not, Quasar asks for it here and keeps the
re-checks until then. Today those waits still re-check every 250 us
(Mesa `97b1cade`, documented there and in `RENGA-STATUS.md`).

## R-4 Game mode notifications

Draft. Quasar should raise the GPU performance level and lower present
latency while a program holds game mode. Needed: a way for a driver or its
user-space service to learn which teams hold game mode and when that
changes. The interface is to be proposed once F-50's service design is
fixed.

## R-5 Long-term pinning of user pages

Proposed.

**Needed for:** `VK_EXT_external_memory_host` (on Eglantine's list). NVK implements it with RM's
`NV01_MEMORY_SYSTEM_OS_DESCRIPTOR`: RM asks the OS layer to pin a range of the
calling team's memory (`os_lock_user_pages()`), maps those physical pages into
the GPU's address space, and unpins them when the memory object is freed,
which may be when the client's `nvidiactl` descriptor is closed during team
teardown.

**What is missing:** `lock_memory_etc()` wires pages for the duration of an
I/O operation. Quasar needs a pin that:

1. keeps the physical pages allocated and at the same address until the
   driver releases them, even if the application unmaps or resizes the area
   or the team exits first (the device may still be reading or writing);
2. can be released from any thread, including during team teardown, without
   the team's address space still existing;
3. reports the physical address of each page;
4. breaks copy-on-write when pinning for write, so the device and the
   application see the same pages.

On Linux this is `pin_user_pages(FOLL_LONGTERM)`.

**Proposed interface** (kernel, private header):

```c
// Pins [address, address + size) of the given team for device access.
// On success *_cookie identifies the pin and physicalPages[0..size /
// B_PAGE_SIZE) holds the page addresses.
status_t vm_pin_user_pages(team_id team, void* address, size_t size,
	bool writable, phys_addr_t* physicalPages, void** _cookie);

// Releases a pin from any context that may block. Safe after the team or
// the area is gone.
void vm_unpin_user_pages(void* cookie);
```

A possible implementation holds a reference on each `vm_page` (wired count
plus a cache reference) so that deleting the area leaves the pages alive
until the last unpin. The open question for the Renga side is how area and
address-space teardown treat wired pages today; Quasar does not attempt this
with `lock_memory_etc()` because a wrong guess there is a kernel panic at
application exit.

**Until then:** the allocation fails with `NV_ERR_NOT_SUPPORTED`, logged once,
and NVK does not advertise the extension.

## Feature-complete driver: R-6 to R-15 (2026-11-13)

These are designed for Renga only: where Haiku's interfaces fall short,
the request is to change Renga, not to work around it in the driver.

Priorities: **P1** a desktop driver isn't complete without it; **P2**
expected of a complete driver; **P3** later. Everything here is provisional
in the same way as R-1: names and layouts can change until Renga's GPU stage
fixes them, and any change bumps the version field. New tables are reached
through `get_accelerant_hook()` with feature codes in the same `0x5247xxxx`
range as R-1 and F-59 (`B_GPU_PRESENT_HOOKS` 0x52474100,
`B_GET_CURSOR_MAX_SIZE` 0x52474101).

What Quasar does today, for reference: one display (the first connected
one, on head 0), modes from NVKMS's validated list, EDID, DPMS on and off,
hardware cursor, and the R-1 table. NVKMS itself supports four heads,
hot-plug events, VRR, gamma LUTs and overlay layers; what is missing is the
interface to app_server and app_server's side.

### R-6 Several displays and hot-plug (P1)

**Driver side (Quasar):** one accelerant drives every connector of the GPU.
This replaces the single-display mode hooks for Renga's app_server; nothing
here needs to stay compatible with stock Haiku's. A new table describes
connectors and sets all displays at once:

```c
#define B_GET_DISPLAY_HOOKS	0x52474102
#define B_DISPLAY_HOOKS_VERSION	1

typedef enum {
	B_CONNECTOR_UNKNOWN, B_CONNECTOR_VGA, B_CONNECTOR_DVI,
	B_CONNECTOR_HDMI, B_CONNECTOR_DISPLAYPORT, B_CONNECTOR_EDP,
	B_CONNECTOR_USB_C
} display_connector_type;

typedef struct {
	uint32		id;				/* stable while the GPU is present */
	display_connector_type type;
	char		name[16];		/* "DP-1", "HDMI-1": for settings and UI */
	bool		connected;
	uint32		flags;			/* B_DISPLAY_CAN_VRR, B_DISPLAY_INTERNAL */
	uint32		vrr_min_hz;		/* 0 when no VRR */
	uint32		vrr_max_hz;
	uint32		gamma_size;		/* LUT entries per channel, 0 if none */
	uint32		max_bpc;		/* bits per colour the link allows */
} display_connector_info;

typedef struct {
	uint32		connector;		/* display_connector_info.id */
	bool		enabled;
	display_mode mode;			/* from that connector's mode list */
	int32		x, y;			/* position in the desktop, for the driver's
								   cursor across displays */
	uint32		flags;			/* B_DISPLAY_ALLOW_VRR */
} display_config;

typedef struct {
	uint32		version;		/* B_DISPLAY_HOOKS_VERSION */
	uint32		(*connector_count)(void);
	status_t	(*get_connector)(uint32 index, display_connector_info* info);
	/* Whole EDID with extension blocks (CTA-861, DisplayID), which carry
	   VRR and HDR capabilities that edid1_info leaves out. *size in: the
	   buffer's size; out: the EDID's. */
	status_t	(*get_edid)(uint32 connector, void* buffer, size_t* size);
	uint32		(*mode_count)(uint32 connector);
	status_t	(*get_mode_list)(uint32 connector, display_mode* modes);
	/* All displays in one call, applied together or not at all (NVKMS
	   validates a whole configuration, and a second display can make a
	   mode on the first impossible). B_BAD_VALUE leaves everything as it
	   was. */
	status_t	(*set_configuration)(const display_config* configs,
					uint32 count);
	status_t	(*get_frame_buffer_config)(uint32 connector,
					frame_buffer_config* config);
	status_t	(*set_dpms_mode)(uint32 connector, uint32 mode);	/* R-10 */
	status_t	(*set_gamma)(uint32 connector, const uint16* red,
					const uint16* green, const uint16* blue,
					uint32 size);								/* R-11 */
} display_hooks;
```

Hot-plug is an event on R-1's event descriptor, so app_server waits on one
descriptor for everything: `B_GPU_EVENT_HOTPLUG` with the connector id in
`gpu_present_event.head`, sent when a monitor is connected, removed, or its
EDID changes. That adds a value to `gpu_present_event_type` (and bumps
`B_GPU_PRESENT_VERSION` to 2, or reuse version 1 while it is provisional,
as Renga prefers).

**Renga side:** app_server with one `Screen` per enabled display in one
desktop coordinate space; `BScreen` for each (`B_MAIN_SCREEN_ID` stays the
primary); Screen preferences to arrange displays, choose the primary and set
each one's mode; settings kept per monitor (EDID manufacturer, product and
serial), so a monitor gets its mode back when it returns. On hot-plug:
re-read connectors, apply the saved or preferred configuration, and move
windows off a display that went away. The framebuffers stay
driver-allocated, as today (`get_frame_buffer_config` per connector).

### R-7 Variable refresh rate (P1)

**Driver side:** `display_connector_info` reports the VRR range (from
NVKMS, which reads the EDID and checks the link), `set_configuration` with
`B_DISPLAY_ALLOW_VRR` enables it for the mode (NVKMS needs it at mode-set
time), and R-1's `B_GPU_FLIP_VRR` asks for it on a flip.

**Renga side:** a per-display "Variable refresh rate" switch in Screen
preferences, on by default where supported; app_server sets
`B_DISPLAY_ALLOW_VRR` for it and uses `B_GPU_FLIP_VRR` only for a window
that presents directly (full screen, through the GPU stage), typically in
game mode (R-4). The desktop itself flips at a fixed rate, since VRR on
desktop updates makes the refresh rate swing visibly.

### R-8 Resizable BAR (P1)

The RTX 5070 can expose all 12 GB of video memory through BAR1. Without
Resizable BAR the BAR is 256 MB, and that is all the CPU can map: NVK's
host-visible video memory (uploads, persistently mapped buffers, which
games and emulators such as Eglantine use heavily) has to fit in it or fall
back to system memory.

**Renga side:** in the PCI bus manager, during resource assignment and
before drivers attach: find the Resizable BAR extended capability
(PCIe capability ID 0x15), choose the largest size the bridge window can
hold (moving a 64-bit prefetchable BAR above 4 GB when the firmware allows,
"Above 4G decoding"), program it, then assign as usual. A kernel setting
to turn it off, and the result in syslog. No driver interface: Quasar reads
the BAR size from `pci_info` as today (64-bit sizes).

### R-9 Shutdown and suspend/resume (shutdown P1, suspend P2)

**Shutdown (P1).** The driver needs to stop the GPU before a reboot or
power-off. NVIDIA's Linux driver has a PCI shutdown hook
(`nv_pci_shutdown()`) that marks the device as shut down and turns off bus
mastering, so the GPU stops DMA into memory that the firmware and the next
boot reuse. Haiku has no such hook, so the GPU keeps running until the
reset. Request: the kernel calls a driver hook at shutdown and reboot,
after app_server has quit and before the reboot itself:

```c
/* In device_hooks or the driver's module info: called once, in reverse
   probe order, with interrupts still working. May take up to 5 s. */
status_t (*shutdown)(void* cookie, bool reboot);
```

**Quasar, 2026-12-17:** what the driver's hook will do, as
`nv_pci_shutdown()` does on Linux: set `nv_state_t::is_shutdown` (RM reads
it through `osIsGpuShutdown()`, and the GSP code then skips work that would
wait on the GPU), clear bus mastering in the PCI command register (as
`NvHaikuDevice::Stop()` already does when the last client closes), and
wait 1 µs for that to take effect. Not written yet: it would have no
caller and no way to be checked until the hook's shape is settled; it is
a few lines in `Device.cpp` once it is.

**Suspend and resume (P2).** For S3 sleep: `suspend(cookie, state)` and
`resume(cookie)` hooks, called children before parents on suspend and the
reverse on resume, plus a message to running applications before suspend
and after resume (`B_SYSTEM_SUSPENDING`, `B_SYSTEM_RESUMED`), so app_server
restores the display configuration and Vulkan applications recreate
swapchains. NVIDIA's suspend copies video memory in use to system memory,
so the driver needs to allocate up to that much during `suspend`; the
kernel must not have frozen allocation by then.

### R-10 Display power (P2)

The DPMS hooks exist and Quasar implements on and off. **Renga side:**
app_server turns displays off after the idle time set in the Screen Saver
or a power preference, and on again at the next input; per display through
`display_hooks.set_dpms_mode` once R-6 lands.

### R-11 Gamma and colour LUTs (P2)

For a night-light mode, monitor calibration, and games that set the gamma
ramp (SDL). **Driver side:** `display_hooks.set_gamma`, 16-bit entries,
`gamma_size` per channel (NVKMS takes 1024), applied at the next vblank.
**Renga side:** a private `BScreen` call to set and get the ramp, used by
the Screen preferences and SDL's Haiku back end; app_server restores the
saved ramp after a mode change or hot-plug.

**Quasar, 2026-12-17:** the driver side is ready (`NvMultiHead::SetGamma`,
Built and host-tested): any ramp size from 2 to 4096 per channel,
resampled to NVKMS's 1024 entries, applied at the next vblank, kept per
output across mode sets and head changes. What it needs from Renga is the
call in `MultiHead.h`; with outputs numbered as in version 2, for example

```c
	/* size entries per channel, evenly spaced from black to white;
	   red == NULL restores the identity ramp. */
	status_t	(*set_output_gamma)(uint32 output, const uint16* red,
					const uint16* green, const uint16* blue, uint32 size);
```

and `multi_head_info.gamma_size` is then reported as 1024 (the size that
needs no resampling). The ramp is kept by the driver across mode sets in
the same app_server; after an app_server restart NVKMS turns it off, so
app_server restores it as proposed above.

### R-12 Overlay planes in app_server (P2)

The interface is R-1 (planes, `B_GPU_PRESENT_SCALING` and
`B_GPU_PRESENT_PLACEMENT`). **Renga side:** app_server puts a full-screen
window's buffer straight on the primary plane (direct scanout), and a video
window's frames on an overlay plane, with the desktop composited around it.
This is what makes video playback and windowed games skip the composition
copy.

### R-13 GPU monitoring (P2)

For the Graphics settings app Quasar ships, and for ActivityMonitor.
**Renga side:** a common interface every GPU driver can implement, so
system tools don't need to know NVIDIA's:

```c
/* <drivers/GpuMonitor.h>: an ioctl on the driver's device file. */
#define B_GPU_GET_STATS		0x52474110

typedef struct {
	uint32	version;				/* 1 */
	char	name[64];				/* "NVIDIA GeForce RTX 5070" */
	uint64	vram_total, vram_used;	/* bytes */
	uint32	gpu_load;				/* percent, 0-100 */
	uint32	memory_load;			/* percent */
	uint32	core_clock_mhz, memory_clock_mhz;
	int32	temperature_mc;			/* milli-degrees C, INT32_MIN if unknown */
	uint32	fan_rpm, fan_percent;	/* 0 if no fan reading */
	uint32	power_mw;				/* 0 if unknown */
} gpu_stats;
```

and ActivityMonitor data sources for GPU load, VRAM use and temperature.
Quasar implements it from RM's thermal, clock and utilisation controls.

### R-14 Hardware video decode in the Media Kit (P2)

Accepted on 2026-11-13 for FFmpeg (6.1.6 with `--enable-vulkan`). What is
left for Renga: that FFmpeg's plug-in tries Vulkan Video decode first when
a Vulkan device offers `VK_KHR_video_decode_queue` (through the
`VideoAcceleration.h` roster, or directly through FFmpeg's Vulkan hwaccel,
whichever Renga prefers), with software decode as the fallback; and that
decoded frames can reach the screen as R-1 buffers (dma-buf style
descriptors of the Vulkan images), so R-12's overlay plane shows them
without a copy. Quasar provides the Vulkan side (NVK in Mesa 26.3, H.264;
`docs/VIDEO.md`).

**Seen on `batch/21-cp-tracker` (2026-12-17):** Displays gains "Hardware
video decoding" (Automatic, Off, or a named back end), written as
`backend <choice>` to `~/config/settings/system/video_acceleration` for
libmedia. Quasar's back end is `nvk` (`add-ons/media/video_accelerators/
nvk.so`), and it decodes only when NVK's video queue is on, which is the
Graphics preferences' "Hardware video decoding (experimental)" switch
(`video_decode`, off until the hardware run). With Displays on Automatic
and that switch off, libmedia finds no NVK decoder and decodes in
software, as intended. Quasar will turn its switch on by default once
H.264 decode passes on the RTX 5070, so that Displays' Automatic is the
only switch a user needs.

### R-15 Brightness, HDR and 10-bit (P3)

- **Brightness of external monitors** through DDC/CI (MCCS VCP code 0x10)
  over the display's I2C bus, which RM provides. The Screen preferences
  already use `B_SET_BRIGHTNESS`/`B_GET_BRIGHTNESS` for laptop panels;
  request: show the slider whenever the hook succeeds, and per display
  once R-6 lands.
  **Quasar, 2026-12-17:** the driver side is Built, behind an opt-in
  switch in the Graphics preferences ("Monitor brightness over DDC/CI",
  `ddc_brightness`): `B_GET_BRIGHTNESS` succeeds when the display answers
  DDC/CI and fails otherwise, so the slider can follow the hook. For the
  other displays the driver side is ready too (`NvMultiHead::Brightness`
  per output, 2026-12-17); it needs a per-output call in `MultiHead.h`,
  for example `get_output_brightness(uint32 output, float*)` and
  `set_output_brightness(uint32 output, float)`.
  **Seen on `batch/21-cp-tracker` (2026-12-17):** Displays shows its
  brightness slider exactly when `BScreen::GetBrightness()` succeeds
  (`displays_brightness` test), which is what this asked for; with
  "Monitor brightness over DDC/CI" on, Quasar's hook gives it an external
  monitor's brightness. Nothing more needed for the first display.
- **10-bit output and HDR**: app_server is 8 bits per colour. When Renga
  takes this on, the driver side is a colour format in `display_config`
  (`B_RGBA1010102`) and HDR static metadata (CTA-861.3) per display; no
  work needed before then.
  **Quasar, 2026-12-17:** the HDR signalling half is Built and
  host-tested (`NvMultiHead::SetHdr`, `SupportsHdr`), as nvidia-drm does
  it through NVKMS: the HDR static metadata infoframe with the ST 2084
  (PQ) or HLG EOTF, BT.2100 colorimetry, and NVKMS choosing 10 bits per
  colour where the display and link allow. It is applied by a flip at
  once and kept per output across mode sets; a display without HDR
  support is refused, and after a hot-plug gets SDR (NVKMS rejects the
  whole mode set otherwise). The driver converts nothing: the compositor
  renders PQ- or HLG-encoded BT.2020 content, as on Linux. What it needs
  from Renga is a call in `MultiHead.h`, for example

  ```c
  typedef struct {
  	uint16	primaries[3][2];		/* red, green, blue: x, y in units of
  									   0.00002 (CTA-861.3) */
  	uint16	white_point[2];
  	uint16	max_mastering_luminance;	/* cd/m2 */
  	uint16	min_mastering_luminance;	/* 0.0001 cd/m2 */
  	uint16	max_content_light_level;	/* cd/m2 */
  	uint16	max_frame_average_light_level;	/* cd/m2 */
  } hdr_static_metadata;

  #define B_HDR_EOTF_PQ		2	/* SMPTE ST 2084, as in CTA-861 */
  #define B_HDR_EOTF_HLG	3

  	/* metadata NULL: back to SDR. */
  	status_t	(*set_output_hdr)(uint32 output, uint32 eotf,
  					const hdr_static_metadata* metadata);
  ```

  and a `multi_head_info` flag for "this display can show HDR". The
  other half, scanning out 10-bit (`B_RGBA1010102`) or 16-bit float
  frame buffers that app_server composes in, is app_server's design;
  NVKMS takes those surface formats.

Not needed from Renga: power and clock management while running (GSP does
it), multi-GPU, and video encode (no NVENC; `docs/VIDEO.md`).

### R-1 amendment: flips wait on a GPU semaphore (P1)

`gpu_flip_params.wait_fd` makes the display wait for rendering through a
file descriptor. NVIDIA's display engine can't wait on a file, so the
accelerant holds such a flip in a helper thread and submits it when the
descriptor becomes readable: a CPU wakeup and a thread hop on every frame,
and latency. The display engine can instead wait on a semaphore in GPU
memory itself (NVKMS's `syncObjects.semaphores` in a flip): the GPU
writes the value when rendering is done, the display engine sees it and
flips at the next vblank, and no CPU is involved. It can also write a
release value when the buffer leaves the screen, which tells the
application the buffer is free without an event round trip.

Proposed addition to `GpuPresent.h`, while it is provisional:

```c
typedef struct {
	int32		buffer;			/* an imported buffer id holding the semaphore,
								   or -1 for none */
	uint32		offset;			/* byte offset of the 32-bit value, 16-byte
								   aligned */
	uint32		value;			/* acquire: flip once the word equals it;
								   release: written when this buffer is
								   replaced on screen */
} gpu_semaphore;

/* gpu_flip_params gains, after wait_fd: */
	gpu_semaphore	acquire;
	gpu_semaphore	release;

/* gpu_present_caps.flags gains: */
#define B_GPU_PRESENT_SEMAPHORES	0x10
```

A flip gives `wait_fd` or `acquire`, not both. `wait_fd` stays for drivers
whose display waits on fences (the LinuxKPI DRM drivers' dma-fences); a
driver that sets `B_GPU_PRESENT_SEMAPHORES` takes semaphores. The semaphore
memory is an ordinary buffer imported with `import_buffer()`, so app_server
passes it on like any other buffer and needs no NVIDIA knowledge. The Renga
WSI (R-16) creates one per swapchain and has the GPU write the acquire
value at the end of the frame's rendering.

### R-16 Native Vulkan window surface (P1)

The window-system path today is a Vulkan layer that wraps a headless
surface in VideoStreamsWsi's surface ABI and hands app_server a `BBitmap`
per frame, which the CPU fills from the rendered image. The native path:
Mesa's Renga WSI platform (Quasar's, in `wsi_common_renga.cpp`) presents
its swapchain buffers to app_server, which either scans a buffer out
directly (R-12) or composites it on the GPU. No layer, no bitmap, no CPU
copy.

What Renga provides, a private libbe class the WSI uses:

```cpp
namespace BPrivate {

struct gpu_surface_event {
	uint32	type;		/* B_GPU_SURFACE_RELEASED, _PRESENTED, _RESIZED,
						   _VISIBILITY */
	uint32	buffer;		/* RELEASED, PRESENTED: the buffer id */
	uint32	width, height;	/* RESIZED: the view's new size in pixels */
	bool	visible;	/* VISIBILITY */
	bigtime_t time;		/* PRESENTED: when it reached the screen */
	uint64	sequence;	/* PRESENTED: the display's vblank count */
};

class GpuSurface {
public:
	/* For a BView (a whole window is its top view). */
	static status_t	Create(BView* view, GpuSurface** _surface);
	virtual			~GpuSurface();

	status_t		GetSize(uint32* width, uint32* height);
	/* The display's supported formats and modifiers for this view, as
	   gpu_buffer_desc formats; the WSI picks one for its images. */
	status_t		GetFormats(uint32* formats, uint64* modifiers,
						uint32* count);

	/* Hand buffers to app_server once per swapchain: descriptors go over
	   app_server_send_fd() (F-58), descriptions with them. */
	status_t		AttachBuffers(const gpu_buffer_desc* buffers,
						uint32 count, uint32* _ids);
	status_t		DetachBuffers(const uint32* ids, uint32 count);

	/* One frame. flags: B_GPU_FLIP_VSYNC (FIFO), B_GPU_FLIP_ASYNC
	   (IMMEDIATE), 0 (MAILBOX: newest buffer at the next vblank),
	   B_GPU_FLIP_VRR. sync: the R-1 amendment's semaphore, or a wait_fd. */
	status_t		Present(uint32 buffer, const gpu_rect* damage,
						uint32 damageCount, const gpu_flip_params* sync,
						uint32 flags);

	/* Readable when events are queued; NextEvent() returns B_WOULD_BLOCK
	   when there are none. */
	int				EventFd() const;
	status_t		NextEvent(gpu_surface_event* event);
};

}
```

That covers what Vulkan needs: FIFO, MAILBOX and IMMEDIATE present modes,
`VK_KHR_present_wait` and `VK_GOOGLE_display_timing` (the PRESENTED
event's time and vblank count), resize (`VK_ERROR_OUT_OF_DATE_KHR` from the
RESIZED event), and a minimized or hidden window that stops presenting
(VISIBILITY). Zink and EGL use the same class. On the Mesa side the surface
becomes a Vulkan extension (`VK_RENGA_view_surface`, name provisional until
agreed with X547) and the layer is removed.

### R-17 Small fixes (P1)

- `eventfd()` in libroot, with `<sys/eventfd.h>` in the default header
  path. It lives in libgnu today, whose headers GCC doesn't search, so the
  accelerant declares it itself. Every event-driven part of the graphics
  stack (the accelerant, the WSI, NVK's sync code) wants it.
- `user_fd_kernel_ioctl()`: make the definition in
  `src/system/kernel/fs/fd.cpp` match the header (C linkage, `ulong op`),
  and tell Quasar the commit, so its two own declarations go in the same
  step (details under "Upstream header bug" below).
- Which Renga image the next test uses, and whether it has
  `<add-ons/graphics/GpuPresent.h>` (`744fa9b4`) and
  `<add-ons/graphics/HardwareCursor.h>` (`aa1cd0da`) installed. Once it
  does, Quasar drops its copies and builds against Renga's headers only.

### R-18 Timeline sync objects (P1)

`linux-drm-syncobj` passes timeline sync objects between a client and the
compositor: the client's GPU signals point N when a frame is rendered, the
compositor waits for it (on the CPU to composite, or in the display engine
to flip), and signals a release point when it is done with the buffer.
Mesa's Wayland WSI, Chromium and Xwayland-style clients drive it through
DRM syncobj file descriptors. `GpuSurface` (R-16) needs the same between an
application and app_server.

Proposal: one vendor-neutral kernel object with DRM syncobj semantics,
provided by Renga, and GPU-backed points provided by each driver.

**Renga side (kernel):** a `syncobj` module with the semantics of DRM
syncobjs, reachable from user space as file descriptors, so the protocol
code can stay as it is on Linux:

- binary and timeline syncobjs; create, destroy, export to and import from
  an fd (`HANDLE_TO_FD`/`FD_TO_HANDLE`), import and export of a single point
  as a `sync_file` fd;
- `TIMELINE_WAIT` (any or all, absolute timeout, `WAIT_FOR_SUBMIT` and
  `WAIT_AVAILABLE`), `QUERY`, `TIMELINE_SIGNAL`, `TRANSFER`, `RESET`;
- `EVENTFD`: an eventfd signalled when a point is reached, which is how a
  compositor waits without a thread per buffer (it is what
  `linux-drm-syncobj` servers use);
- through ioctls on one device, `/dev/syncobj`, with the DRM ioctl layouts
  (`struct drm_syncobj_*`), so libdrm's `drmSyncobj*()` functions can be
  pointed at it.

and a kernel API for drivers to attach a GPU fence to a point:

```c
typedef struct gpu_fence gpu_fence;
typedef struct {
	bool	(*is_signaled)(gpu_fence* fence);
	/* Call syncobj_fence_signaled(fence) once the fence signals; may be
	   called from an interrupt handler. */
	status_t (*enable_signaling)(gpu_fence* fence);
	void	(*release)(gpu_fence* fence);
} gpu_fence_ops;

struct gpu_fence {
	const gpu_fence_ops* ops;
	int32	ref_count;
	/* owned by the syncobj module: */
	void*	_private[4];
};

status_t syncobj_add_point(int32 syncobjHandle, team_id team,
	uint64 point, gpu_fence* fence);
void syncobj_fence_signaled(gpu_fence* fence);
```

The LinuxKPI DRM drivers map their `dma_fence` onto it directly.

**Quasar side:** a GPU fence is a 64-bit semaphore value in GPU memory,
which the GPU writes when the work before it completes (what NVK's RM back
end already uses for every `VkSemaphore`). In the kernel, Quasar registers
such a fence with the semaphore's memory and value, checks it whenever
RM's non-stall interrupt reports a semaphore release, and calls
`syncobj_fence_signaled()`. In Mesa, NVK exports and imports `VkSemaphore`
and `VkFence` as syncobj fds and sync files
(`VK_KHR_external_semaphore_fd`, `VK_KHR_external_fence_fd`), which Mesa's
Wayland WSI and Chromium use. For a flip, the display engine can still wait
on the semaphore memory itself (R-1 amendment); the syncobj is for
everyone else.

The open question to Renga: is this the shape you want for the compositor
and `GpuSurface`, before Quasar starts on its half?

### R-19 Changes to `MultiHead.h` (P1, before app_server uses it)

Renga's provisional `<add-ons/graphics/MultiHead.h>` (version 1) covers
most of R-6. Quasar implements it as written. These changes are needed
before app_server starts calling it, because NVKMS (and display hardware
generally) works this way:

1. **Numbers are outputs, not hardware heads.** The RTX 5070 has four
   connectors (three DisplayPort, one HDMI) and four hardware heads, but
   DisplayPort MST can put more displays behind one connector than there
   are heads, and NVKMS chooses the hardware head for an output when the
   mode is set. Proposed wording: the table's "head" numbers are display
   outputs. A physical connector keeps its number while the GPU is
   present. MST displays get numbers after the connectors, and
   `count_heads()` may change after `event_fd()` fires. At most as many
   outputs as there are hardware heads can be enabled at once; enabling
   one more fails with `B_BUSY`. `GpuPresent.h`'s `head` arguments are
   these output numbers, and the accelerant maps them to hardware heads.
   Quasar implements version 1 this way already; only the comment
   changes.
2. **All outputs in one call.** The display engine validates a whole
   configuration: outputs share display bandwidth and clocks (NVKMS's
   IMP check), so a mode on one output can be impossible only because of
   another output's mode. With one `set_head_mode()` per output, some
   changes cannot be made in any order, for example moving from 4K at
   144 Hz on output A and 1080p on B to the reverse. NVKMS validates and
   applies all heads in one request. Proposed (as in R-6), appended to the
   table:

   ```c
   typedef struct {
   	uint32		head;			// output number
   	uint32		flags;			// B_HEAD_CONFIG_*
   	display_mode mode;			// ignored without B_HEAD_CONFIG_ENABLED
   	uint32		source_head;	// mirroring: scan out this output's
   								// frame buffer (== head: its own)
   	uint32		_reserved[3];
   } multi_head_config;

   enum {
   	B_HEAD_CONFIG_ENABLED	= 0x01,
   	B_HEAD_CONFIG_ALLOW_VRR	= 0x02,	// R-7: NVKMS needs VRR at mode set
   	B_HEAD_CONFIG_TEST_ONLY	= 0x04	// validate, change nothing
   };

   status_t (*set_configuration)(const multi_head_config* configs,
   				uint32 count);
   	// every output not listed is turned off; applied together or not
   	// at all (B_BAD_VALUE leaves everything as it was)
   ```

   `set_head_mode()` can stay as a shorthand for one output.
3. **Mirroring.** `set_head_mode()` has no way to name another output's
   frame buffer, so the header's "two heads scanning out the same frame
   buffer" cannot be requested. `source_head` above covers it.
4. **VRR at mode-set time.** NVKMS enables VRR only when the mode is set,
   so the configuration needs `B_HEAD_CONFIG_ALLOW_VRR` (R-7);
   `B_GPU_FLIP_VRR` then asks for it per flip.
5. **Cursor image.** The table has per-output position and visibility.
   Please state that the image is the classic hooks' (`B_SET_CURSOR_BITMAP`
   and `B_SET_CURSOR_SHAPE`), shared by all outputs, and that
   `move_head_cursor()` takes output-local coordinates. That is how Quasar
   implements it.
6. **Small points.** `max_refresh_mhz` and `min_refresh_mhz` are in
   millihertz, but "mhz" reads as megahertz; `_millihz` would avoid the
   mix-up. Two `_reserved` fields of `multi_head_info` could become
   `max_bpc` and `gamma_size` now, for R-11 and R-15, so version 2 is not
   needed for them.

A separate `event_fd()` from `gpu_present_hooks::event_fd()` is fine;
Quasar serves both from the same NVKMS event stream.

## Upstream header bug: `user_fd_kernel_ioctl()`

Fixed in Renga. `headers/private/kernel/fs/fd.h` declares
`user_fd_kernel_ioctl(int, ulong, void*, size_t)` inside `extern "C"`, but
the kernel defined it in C++ with `uint32 op`, a different, C++-mangled
symbol, so code using the header linked against nothing. Renga made the
definition match the header in `0b53eaf9` (R-17, image
`2026.11.13-devel-vulkan`) and keeps the old C++ symbol as a wrapper.
Quasar dropped its own C++ declarations in `497c213`; `BaseDevice.cpp` and
`KmsDevice.cpp` include `<fs/fd.h>`, and Quasar requires image
`2026.12.14-batch18`, which has the fix. The mismatch is likely still open
in stock Haiku.

## R-25 Uninstall without autoremove, for one call (P3)

`batch/21-renku-pkgkit` (`f924d2b9e4`, not merged when read on 2026-12-18)
adds autoremove. `pkgman uninstall` then also removes the packages that
were installed only as dependencies and that nothing else needs. That is
on unless the system setting `package-autoremove` says
`on_uninstall false`.

Quasar's scripts replace one package with another in two steps, an
uninstall followed by an install:
- `tools/install-package.sh`: uninstall nebula (or an older quasar),
  install the new quasar; if that fails, reinstall the saved nebula;
- `tools/uninstall-package.sh --restore-previous` / `--restore-nebula`:
  uninstall quasar, reinstall the saved package. This is the recovery path
  after a boot that did not reach the desktop ("Disable user add-ons").

With autoremove, the uninstall also removes the libraries only that package
needed. The install then has to fetch them from the repositories again, so
a restore without network fails, where before it worked from the saved
package alone. Changing the user's system-wide setting from a script would
not be right.

- Asked: a way to keep dependencies for one call, such as
  `pkgman uninstall --keep-dependencies`. Alternatively, a documented way to
  replace one package by another (different names, with a `conflicts`) in a
  single transaction, so that nothing is autoremoved in between. Quasar
  would then use whichever exists, when it exists, falling back to today's
  two steps.
- Please also confirm the reading that a package installed from a file
  (`pkgman install --home quasar-….hpkg`) is recorded as explicitly
  installed (`_GetPackageNames` resolves the file's specifier to its name),
  so `pkgman autoremove` never removes the driver itself.
- How much this matters is small: only the packages listed in
  `auto_installed_packages` are removed, and those are only the ones pkgman
  pulled in as dependencies of the uninstalled package. Packages on the
  image, and the ones `tools/renga-setup.sh` installs by name, count as
  explicit. Quasar's own requirements (`haiku`, `lib:libvulkan`,
  `mesa >= 26.3.0`, and the `lib:` names of the libraries its files link,
  `tools/make-package.sh`) are mostly on the image already. The case left is
  a library that the install of quasar or nebula was first to bring in.
- Until then nothing changes for Quasar: with network the scripts work as
  before, and the batch is not merged.

## R-26 `copy_buffer()` targets the driver allocates (P1, before step 3)

Answer to `QUASAR.md` "2026-12-19: GPU item step 1" (`batch/21-gpu-interfaces`,
`1d4445f54c`, not merged when read), which asks for R-26 before step 3 if
a shape is wrong for RM. Read against the 570.133.07 sources and Quasar's
kernel and accelerant.

**The problem.** `copy_buffer()`'s target is a `B_GPU_BUFFER_AREA`
buffer, an area of app_server's team that the GPU writes into. On RM, GPU
access to memory RM did not allocate goes through
`NV01_MEMORY_SYSTEM_OS_DESCRIPTOR`: RM pins the pages
(`os_lock_user_pages()`) for as long as the memory object exists. That is
R-5 (long-term pinning of user pages), still open. Quasar's
`os_lock_user_pages()` answers `NV_ERR_NOT_SUPPORTED`
(`nvidia_gsp/nvidia/os-haiku-misc.cpp`). So with the header as it stands,
Quasar cannot offer `B_GPU_PRESENT_COPY` before R-5. Every window that has
to be composited would then fall back to RengaWsi's CPU copy.

**What works today.** RM allocates system memory the CPU can map. The
copy engine writes it, and Quasar already maps RM memory into areas for
app_server (the frame buffer, through `NV_ESC_RM_MAP_MEMORY` and an
area). A target the driver allocates needs nothing new from Renga's
kernel.

**Asked (add-only, version 2 or 3):**
- a hook such as
  `status_t (*create_copy_target)(uint32 width, uint32 height, color_space format, uint32* _buffer, area_id* _area, uint32* _bytesPerRow)`.
  It returns a buffer id usable as `copy_buffer()`'s target, and an area of
  app_server's team that holds the pixels (linear, the given row pitch).
  It is freed with `release_buffer()`.
- a capability bit for it (for instance `B_GPU_PRESENT_COPY_TARGET`), so a
  driver may offer either way. Importing an area stays for drivers that
  can pin (and for Quasar once R-5 lands).
- the header should say that app_server only reads the area after
  `B_GPU_EVENT_COPY_COMPLETE`, and does not write it.

**Checked and fine for RM, nothing to change:**
- **Sync object points per flip:** NVKMS flips wait on and release GPU
  semaphores, so Quasar resolves `acquire_syncobj` to its own driver fence
  where it can, and otherwise waits on the CPU (`B_BUSY`, other drivers'
  fences, merges) through the existing `wait_fd` path. `release_point`
  becomes a driver fence on NVKMS's release semaphore. The lookup is a
  Quasar kernel ioctl on the modeset device: the accelerant is user code
  and `get_driver_fence_data()` is a module function.
- **`syncobj_driver_data`:** 32 bytes hold Quasar's fence (RM client and
  semaphore surface handles, slot, value). Keeping that memory alive while
  another context waits on it is Quasar's to do (its fence context holds a
  reference per fence).
- **`B_GPU_EVENT_BUFFER_RELEASED` and mailbox:** NVKMS queues flips and has
  no mailbox of its own. Quasar keeps a queued flip in the accelerant until
  the previous one completes, replacing it (`B_GPU_EVENT_DISCARDED`) when
  `B_GPU_FLIP_MAILBOX` asks.
- **`B_GPU_EVENT_DEVICE_LOST`:** sent when NVKMS or RM report the GPU lost
  or reset.
- **`gpu_surface_event::sequence` and `gpu_present_event::sequence`:**
  Quasar's flip events have left `sequence` at 0 since version 1. That is
  Quasar's to fix: it counts vblanks itself. Nothing for Renga.
- **`GpuSurface.h`:** nothing RM-specific. Mesa's Renga platform will try
  `gpu_surface_create()` and fall back to RengaWsi on `B_NOT_SUPPORTED`,
  as the header intends.

## R-27 What Quasar Setup needs from Renga (P1 for M-36)

M-36 (`QUASAR.md`, "Maintainer direction", on `batch/21-gpu-interfaces`)
asks Quasar for Quasar Setup. Several of its steps are to go through
Renga's facilities, and three of those do not exist on `ce/main`. They
were checked in the roadmap (F-28, "Driver choice, made visible") and the
sources of Welcome, Renga Doctor and the restore points. Under M-10,
Quasar does not build around them.

**a. Driver choice for one device (M-36 2b and 2e).**
- Setup must stop Haiku's legacy `nvidia` kernel driver and
  `nvidia.accelerant` (in the `haiku` package) from taking the card,
  without deleting system files. That is "disable through driver choice".
- If verification fails after the restart, it rolls back through driver
  choice's switch-verify-revert.
- The Devices and drivers page lists drivers on `ce/main`, but per-device
  switching, test-and-revert and policies are marked open in F-28.

Asked:
- a way for an installer to record, per PCI device (vendor, device,
  location), which driver binds: Quasar's `nvidia_gsp`, or none of the
  others. A settings file the device manager honours, or a call, is
  enough.
- the switch-verify-revert as a call or command a program can start:
  apply the choice, restart, and revert unless a verifier (Quasar Setup's
  `quasar-setup verify --after-restart`, exit 0) confirms within a time
  limit. Renga picks the mechanism; Quasar provides the verifier and its
  exit codes (below).

**b. A Quasar report in Renga Doctor (M-36 2d).**
- Setup saves a pass/fail report "to Renga Doctor".
- `RengaDoctor.cpp` collects its own areas into an archive; nothing lets a
  driver's package add a report.

Asked: a folder Renga Doctor copies into its archive and summarises in
`overview.txt`, such as
`/boot/home/config/settings/Renga/doctor/<name>.txt`, with a first line
"ok" or "check" for the overview.

**c. A reason on the restore point (M-36 2c, optional).**
- Installing through the package kit already makes a restore point.
  package_daemon writes the note, and the boot menu lists it.
- A label such as "Before installing Quasar 0.x" would let the user pick
  it. Since M-4, the Renga replacement note has a reason line; a way for a
  program to give that reason for the next transaction would be enough.

**What Quasar offers in return:**
- `quasar-setup verify [--after-restart]`, exit 0 all checks passed, 1 a
  check failed (with the report), 2 no supported GPU, 3 Quasar not
  installed. This is for Devices and drivers, first boot and Welcome.
- `quasar-setup install|repair|remove`, with the same codes plus 4 when
  the user or a policy refused.
- Setup also opens from the Graphics preferences, and from Devices and
  drivers as `Quasar Setup --device <PCI location>` ("0000:01:00.0" or
  "01:00.0"). That card is listed first and marked; a location without an
  NVIDIA card says so. A second start while Setup is open passes the
  device to its window (Built 2026-12-19, checked in the build VM with a
  stubbed GPU).

These are proposed: Renga may ask for other codes or an entry point it
prefers.

