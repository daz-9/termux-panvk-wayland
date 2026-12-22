# Valhall JM (`jm-v9`) `SYNC_FD` Export Notes

Branch: `feat/jm-v9-sync-fd`  
Target device: Samsung Galaxy Tab S9 FE+ (`SM-X610`, Exynos 1380 / `Mali-G68 MC5`, `PAN_ARCH == 9`, Android 16, kernel `5.15.189-android13-3-33478785`, `mali_kbase` `11.35`).

## 1. Problem

In `zenithblue-oss/panvk-kbase-android` (`panvk-kbase-v26.3.1`), `patches/csf-v11/075-export-kbase-sync-file-fences-through-a-kcpu-queue.patch` added `sync_file` export via CSF KCPU queues (`BASE_KCPU_COMMAND_TYPE_FENCE_SIGNAL`), which do not exist on Valhall JM (`pan_arch < 10`). As a result, `panvk_physical_device.c` explicitly disabled it:

```c
if (pan_arch(device->kmod.dev->props.gpu_id) < 10)
   device->drm_syncobj_type.export_sync_file = NULL;
```

Consequently, `wlroots` logs at startup:

```text
[DEBUG] [wlr] [render/vulkan/vulkan.c:536] VkSemaphore is not exportable to a sync_file
[DEBUG] [wlr] [render/vulkan/vulkan.c:539] VkSemaphore is not importable from a sync_file
[DEBUG] [wlr] [render/vulkan/vulkan.c:544] DMA-BUF sync_file import/export not supported
[INFO]  [wlr] [render/vulkan/vulkan.c:554] Implicit sync interop not supported, falling back to blocking
```

This collapses compositor pipelining into CPU-blocking `vkWaitSemaphores` / `read()` waits (~68% of one big core in `strace`, ~2.2 ms per kbase completion read). Additionally, `exynos-drmdpu` reports `DRM_CAP_SYNCOBJ=0` while supporting `IN_FENCE_FD` on all 8 planes, so `SYNC_FD` is required for client↔compositor sync, compositor→SurfaceFlinger hardware fences, and direct KMS alike.

## 2. Upstream / Fork Context

