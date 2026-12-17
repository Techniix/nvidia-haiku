# GPU fences for Renga's sync objects (R-18, Quasar's half)

State: **Designed 2026-12-17**, not yet written. Checklist item 6
(`RENGA-STATUS.md`).

## What exists

- **Renga** (`generic/syncobj/v1`, `<drivers/syncobj_module.h>`, since image
  `2026.11.20-batch4`): DRM sync objects and sync_file descriptors, with a
  driver API: `create_fence()`, `signal_fence()`, `find_fence()`,
  `replace_fence()`, `add_fence_callback()`, `get_sync_file_fence()`,
  `create_sync_file()`. Fences are signalled from thread context only.
- **Quasar kernel driver:** every Quasar descriptor forwards
  `DRM_IOCTL_SYNCOBJ_*` to the module, one `syncobj_file` per descriptor
  (Built). Nothing creates a GPU-backed fence yet.
- **NVK's RM back end:** every `VkSemaphore`/`VkFence` is a 64-bit
  semaphore value in GPU-visible memory, released by the GPU
  (`nvkmd_nvrm_sync.c`); semaphore surfaces (`nvRmSemSurf.c`) exist.
  External semaphores and fences are shared only as RM export objects
  between NVK processes, not as syncobj or sync_file descriptors.
- **NVIDIA's open stack on Linux** does this in `nvidia-drm`
  (`kernel-open/nvidia-drm/nvidia-drm-fence.c`, MIT): semaphore-surface
  fence contexts, with NVKMS-KAPI's `importSemaphoreSurface()`,
  `registerSemaphoreSurfaceCallback()`,
  `unregisterSemaphoreSurfaceCallback()` and `freeSemaphoreSurface()`.
  Those KAPI functions are already compiled into Quasar's NVKMS
  (`src/nvidia-modeset/kapi`, in `nv-modeset-kernel.o`).

NVK on RM submits from user space, so unlike a DRM driver the kernel never
sees a submission and cannot attach fences in a submit ioctl. As in
`nvidia-drm`, user space tells the kernel which semaphore value completes a
point, and the kernel watches it.

## Design

### Kernel (`nvidia_gsp_modeset`, Quasar ioctls on the NVKMS descriptor)

Mirrors `nvidia-drm`'s semsurf ioctls, with Renga's module instead of
`dma_fence`:

| Ioctl | In | Out | Does |
| --- | --- | --- | --- |
| `FENCE_CTX_CREATE` | semaphore surface (NVKMS import params), index | context handle | `importSemaphoreSurface()`; one context per semaphore NVK shares |
| `FENCE_CTX_DESTROY` | context | | unregisters callbacks, signals pending fences with `B_CANCELED`, `freeSemaphoreSurface()` |
| `FENCE_ATTACH` | context, wait value, syncobj handle, point, timeout | | creates a `syncobj_fence`, `replace_fence()` on this descriptor's `syncobj_file` (point 0: binary) |
| `FENCE_CREATE` | context, wait value, timeout | sync_file fd | the same fence, returned by `create_sync_file()` |
| `FENCE_WAIT` | context, sync_file fd or syncobj handle + point, pre-wait and post-wait values | | when the fence signals, the semaphore is set to the post-wait value, so the GPU can wait on it (import) |

- Signalling: `registerSemaphoreSurfaceCallback(value)` calls back when the
  semaphore reaches the value. The callback runs in NVKMS's interrupt path,
  so it queues the fence on the driver's existing work queue
  (`WorkQueue.cpp`); the worker calls `signal_fence(fence, B_OK)`, which is
  Renga's thread-context rule.
- Timeouts: as `nvidia-drm`, a fence still pending after its timeout
  (default 5 s, 0 = none) signals with `B_TIMED_OUT`, so a hung channel
  cannot leave a compositor waiting for ever. With NVK's hang recovery
  (Mesa `54d147ad`) the channel is stopped as well.
- Post-wait: an `add_fence_callback()` on the imported fence; the callback
  (module lock held, must not block) queues a work item that writes the
  value through KAPI.
- Teardown: closing the descriptor destroys its contexts; pending fences
  signal with `B_CANCELED`.

### NVK (RM back end and `nvk_device`, Mesa `renga-26.3`)

- Shareable syncs already get dedicated memory; that memory becomes a
  semaphore surface, with one fence context per sync (created on first
  export or import).
- `VK_KHR_external_semaphore_fd` and `VK_KHR_external_fence_fd`, handle
  types `SYNC_FD` and `OPAQUE_FD`:
  - export SYNC_FD: `FENCE_CREATE` at the value of the last submitted
    signal;
  - export OPAQUE_FD (a syncobj): a syncobj created on the descriptor, the
    sync's signals attached with `FENCE_ATTACH` at submit time, then
    `DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD`;
  - import SYNC_FD / OPAQUE_FD: `FENCE_WAIT` into the sync's own
    semaphore, so queue waits stay on the GPU.
- Timeline semaphores exported as syncobjs follow the same path per point;
  `wp_linux_drm_syncobj_v1` (Mesa's Wayland WSI explicit sync) uses
  exactly these.

### What it gives

Mesa's Wayland WSI explicit sync with Renga's compositor, Chromium's and
Xwayland's syncobj use under Renguin once render nodes exist (batch 20),
and `GpuSurface` (R-16) acquire and release fences: the same interfaces as
NVK on nouveau on Linux.

## Order of work

1. Kernel: fence contexts and `FENCE_ATTACH`/`FENCE_CREATE` with timeouts;
   a host test of the context logic against fakes (like
   `nvkmd_nvrm_retire.h`), built in the VM.
2. Kernel: `FENCE_WAIT` (import).
3. NVK: the semaphore-surface backing for shareable syncs, then the two
   extensions; `tests/` gets a two-process export/import test for the
   hardware run.
4. `RENGA-REQUESTS.md`: tell Renga the render node path and `dev_t` when
   batch 20's node exists (`main_device` in the compositor).

## Open questions (answered by reading, not by asking)

- Whether NVKMS's semaphore-surface callbacks fire on GB205 under GSP as on
  Linux: the same KAPI code, so expected; the hardware run confirms it.
- The import params format for `importSemaphoreSurface()` (an RM client
  and object handle pair, as `nvidia-drm` passes from user space).
