# Application integration

What applications need to change to use Quasar on Renga. Changes to the
applications are made in their own repositories; this file records what the
driver offers and expects.

## OBS Studio (`Techniix/OBS-Studio_HaikuOS`)

- Open driver bug: adding a Screen Capture source hangs the graphics thread
  on a timeline fence (`docs/event-sync.md`, Open issues). No application
  change is expected for this. The newest candidate is a lost doorbell on
  NVK's upload channel; the Mesa branch (`renga-26.3`) fences the submit and
  recovers a lost doorbell after 3 s with a log line saying so. Not yet run
  on hardware.
- OBS's `renga` branch tracks its driver requests as Q-1 to Q-4 in its
  `docs/haiku/RENGA-REQUESTS.md`: Q-1 the hang, Q-2 shared GPU textures,
  Q-3 a hardware encode back end, Q-4 quiet logging.
- `obs-haiku-gl-probe` on OBS's `renga` branch follows libobs' per-frame
  call order for this case, with `--stall` reporting the stuck GL call and
  switches that remove one part of the load each (`--no-stage`,
  `--no-stream`, `--no-second-display`, `--no-handoff`, `--fences`,
  `--fps 0`). `tools/renga-test.sh run` runs it with `--verbose --stall 5`
  and, when it fails, once per switch and once per driver-side setting.
- Q-4: the `VideoStreamsWsi:` trace and NVK's SM-version notice are now
  printed only with `VIDEOSTREAMSWSI_DEBUG` and `NVK_NVRM_DEBUG`.
- Capture (OBS O-10, Quasar R-2): OBS needs a handle it can import with EGL
  or Vulkan external memory, the damaged region and a timestamp per frame.
- Hardware encoding (Q-3): not possible on NVIDIA for now. NVENC has no
  public programming interface, and no open driver implements it
  (`docs/VIDEO.md`). OBS encodes on the CPU; Quasar can't change that.
  Hardware H.264 decode (for media sources) is coming through Vulkan
  Video.

## Sunshine (`Techniix/Sunshine_HaikuOS`)

- Captures with `BScreen::ReadBitmap()` today. The GPU capture provider on
  its roadmap maps onto request R-2 in `RENGA-REQUESTS.md`.
- Hardware encoding: not possible on NVIDIA for now (no public NVENC
  interface; `docs/VIDEO.md`). Sunshine encodes on the CPU; for streaming
  at 1080p60 that needs a fast preset (x264 `ultrafast`/`superfast`, or
  SVT-AV1 at a high preset number) and a few CPU cores.

## Eglantine (RengaPorts)

- Presents through a headless surface and a `BitmapHook`. On this branch
  that surface comes from the Renga WSI layer instead of VideoStreamsWsi,
  with no change to Eglantine (see "the Renga WSI" below).
- Vulkan extensions: NVK's set as on nouveau, read from the source;
  `VK_EXT_external_memory_host`, on Eglantine's list, waits on R-5.
- Driver settings that help only Eglantine go in its per-application
  profile.

## Media Kit players (MediaPlayer and others): hardware video decoding

No application change. Renga's FFmpeg plug-in asks the
`VideoAcceleration.h` roster for a back end; Quasar's add-on `nvk`
(`docs/VIDEO.md`) answers for H.264 when "Hardware video decoding" is on in
the Graphics preferences, and the plug-in decodes in software otherwise. To
force a choice while testing: `RENGA_VIDEO_ACCELERATION=nvk` or `=off`.
Programs that use FFmpeg directly (not the Media Kit) can use the same
Vulkan Video decode with `-hwaccel vulkan`, under the same switch.

Renga's batch 21 Displays page adds its own "Hardware video decoding"
menu (Automatic, Off, or a back end by name), which libmedia reads from
`~/config/settings/system/video_acceleration`. Automatic uses `nvk` only
while the Graphics preferences' switch is on; until then it decodes in
software.