- **`zenithblue-oss/panvk-kbase-android`**:
  - `csf-v11/075`: KCPU queue `sync_file` export (CSF only).
  - `jm-v9/001`: JM job atom submission (`kbase_kmod_job_submit_dep`, `kbase_probe_atom_stride`, `atoms[]`).
  - `jm-v9/002`: Records pending JM atom numbers in `ks->targets[]` via `panvk_kbase_sync_set_pending(..., NULL)`.
  - **[PR #66](https://github.com/zenithblue-oss/panvk-kbase-android/pull/66)** (`panvk/kbase: close imported sync files on payload retirement`): Pulled into `patches/panvk/0002-kbase-close-imported-sync-files.patch` (`F_DUPFD_CLOEXEC` + prevents `anon_inode:sync_file` FD leaks). Related fix in `The412Banner/droiddeck-nonadreno-drivers` (`patches/panvk_kbase_sync_file_fd_leak.py`).
  - **[PR #68](https://github.com/zenithblue-oss/panvk-kbase-android/pull/68)** (`Anbernic RG Cube / Mali-G57 v9 JM`): Confirmed JM still lacks `sync_file` export upstream (*"present waits on the CPU and returns no fence"*). Also carries useful optional `v9 JM` perf fixes (skipping per-submit external DMA-BUF cache clean via `PANVK_KBASE_IMPORT_SYNC_EXTERNAL=1`, uncached ION via `PANVK_KBASE_ION_UNCACHED`).
  - **[Issue #48](https://github.com/zenithblue-oss/panvk-kbase-android/issues/48)**: `Termux:X11` DRI3 raw mode flicker from missing GPU→server sync (Pixel 8a / v11).
  - **[Issue #71](https://github.com/zenithblue-oss/panvk-kbase-android/issues/71)** & **[Issue #32](https://github.com/zenithblue-oss/panvk-kbase-android/issues/32)**: `v9 JM` / Mali-G57 memory usage and leak reports.
  - `PANVK_KBASE_GPU_SEMAPHORE_WAITS`: CSF-only optimization.
- **`Noysz/panvk-g99-jm` (FourFectVK)**: Async JM v9 submission using `kbase pre_dep`.
- **Upstream Mesa (`gitlab.freedesktop.org/mesa/mesa`)**: No `mali_kbase` `sync_file` / `SYNC_FD` MRs (DRM `panfrost`/`panthor` only).
- **Android vendor `libEGL.so`**: Already exposes `EGL_ANDROID_native_fence_sync` on the exact same `/dev/mali0` kbase driver.

## 3. On-Device Verification (Unprivileged Termux)

### A. Vendor EGL `strace` (`eglDupNativeFenceFDANDROID` + `eglWaitSyncKHR`)
- Export returned a real kernel `sync_file` FD:
  ```text
  fd 14 -> anon_inode:sync_file
  sync_file name='mali-mali.timeline11135450-1' status=1 num_fences=1
    fence[0]: obj='mali.timeline' drv='mali' status=1
  ```
- Import used `KBASE_IOCTL_FENCE_VALIDATE` (`_IOW(0x80, 0x19, 0x04) = 0`) + `KBASE_IOCTL_JOB_SUBMIT` (`_IOW(0x80, 0x02, 0x10)`).
- Stream creation used `KBASE_IOCTL_STREAM_CREATE` (`_IOW(0x80, 0x18, 0x20)`).

### B. Direct `/dev/mali0` Soft-Fence Probe
- Kernel reported **`kbase version: 11.35`**, **`atom_stride = 56` bytes** (`stride=64` silently ignored the soft job without filling `fence.fd`).
- With `stride=56`:
  ```text
  kbase 11.35, stream_fd=4
  submit56 r=0 trig2.fd=5
  ev56 n=24 atom=2 code=0x1
    [scan56] fd=5 sync_file name='mali-mali.timeline11143201-1' status=1 num=1
  ```
- Confirmed: `KBASE_IOCTL_STREAM_CREATE` + `BASE_JD_REQ_SOFT_FENCE_TRIGGER` (`(1u << 9) | 0x2u`) returns a real kernel `mali-mali.timeline` `sync_file` FD with zero CPU waits, no `/dev/sw_sync`, and no kernel modifications.

## 4. Changes on `feat/jm-v9-sync-fd`

1. **`.github/workflows/build-panvk-wayland.yml`**
   - Added `ccache` + `actions/cache@v4` (`~/.ccache`, `CCACHE_MAXSIZE=1G`) to cut incremental PanVK CI rebuilds from ~10.5 min to ~2–3 min.
2. **`patches/panvk/0001-jm-v9-sync-file-export.patch`**
   - Adds `BASE_JD_REQ_SOFT_JOB`, `BASE_JD_REQ_SOFT_FENCE_TRIGGER`, `BASE_JD_REQ_SOFT_FENCE_WAIT`, and `kbase_kmod_jm_export_sync_file()` to `kbase_kmod.h` / `kbase_kmod.c`.
   - Lazily creates `jm_stream_fd` via `KBASE_IOCTL_STREAM_CREATE` (closed in `kbase_kmod_dev_destroy`).
   - Filters `atoms[]` to currently active (incomplete) slots under `atoms_lock`, chains up to 2 via `pre_dep[0/1]` (`BASE_JD_DEP_TYPE_ORDER`), waits on any extras (>2) on CPU, and submits `BASE_JD_REQ_SOFT_FENCE_TRIGGER` with `no_waiter = true`.
   - Removes the `export_sync_file = NULL` override for `pan_arch < 10` in `panvk_physical_device.c`.
   - Routes `kbase_cpu_sync_export_sync_file()` to `kbase_kmod_jm_export_sync_file()` on JM using `ks->targets[]` directly (since JM does not populate `ks->target_addrs[]`).

## 5. Verified Live Results (`CI run 50891722368`, GREEN in 8m12s)

Installed `panvk-wayland-termux-aarch64.tar.gz` (`libvulkan_panfrost.so`, backup at `$PREFIX/lib/libvulkan_panfrost.so.bak`).

1. **`vkGetPhysicalDeviceExternalSemaphoreProperties(SYNC_FD)` + `vkGetSemaphoreFdKHR`:**
   ```text
   SYNC_FD props: features=0x3 exportFromImported=0x10 compatible=0x10
   vkCreateSemaphore: 0
   vkQueueSubmit: 0
   vkGetSemaphoreFdKHR: r=0 fd=10
   sync_file name='mali-mali.timeline11219498-1' status=1 num=1 drv='mali'
   ```
   - `features = 0x3` (**`EXPORTABLE | IMPORTABLE`**, previously `0x0`).
   - Returned a real kernel `mali-mali.timeline` `sync_file` FD (`drv='mali'`), zero `/dev/sw_sync`, zero CPU waits.
2. **Headless `sway-vulkan -d` probe:**
   ```text
   00:00:00.037 [INFO]  [wlr] [render/vulkan/vulkan.c:253] Vulkan device: 'Mali-G68 MC5'
   00:00:00.038 [DEBUG] [wlr] [render/vulkan/vulkan.c:544] DMA-BUF sync_file import/export not supported
   00:00:00.038 [INFO]  [wlr] [render/vulkan/vulkan.c:554] Implicit sync interop not supported, falling back to blocking
   ```
   - Both `VkSemaphore is not exportable to a sync_file` and `VkSemaphore is not importable from a sync_file` are **gone**.
   - Line 544 (`DMA-BUF sync_file import/export not supported`) is the **Android 5.15 kernel** itself lacking `DMA_BUF_IOCTL_EXPORT_SYNC_FILE` (added in Linux `6.0`); it does not block explicit `sync_file` export to `SurfaceFlinger` / `ANativeWindow`.

## 6. Live A/B Result & `ANativeWindow*` + `ASurfaceTransaction` Backend

### A. Live `sway-vulkan` A/B test (`Termux:GUI` vs patched PanVK)
- Swapped `$PREFIX/lib/libvulkan_panfrost.so` back and forth against the previous build (`libvulkan_panfrost.so.bak`): the new build gave noticeably better performance and near-instant startup (combined `jm-v9` `SYNC_FD` export + PR `#66` FD-leak fix + `jm-v7-wip` warm-up sleep disabled).

### B. Replaced `Termux:GUI` with `ANativeWindow*` + `ASurfaceTransaction` (`CI runs 50896921055 → 50900073896`)
- Reused `hyprland-android-native`'s `dev.hyprandroid.bridge` APK (`HyprBridgeActivity` + `HyprLauncher`) and `libhypr_android_bridge.so` **unchanged** (zero root, zero APK rebuild).
- Added `patches/wlroots/android-src/` (`backend.c`, `output.c`, `input.c`, `meson.build`, headers) and `scripts/ci/apply-android-backend.py` (exact-anchor wiring for `wlroots` `android` backend + `shared_library('sway_android')`).
- Added launcher `scripts/sway-vulkan-android` (`~/.local/bin/sway-vulkan-android`, supports `--hz 90` / `--hz 60`, `LD_LIBRARY_PATH` unset, `dbus-launch --exit-with-session`).
- **Fixes discovered during live bring-up:**
  1. **Garbled 8-block output (`e3d9292`, run `50897779271`):** `0009-android-ahb-allocator.patch` omitted CPU usage flags on `AHardwareBuffer_allocate()`, allowing Samsung Exynos gralloc4 to allocate compressed AFBC/SBWC while hardcoding `DRM_FORMAT_MOD_LINEAR`. Adding `AHARDWAREBUFFER_USAGE_CPU_READ_RARELY | AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY` + `ASurfaceTransaction_setGeometry()` fixed rendering, colors, orientation, touch, and keyboard immediately.
  2. **Occasional fast-recovering black flash on new surfaces / Quickshell menus (`c181514`, run `50900073896`):** `tgui_async_wait_fence()` returns an `eventfd`, not a `sync_file` FD; passing it directly to `ASurfaceTransaction_setBuffer()` let SurfaceFlinger scan out the `AHardwareBuffer` before PanVK finished rendering. Guarding with `SYNC_IOC_FILE_INFO` (passing real `sync_file` FDs through; `poll()`ing `eventfd` fallbacks and passing `-1`) resolved it. Also avoided tearing down `ASurfaceControl` on `SURFACE_CHANGED` (`35f39b7`), guarded `on_tx_complete` with `tx_cb_ctx`, and accepted `output_test()` cleanly.
- **Verified working live:** correct colors, orientation, touch, keyboard, window/menu creation with no black flash.

## 7. Completed & Remaining Optional Polish

### Completed (`main` at `b4f038a`)
- Direct `mali-mali.timeline` `sync_file` FD export inside `render/vulkan/renderer.c` (`android_export_sync_file()` in `scripts/ci/apply-android-backend.py`, `CI run 50972850280`) — removes the `eventfd` `poll()` fallback on `sway-vulkan-android`.
- Zero-copy `zwp_ahb_buffer_v1` + `set_acquire_fence` for vendor-EGL `hyprland-android-native` clients (`f6cb5cc`, `CI runs 50906816736 / 50913984664 / 50970991878`, `vkcube --wsi wayland --c 120`: **`5.201 s / 23.1 FPS`**, `+26%` over `wl_shm` `18.3 FPS`); see [ZWP_AHB_BUFFER_V1.md](ZWP_AHB_BUFFER_V1.md).
- Stale merged branches (`feat/jm-v9-sync-fd`, `feat/ahb-zero-copy-vulkan`, `feat/ahb-acquire-fence`, `feat/wlroots-android-sync-fd`) cleaned up locally and remotely.

### Remaining Optional Items (Non-Blocking, Diminishing Returns)
1. **Exit-time `SIGSEGV` in `sway-vulkan-android`** (`wlr_seat_destroy` → `wl_list_insert` in `logcat -d -b crash`)
   - *Difficulty:* Easy–Medium (~15–30 min, ~1m15s `wlroots` CI build). Likely an unremoved `wl_listener` or teardown-order issue in `patches/wlroots/android-src/backend/android/{input.c,backend.c}`.
   - *Why it matters:* Cosmetic (exit-only), but fixing it avoids Android crash tombstones, guarantees clean socket/bridge teardown for the next launch, and rules out a latent use-after-free on runtime input-device destroy.
2. **`panvk` `atoms_lock` race window in `kbase_kmod_jm_export_sync_file()`**
   - *Difficulty:* Easy (~10 min edit + ~8 min PanVK CI build). Inspect `kbase_atom_alloc()` first to avoid double-locking `atoms_lock`, then hold the lock across `KBASE_IOCTL_JOB_SUBMIT`.
   - *Why it matters:* Defensive correctness hygiene — closes a microsecond 8-bit atom-ID reuse window under heavy multi-threaded submission + concurrent fence export.
3. **`panvk` JM `sync_file` import (`BASE_JD_REQ_SOFT_FENCE_WAIT` + `KBASE_IOCTL_FENCE_VALIDATE`)**
   - *Difficulty:* Medium (~30–60 min + 1–2 PanVK CI builds at ~8 min each). Mirror of `SOFT_FENCE_TRIGGER`: validate FD, submit `SOFT_FENCE_WAIT` atom, and chain the next JM GPU job's `pre_dep[]` onto it.
   - *Why it matters:* The only item with runtime perf upside — moves foreign `sync_file` waits out of CPU `poll()` into `mali_kbase`, keeping the pipeline fuller for heavy games/media/multi-process workloads.
