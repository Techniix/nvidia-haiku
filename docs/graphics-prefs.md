# Graphics preferences

`preferences/Graphics` in the Quasar package (source `GraphicsPrefs/`), in
the Deskbar's Preferences menu. Built 2026-12-17; its window, the
"driver not loaded" page and saving were checked in the Quasar build VM
(QEMU, no NVIDIA GPU). Nothing has run on the RTX 5070.

## GPU

One box per NVIDIA GPU, refreshed every two seconds, from the RM controls
NVK uses (`GpuInfo.cpp`):

- name, PCI location and device ID;
- video memory in use (`FB_GET_INFO_V2`: total and heap free);
- graphics, memory-bandwidth and video-decoder load: the average of RM's
  newest seven monitoring samples, about the last second
  (`PERF_GET_GPUMON_PERFMON_UTIL_SAMPLES_V2`; averaging host-tested by
  `tests/graphics-prefs`);
- performance state (`PERF_GET_CURRENT_PSTATE`);
- the driver's version (`SYSTEM_GET_BUILD_VERSION_V2`).

A value RM does not answer reads "unknown". Without the driver the page
says so. Temperature, fans and power are not shown: the open driver has no
control for them (on Linux they come from nouveau's hwmon or NVIDIA's
closed NVML). R-13 (batch 20) is Renga's system-wide monitoring
interface; the same controls will feed it.

## Settings

Saved as soon as they change, with Defaults and Revert, as Haiku's other
preferences. The files are driver_settings files; the panel changes only
its own keys and keeps every other line (`SettingsFile.cpp`, host-tested
by `tests/graphics-prefs`).

| Setting | Default | Key and file | Takes effect |
| --- | --- | --- | --- |
| Recover from GPU hangs, after 5 s to 10 min | on, 10 s | `hang_timeout` (0 = off) in `~/config/settings/quasar/nvk` | programs started afterwards (NVK reads it at device creation; `NVK_NVRM_HANG_TIMEOUT` still overrides it) |
| Hardware video decoding (experimental) | off | `video_decode` in `~/config/settings/quasar/nvk` | programs started afterwards (NVK reads it at instance creation; `NVK_EXPERIMENTAL`, when set, overrides it). H.264 through Vulkan Video, used by the Media Kit back end `nvk` (`docs/VIDEO.md`) |
| Image compression (experimental) | off | `image_compression` in `~/config/settings/quasar/nvk` | programs started afterwards (NVK's RM back end reads it when it opens the GPU; `NVK_NVRM_COMPRESSION=0/1` overrides it, `NVK_DEBUG=no_compression` turns it off). Compresses dedicated colour, depth/stencil and storage images in video memory, as NVK on nouveau does; off by default until it has run on the hardware |
| Hardware mouse cursor | on | `hardware_cursor` in `~/config/settings/kernel/drivers/nvidia_gsp` | the next desktop start (the accelerant reads it when it loads) |
| Monitor brightness over DDC/CI (experimental) | off | `ddc_brightness` in `~/config/settings/kernel/drivers/nvidia_gsp` | the next desktop start. The accelerant then offers `B_GET_BRIGHTNESS`/`B_SET_BRIGHTNESS` for the display: VCP code 0x10 over DDC/CI, on the I2C adapter whose EDID is the display's (RM sends DisplayPort over the AUX channel). The Screen preferences show their slider when reading the brightness works. Off by default until it has run on the hardware |
| Detailed driver log (for bug reports) | off | `verbose` in the same file | the next boot (the kernel driver reads it when it loads; the accelerant, which then also logs each hook call, when app_server starts) |

## Not yet

- Per-application hang timeouts (the file has one value for all).
- Display settings (VRR, gamma) belong in Renga's Screen preferences,
  which drive `MultiHead.h` (R-7, R-11).
- A translated catalogue and an icon.