## Displays, SDL and other programs: brightness and gamma

- **Brightness** (`BScreen::GetBrightness`/`SetBrightness`, so Renga's
  Displays slider and any program using them): with "Monitor brightness
  over DDC/CI (experimental)" on in the Graphics preferences, they set an
  external monitor's own brightness over DDC/CI. This applies to the
  first display only, and only when the monitor answers DDC/CI. Without
  the switch, or for a monitor that does not answer, `GetBrightness`
  fails and Displays hides the slider. No application change.
- **Gamma ramps** (night light, calibration, SDL's
  `SDL_SetWindowGammaRamp` on Haiku): the driver side exists
  (`NvMultiHead::SetGamma`, any ramp size), but there is no public call
  for it until Renga adds one to `MultiHead.h` (R-11, batch 20).
  Applications have nothing to change before then.
- **Vertical retrace** (`BScreen::WaitForRetrace`, which games, emulators
  and `BWindowScreen` programs use to time their drawing; Renga's
  tear-free desktop drawing, M-30): with "Sync drawing to the screen's
  refresh (experimental)" on in the Graphics preferences (from the next
  desktop start), the wait ends at the next vblank of the first display
  (`accelerant/NvRetrace.cpp`, Built 2026-12-18, not run on the RTX 5070).
  Without it, `WaitForRetrace` returns an error at once, as with any driver
  that has no retrace semaphore; programs should then time themselves.
  No application change.

## All Vulkan and Zink applications: GPU hangs

A GPU hang no longer leaves an application waiting forever (Mesa
`54d147ad`, Built 2026-12-17, not run on the RTX 5070). When the
application's channels have work queued and none has made progress for 10
seconds, NVK stops the stalled channels and the application gets
`VK_ERROR_DEVICE_LOST` (through Zink, a lost OpenGL context), as on Linux
with nouveau, whose kernel scheduler times a job out after 10 seconds. The
rest of the desktop is unaffected, and the application can exit normally.

- `NVK_NVRM_HANG_TIMEOUT=<seconds>` changes the limit; `0` turns hang
  detection off (an application with single GPU jobs longer than 10 s, such
  as a long compute dispatch, may need it). The Graphics preferences offer
  it as "Recover from GPU hangs" with a timeout (`hang_timeout` in
  `~/config/settings/quasar/nvk`, read by programs started afterwards); the
  environment variable overrides it (`docs/graphics-prefs.md`).
- The log shows `nvk/nvrm: no GPU progress for ...` and one
  `nvk/nvrm: stopped hung <kind> channel` line per channel.

## All Vulkan applications: SYNC_FD semaphores and fences

`VK_KHR_external_semaphore_fd` and `VK_KHR_external_fence_fd` now offer
`SYNC_FD` handles as well as `OPAQUE_FD` (Mesa `2ee91f1c`, kernel
`ac2be39`; Built 2026-12-17, not run on the RTX 5070). A semaphore or
fence exported as a sync_file is a Renga sync object that signals when the
GPU gets there, and a sync_file from any driver or from
`/dev/syncobj` can be imported for the GPU to wait on. This is what
compositors, video pipelines and Chromium use to pass GPU work between
processes, as on Linux with NVIDIA's stack.

- It needs the kernel driver from `ac2be39` on and Renga's syncobj
  module (images from `2026.12.05-batch17`); without them NVK offers
  `OPAQUE_FD` only, as before.
- `NVK_NVRM_SYNC_FILE=0` turns it off (diagnosis only; nothing for an
  application to set).
- A sync_file still pending 5 s after it was made signals with an error
  (`B_TIMED_OUT`), as nvidia-drm's do, so a hung GPU cannot block a
  compositor for ever.
- `tests/vk-sync-fd.c` checks export, import, fence export and a
  semaphore destroyed right after its export; it runs in
  `tools/renga-test.sh`.

