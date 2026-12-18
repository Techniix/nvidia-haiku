# Graphics preferences

`preferences/Graphics` in the Quasar package (source `GraphicsPrefs/`), in
the Deskbar's Preferences menu. Built 2026-12-17; its window, the
"driver not loaded" pages and saving were checked in the Quasar build VM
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
- the PCI Express link, now and at most ("1.0 x16 now, at most 5.0 x16";
  `BUS_GET_INFO_V2`: the GPU's link status, and the lower of the GPU's and
  the port above's capabilities; decoding host-tested). GPUs slow the link
  down when idle, so a lower generation "now" is normal then; fewer lanes
  than at most usually means a narrower slot;
- the driver's version (`SYSTEM_GET_BUILD_VERSION_V2`).

A value RM does not answer reads "unknown". Without the driver the page
says so. Temperature, fans and power are not shown: the open driver has no
control for them (on Linux they come from nouveau's hwmon or NVIDIA's
closed NVML). R-13 (batch 20) is Renga's system-wide monitoring
interface; the same controls will feed it.

## Displays

One box per connected display, from NVKMS (`DisplayInfo.cpp`), as the
accelerant sees them: static displays and DisplayPort MST ones. The page
opens its own NVKMS device, reads, and frees it; it never takes the
display or sets a mode.

- name, as NVKMS gives it: the EDID's monitor name and the connector,
  "DELL U2723QE (DP-1)", with the MST address for MST displays;
- "Built-in panel" for a laptop's own;
- size in centimetres, from the EDID;
- colour depth: the bits per colour the display is driven with now
  (`NV_KMS_DPY_ATTRIBUTE_CURRENT_COLOR_BPC`; "not in use" while it is
  off) and the most it takes over RGB;
- HDR: whether the display's EDID announces it (NVKMS's `supportsHDR`).
  Nothing turns HDR on yet (R-15);
- variable refresh rate: G-SYNC, Adaptive-Sync, or Adaptive-Sync not
  validated by NVIDIA (used only when allowed), or no.

Read when the tab is chosen and with Refresh, not on a timer: every query
makes NVKMS probe the displays again (EDID over I2C or the DisplayPort AUX
channel). The reading runs on a thread of its own, so the window keeps
responding while several monitors are probed; the page says "Reading the
displays…" meanwhile, and a Refresh during a read queues one more. The queries are host-tested against a fake NVKMS
(`tests/graphics-prefs`, also natively in the build VM); in QEMU the page
shows "The NVIDIA driver is not loaded." On the next hardware run it
should list each connected monitor with its real depth and capabilities;
`renga-test.sh` records the same in its report (`display-report` step,
`tests/display-report`, the same `DisplayInfo.cpp`).

## Settings

Saved as soon as they change, with Defaults and Revert, as Haiku's other
preferences. The files are driver_settings files; the panel changes only
its own keys and keeps every other line (`SettingsFile.cpp`, host-tested
by `tests/graphics-prefs`).

