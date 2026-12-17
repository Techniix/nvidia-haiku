# Hardware video on Renga

What the RTX 5070's video engines can be used for with Quasar, what is
missing, and the plan for Renga's Media Kit.

## Summary

| | State | Notes |
| --- | --- | --- |
| H.264 decode through Vulkan Video (NVK) | Written, not built or run | Mesa 26.3's NVK, experimental: `NVK_EXPERIMENTAL=video` |
| H.265, AV1, VP9 decode | Not available | Not in NVK yet; upstream reports its H.265 work wedging GSP |
| Encode (NVENC) | Not possible for now | No public programming interface; see below |
| Renga Media Kit back end (`VideoAcceleration.h`) | Built 2026-12-17; loaded in QEMU (no device there) | `VideoAccel/`, the add-on `nvk.so`: Vulkan Video through FFmpeg; see below |

## Decode

NVK gained Vulkan Video decode in Mesa 26.3 (H.264 only, behind
`NVK_EXPERIMENTAL=video`, Turing and later). The decoding itself is NVK's
shared code (`src/nouveau/vulkan/rust/video`). What the kernel-mode back end
provides is a channel on the video decoder engine and the decoder class.
Quasar's Mesa branch `renga-26.3` adds that to the RM back end:

- `cls_vdec` is the newest NVDEC class RM lists (`NVCFB0_VIDEO_DECODER` on
  the RTX 5070), and `has_video` follows from it.
- A video decode queue gets its own channel on `NV2080_ENGINE_TYPE_NVDEC0`,
  with the decoder object allocated on it. Submission and synchronisation
  work as on the graphics channel.

To try it, turn on "Hardware video decoding (experimental)" in the
Graphics preferences (`video_decode` in `~/config/settings/quasar/nvk`,
read by NVK at instance creation, Mesa `6ada7a9c`), or run the application
with `NVK_EXPERIMENTAL=video`, which overrides the setting. NVK then
reports a video decode queue family and `VK_KHR_video_decode_queue`,
`VK_KHR_video_decode_h264`. FFmpeg's Vulkan hwaccel can use it:

```sh
NVK_EXPERIMENTAL=video ffmpeg -init_hw_device vulkan=gpu -filter_hw_device gpu \
    -hwaccel vulkan -hwaccel_output_format vulkan -i clip.mp4 \
    -vf hwdownload,format=nv12 -f null -
```

`tools/renga-test.sh run --video` does that with a generated clip and
checks every frame against FFmpeg's software decoder. It runs last, after
the rest of the report is packed, because a fault in the decoder can hang
the GPU.

Open on the hardware:

- NVK binds the decoder with `SET_OBJECT` and the Turing class (`NVC5B0`)
  on every GPU, as on nouveau. Whether RM's decoder channel on Blackwell
  accepts that is not known yet.
- Decoding needs `-Dvideo-codecs` to include `h264dec`; `Build.sh` passes
  `all_free,h264dec`. H.264 is a patent-encumbered format, which is why
  Mesa leaves it out by default.

## Encode

There is no way to use NVENC from an open driver at the moment. NVIDIA
publishes the encoder's class IDs, but not its command interface or picture
parameter layouts. Nouveau and NVK have never implemented it, and NVIDIA's
encoding library is a closed Linux binary that does not run on Haiku.

So OBS Studio and Sunshine encode on the CPU for now (x264, SVT-AV1 or
OpenH264, whichever their Renga builds include). Capture and colour
conversion can still run on the GPU.

If NVIDIA publishes the NVENC interface, as it did for NVDEC's
(`nvdec_drv.h`, used by NVK), the same RM channel work as for decode would
apply.

## Media Kit back end

Renga's `VideoAcceleration.h` (Media Kit phase 5) loads video back ends as
add-ons from `add-ons/media/video_accelerators`. Its decoder takes whole
compressed packets, and NVIDIA's hardware wants parsed parameters (slice
headers, SPS/PPS), so a back end needs a bitstream parser.

Quasar's back end, `nvk` (`VideoAccel/NvkVideoAccelerator.cpp`, the add-on
`nvk.so`), uses FFmpeg for both: libavcodec's decoders with the Vulkan
hwaccel parse the packets and decode on NVK's video queue, as with NVK on
Linux.

- It opens FFmpeg's Vulkan device on the NVIDIA GPU and offers a codec
  only if NVK enabled its decode extension there. Today that is H.264
  (constrained baseline, main, high; up to 4096x4096, NV12), and only with
  "Hardware video decoding" on. H.265 main and main 10 (P010) appear by
  themselves when NVK adds `VK_KHR_video_decode_h265`. Without any, the
  add-on reports no device and the FFmpeg plug-in decodes in software.
- Each picture is copied from the GPU into memory as NV12 or P010, which
  is what `VideoAccelSurface` hands out (`area` -1). Zero-copy display of
  the Vulkan images waits on Renga's GPU stage (R-1 buffers, R-12 overlay,
  F-47).
- No encoder: NVK has no Vulkan Video encode (see Encode).
- `Build.sh` builds it when Renga's `ffmpeg6_devel` (FFmpeg 6.1 with
  `--enable-vulkan`) is installed; the package then requires its
  libraries. Without it the build skips the back end with a message.
- Licences: the add-on is Quasar's own code (MIT). It links Renga's
  FFmpeg 6.1 libraries dynamically (LGPL 2.1 or later as Renga builds them;
  user space, not the kernel). Nothing from FFmpeg is copied into the tree.

Which back end the Media Kit uses is Renga's setting
(`~/config/settings/system/video_acceleration`, or
`RENGA_VIDEO_ACCELERATION=nvk`); by default hardware back ends are tried
first.

Checks: built in the build VM; `tests/video-accel/probe.cpp` loads the
add-on as libmedia's roster does. In QEMU it refuses a wrong interface
version and finds no device (exit 3), as expected without an NVIDIA GPU.
Decoding through it needs the RTX 5070.