## Wine and Proton (WoW64): placed memory maps

NVK now offers `VK_EXT_map_memory_placed` with `memoryMapPlaced` and
`memoryUnmapReserve`, as on Linux (Mesa `54278800`, kernel 2026-12-17;
Built, not run on the RTX 5070). Wine's WoW64 uses it to map GPU memory
at addresses below 4 GiB that 32-bit programs can use; without it those
programs' Vulkan (and DXVK/vkd3d-proton) mappings fail or fall back.

- It needs the kernel driver and NVK from the same Quasar build: with an
  older kernel driver a placed map fails (`VK_ERROR_MEMORY_MAP_FAILED`)
  instead of landing somewhere else.
- Range placement (`memoryMapRangePlaced`) is not offered, as on nouveau.
- `tests/vk-map-placed.c` checks every host-visible memory type; it runs
  in `tools/renga-test.sh`.

## Vulkan programs with Wayland windows

Programs that make a Vulkan surface from a Wayland window
(`VK_KHR_wayland_surface`), such as Linux programs under Renga's
compositor, can now create swapchains on NVK (Mesa `e3ddc32d`, Built
2026-12-17, not run on the RTX 5070). Before it, swapchain creation on NVK
reached an unreachable branch in Mesa and crashed.

- Frames go to the compositor through shared memory (wl_shm): the GPU
  renders, the frame is copied into memory the compositor reads, and
  `vkQueuePresentKHR` waits for the copy. It costs a copy per frame and
  some latency; zero-copy presentation and explicit sync
  (`wp_linux_drm_syncobj_v1`) come with render nodes (batch 20).
- Nothing changes for applications, and there is no setting: the other
  path does not exist in this build.
- `tests/vk-wayland-present.c` opens a window, presents 300 frames,
  recreates the swapchain and presents 150 more; it runs in
  `tools/renga-test.sh`.

## Linux programs under Renguin: the GPU's render node

Linux programs find the NVIDIA GPU as on Linux: Quasar publishes
`/dev/dri/renderD128` (one per GPU, from 128), and Renguin lists it in
`/sys/class/drm` with its PCI device (Renga's GPU step 2, PR #227). Built
2026-12-19 (`c184329`), not run on the RTX 5070.

- libdrm's `drmGetDevices2()` and `drmGetVersion()` find it as
  `nvidia-drm` ("NVIDIA DRM driver"), as NVIDIA's Linux driver names its
  node. Mesa's loader has no driver by that name, so Linux OpenGL falls
  back to Zink on Vulkan.
- DRM sync objects work on it, including timelines.
- Rendering on the GPU from a Linux program does not work yet:
  - It needs a Vulkan driver in the Linux root that speaks RM, such as
    Quasar's NVK built for Linux.
  - It needs Renguin to map GPU memory with `mmap()` on the device (R-28).
  - Until both exist, Linux programs render in software.
  - Programs in confined sandboxes reach the node only while the Renguin
    Manager's GPU switch (`sandbox_dri`) is on.
- No setting in Quasar: the node is there whenever the driver runs.

## All Vulkan and Zink applications: the Renga WSI

On this branch presentation goes through NVK's swapchains with the RengaWsi
surface layer instead of VideoStreamsWsi (`docs/RENGA-WSI.md`). Applications
need no change: `vkCreateHeadlessSurfaceEXT` plus a cast to
`VKLayerSurfaceBase` and `SetBitmapHook()` work as before. Differences an
application may notice:

- only `VK_FORMAT_B8G8R8A8_UNORM` and `_SRGB` are offered on such surfaces;
- `currentExtent` is the window's size from the hook;
- `RENGA_WSI_DEBUG=1` prints surface and swapchain creation.
- `QUASAR_FRAMETIMES=1` prints a frame-time summary every 600 presents
  (`docs/RENGA-WSI.md`, "Measuring it"); diagnosis only, off by default.