| Setting | Default | Key and file | Takes effect |
| --- | --- | --- | --- |
| Recover from GPU hangs, after 5 s to 10 min | on, 10 s | `hang_timeout` (0 = off) in `~/config/settings/quasar/nvk` | programs started afterwards (NVK reads it at device creation; `NVK_NVRM_HANG_TIMEOUT` still overrides it) |
| Programs with their own time limit (a list: Add program…, Remove, Time limit, including "No time limit") | none | `application "<executable name>" { hang_timeout N }` blocks in `~/config/settings/quasar/nvk`; NVK matches the running program's executable name, case-sensitively, and the block wins over the setting above (Mesa `e238e5db`) | programs started afterwards |
| Hardware video decoding (experimental) | off | `video_decode` in `~/config/settings/quasar/nvk` | programs started afterwards (NVK reads it at instance creation; `NVK_EXPERIMENTAL`, when set, overrides it). H.264 through Vulkan Video, used by the Media Kit back end `nvk` (`docs/VIDEO.md`) |
| Image compression (experimental) | off | `image_compression` in `~/config/settings/quasar/nvk` | programs started afterwards (NVK's RM back end reads it when it opens the GPU; `NVK_NVRM_COMPRESSION=0/1` overrides it, `NVK_DEBUG=no_compression` turns it off). Compresses dedicated colour, depth/stencil and storage images in video memory, as NVK on nouveau does; off by default until it has run on the hardware |
| Hardware mouse cursor | on | `hardware_cursor` in `~/config/settings/kernel/drivers/nvidia_gsp` | the next desktop start (the accelerant reads it when it loads) |
| Monitor brightness over DDC/CI (experimental) | off | `ddc_brightness` in `~/config/settings/kernel/drivers/nvidia_gsp` | the next desktop start. The accelerant then offers `B_GET_BRIGHTNESS`/`B_SET_BRIGHTNESS` for the display: VCP code 0x10 over DDC/CI, on the I2C adapter whose EDID is the display's (RM sends DisplayPort over the AUX channel). The Screen preferences show their slider when reading the brightness works. Off by default until it has run on the hardware |
| Sync drawing to the screen's refresh (experimental) | off | `vertical_retrace` in `~/config/settings/kernel/drivers/nvidia_gsp` | the next desktop start. The accelerant then offers `B_ACCELERANT_RETRACE_SEMAPHORE`, released at each vblank of the classic display's head for the threads waiting on it (`accelerant/NvRetrace.cpp`). Renga's tear-free drawing (M-30) copies each finished frame right after it, ahead of the scanout; without it, it paces by a timer. Off by default until it has run on the hardware |
| Detailed driver log (for bug reports) | off | `verbose` in the same file | the next boot (the kernel driver reads it when it loads; the accelerant, which then also logs each hook call, when app_server starts) |

## Not yet

- Display settings (VRR, gamma) belong in Renga's Displays page (the
  Control Panel's, which replaced the Screen preferences in batch 21),
  which drives `MultiHead.h` (R-7, R-11).
- Translations: the strings are ready (below), no language yet.

## Large fonts

Each page scrolls when it is taller than the screen allows
(`PageScroller`), and the notes under the settings wrap when their line
would take more than 60% of the screen's width. Checked 2026-12-18 in the
build VM with Renga's layout audit (`liblayout_audit.so` from
`3rdparty/ce/tests/largefont`, built there for the check, not kept):
nothing clipped and the window within the screen at the 12-point default
(592x681 on 1280x800 and 1024x768) and at a 20-point system font on
1024x768 (687x654, the Settings page scrolling). Before, the window was
1039x1052 at 20 points, taller than the screen.

The notes take the panel text colour again when the palette changes
(`B_COLORS_UPDATED`): checked the same day in the build VM by switching to
a dark palette with the window open (light text on the dark panel), then
back.

## Icon

A graphics card from the front (bracket, shroud with a fan, contacts), with
no vendor marks: a vector icon in `GraphicsPrefs.rdef`, generated by
`tools/make-graphics-icon.py`, which describes the shapes and encodes them
in Haiku's icon format. Change the shapes there and run it again.

## Translations

Every string the window shows goes through Haiku's catalogs, context
"Graphics", signature `x-vnd.Quasar-GraphicsPrefs` (set in
`GraphicsPrefs.rdef`, which the build adds to the executable; Haiku finds
an application's catalogs by it). The English keys are in
`GraphicsPrefs/locales/en.catkeys`; `tools/update-catkeys.sh`, run on
Haiku after `Build.sh`, regenerates them when strings change. The query
code (`GpuInfo`, `DisplayInfo`) is also built into the host tests and
`display-report`, which print English: it only marks its strings
(`GP_MARK`), and the window translates them when it shows them.

To add a language: copy `en.catkeys` to `<language>.catkeys` (for example
`de.catkeys`), set the language in its first line, translate the last
column, and add the language to `catalog_languages` in
`GraphicsPrefs/meson_options.txt`. The build compiles it with
`linkcatkeys` into `data/locale/catalogs/x-vnd.Quasar-GraphicsPrefs/`, and
`tools/make-package.sh` packages it.
