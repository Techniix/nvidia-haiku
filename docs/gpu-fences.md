# GPU fences for Renga's sync objects (R-18, Quasar's half)

State: **Designed 2026-12-17.** Kernel half (steps 1 and 2) **Built**
2026-12-17 in the build VM, not run: `nvidia_gsp/nvidia-modeset/Fences.cpp`,
ABI in `nvrm_sdk/nvkms-haiku.h`, queue logic host-tested
(`tests/fence-queue/run.sh`). NVK's half (step 3) not started. Checklist
item 6 (`RENGA-STATUS.md`).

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
`dma_fence`. The ops are `NV_HAIKU_KMS_*` in `nvrm_sdk/nvkms-haiku.h`, with
their structures:

| Op | In | Out | Does |
| --- | --- | --- | --- |
| `GET_FENCE_CAPS` | RM GPU ID | supported, slot stride, max-submitted offset | allocates the GPU's KAPI device on first use (`nvidia-drm`'s `supports_semsurf`) |
| `FENCE_CTX_CREATE` | GPU ID, semaphore surface (NVKMS import params), index | context handle | `importSemaphoreSurface()`; one context per semaphore NVK shares |
| `FENCE_CTX_DESTROY` | context | | unregisters the callback, frees the surface, then signals what the GPU finished with `B_OK` and the rest with `B_CANCELED` |
| `FENCE_ATTACH` | context, wait value, syncobj handle, point, timeout | | creates a `syncobj_fence`, `replace_fence()` on this descriptor's `syncobj_file` (point 0: binary) |
| `FENCE_CREATE` | context, wait value, timeout | sync_file fd | the same fence, returned by `create_sync_file()` (close on exec) |
| `FENCE_WAIT` | context, sync_file fd or syncobj handle + point, pre-wait and post-wait values | | when the fence signals, KAPI sets the slot to the post-wait value once it reaches the pre-wait one, so the GPU can wait on it (import) |

- **Sync objects live on the modeset descriptor.** It answers
  `DRM_IOCTL_SYNCOBJ_*` with a `syncobj_file` of its own, like the RM
  descriptors, and `FENCE_ATTACH`/`FENCE_WAIT` name handles in that table.
  NVK uses its modeset descriptor as the DRM descriptor for sync objects, as
  NVIDIA's user space uses the `nvidia-drm` node on Linux.
- **KAPI devices:** one per GPU, made on the first op naming the GPU, freed
  at driver unload before NVKMS is. KAPI clients work since `c5011be`
  (`KapiGlue.cpp`).
- **Signalling:** each context has a kernel thread (as `nvidia-drm` has a
  work thread per context), the only code that calls KAPI and signals
  fences. It keeps one `registerSemaphoreSurfaceCallback()` registered, for
  the lowest pending value; KAPI's callback (interrupt path) only releases
  the thread's semaphore. Pending fences are kept sorted by value
  (`FenceQueue.h`). Because one thread registers, `nvidia-drm`'s races
  between concurrent registrations do not arise.
- **Timeouts:** as `nvidia-drm`, every fence times out with `B_TIMED_OUT`
  after its timeout, at most and by default (0) 5 s, so a hung channel
  cannot leave a compositor waiting for ever. Unlike `nvidia-drm`, a fence
  behind a pending one with a lower value still times out on time. With
  NVK's hang recovery (Mesa `54d147ad`) the channel is stopped as well.
- **Post-wait:** an `add_fence_callback()` on the imported fence; the
  callback (module lock held, must not block) moves the wait to the
  thread's list, and the thread registers KAPI's value update.
- **Teardown:** closing the descriptor destroys its contexts; pending
  fences signal with `B_CANCELED`.
- **Bounds:** the slot and its max-submitted word are checked to lie inside
  the mapping KAPI made (its kernel area), not against the size user space
  claimed, which it could change between KAPI's read and ours.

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

### NVK details for step 3 (read 2026-12-17)

- NVK's RM back end already uses `NV_SEMAPHORE_SURFACE` for its bind
  context (`nvkmd_nvrm_ctx.c`, `nvRmSemSurf.c`): a 4 KiB surface,
  `nvRmSemSurfBindChannel()` with `NV2080_NOTIFIERS_FIFO_EVENT_MTHD`, and a
  `NON_STALL_INTERRUPT` after each release. The shareable syncs follow the
  same pattern.
- RM (`src/kernel/gpu/mem_mgr/sem_surf.c`) checks a surface's waiters from
  a subdevice-wide non-stall event for the bound notify index, so a release
  plus non-stall interrupt from any channel of the GPU, in this process or
  another, reaches the kernel's callback once one channel is bound. To be
  confirmed on the hardware run.
- Layout: a shareable sync's page starts with `nvrm_sync_data` (payload,
  `submit_seq`, `wait_seq`, `reset_mark`; 32 bytes). RM owns the words of a
  slot at `maxSubmittedSemaphoreValueOffset` and
  `monitoredFenceThresholdOffset`, which may fall inside those 32 bytes, so
  the fence slot is the first slot past the header (index
  `ceil(32 / layout.size)`). Each signal of a shareable sync then releases
  its value into that slot as well as into the payload. Reading the layout
  on GB205 at the hardware run settles whether one release could serve.
- An importer of an `OPAQUE_FD` sync gets the page, not the RM surface
  object; it makes its own `NV_SEMAPHORE_SURFACE` over the imported memory
  (`hSemaphoreMem` = the imported handle) before using the fence ops.

### What it gives

Mesa's Wayland WSI explicit sync with Renga's compositor, Chromium's and
Xwayland's syncobj use under Renguin once render nodes exist (batch 20),
and `GpuSurface` (R-16) acquire and release fences: the same interfaces as
NVK on nouveau on Linux.

## Order of work

1. Kernel: fence contexts and `FENCE_ATTACH`/`FENCE_CREATE` with timeouts;
   a host test of the queue logic, built in the VM. **Built 2026-12-17.**
2. Kernel: `FENCE_WAIT` (import). **Built 2026-12-17**, with step 1.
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
