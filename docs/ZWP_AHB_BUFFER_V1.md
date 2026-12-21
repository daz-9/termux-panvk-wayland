# `zwp_ahb_buffer_v1` — Zero-Copy PanVK Vulkan → Vendor-EGL Hyprland

Status: **Merged to `main` & verified live** (`vkcube --wsi wayland --c 120`, `rc=0`, live resize OK).  
Branches merged:
- `daz-9/hyprland-android-native` (`CI run 50906816736`)
- `daz-9/termux-panvk-wayland` (`CI run 50913984664`)

## 1. Architecture

Android's vendor `/system/lib64/libEGL.so` on Mali-G68 lacks `EGL_EXT_image_dma_buf_import`, so standard `zwp_linux_dmabuf_v1` clients cannot share textures zero-copy with `hyprland-android-native`.

Instead, `zwp_ahb_buffer_v1` uses APIs both sides already support:
- **Client (PanVK WSI):** `AHardwareBuffer_allocate` (`LINEAR` CPU+GPU usage flags) → extract DMA-BUF FD → bind to `VkImage` (`VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT`) → send handle over `socketpair()` via `AHardwareBuffer_sendHandleToUnixSocket()` → `zwp_ahb_buffer_manager_v1.create_buffer`.
- **Server (`hyprland-android-native`):** `AHardwareBuffer_recvHandleFromUnixSocket()` → `eglGetNativeClientBufferANDROID()` → `eglCreateImageKHR(EGL_NATIVE_BUFFER_ANDROID)` → `CGLTexture`.
- **Isolation:** PanVK only selects `WSI_WL_BUFFER_AHB` when the compositor advertises `zwp_ahb_buffer_manager_v1` and **not** `zwp_linux_dmabuf_v1`, so `sway-vulkan-android` is completely untouched.

## 2. Verified Results (Galaxy Tab S9 FE+, Exynos 1380 / Mali-G68 MC5)

### Cross-Process Probe (`ahb_cross_proc_probe.c`)
- `AHardwareBuffer_sendHandleToUnixSocket` / `recvHandleFromUnixSocket`: `0` (success)
- PanVK `mali-mali.timeline` `sync_file` FD → vendor EGL `eglWaitSyncKHR`: `EGL_SUCCESS` (`0x3000`)
- `eglCreateImageKHR(EGL_NATIVE_BUFFER_ANDROID)` → `glReadPixels`: exact `RGBA=(255, 0, 255, 255)`, `glErr=0x0`

### Wire Trace & Resize (`vkcube --wsi wayland --c 10` on `hypr-android --headless`)
- Zero `wl_shm_pool` calls; all 3 swapchain images sent via `zwp_ahb_buffer_manager_v1.create_buffer(..., 875713089 /* ABGR8888 */, fd)`.
- Live resize swapchain recreation (`2560×1600` → `2019×1251` → `2532×1572` → `2404×1508`) succeeded with `VKCUBE_PIPESTATUS=0`.

### Benchmarks (`hypr-android --headless`, `2560×1600`)
- **`vkcube --wsi wayland --c 120`:**
  - PanVK NEW (`zwp_ahb_buffer_manager_v1`): **5.341 s / 22.5 FPS** (`+23%`)
  - PanVK OLD (`wl_shm` fallback): 6.547 s / 18.3 FPS
- **Quickshell (`profile_hyprland_quickshell_gpu.py`, `hyprland-gpu.qml`, `widgets`):**
  - `software` (`wl_shm` partial damage): **55.8 FPS**, 17.9 ms avg, **72.2 MB RSS**, 24.4% CPU
  - `vulkan` (zero-copy AHB): 39.4 FPS, 25.4 ms avg, **341.7 MB RSS** *(down from ~464 MB on `wl_shm` Vulkan — **-122 MB RSS**!)*, 29.3% CPU
- **Chromium note:** Termux's Chromium rejects Vulkan on Wayland (`wayland_surface_factory.cc:248`: `'--ozone-platform=wayland' is not compatible with Vulkan`).

## 3. Plan for `set_acquire_fence` (Next Session, ~10 min)

The **Hyprland server side is already complete and live** (`src/ahb/AHBBuffer.cpp` accepts `set_acquire_fence` and drains FDs on the GPU via `eglWaitSyncKHR` inside `CHyprOpenGLImpl::begin()`).

Only the **PanVK client side** (`scripts/ci/apply-wsi-ahb.py`) needs finishing:

1. **Avoid `dlsym(RTLD_DEFAULT, "vkGetDeviceQueue")`:** That resolves to the Vulkan loader trampoline, which segfaults on an ICD `VkDevice` handle.
2. **Pass the real `struct vk_queue *` (or `VkQueue`) cleanly:**
   - Option A (cleanest): In `src/vulkan/wsi/wsi_common_private.h`, add `VkQueue wsi_queue` parameter (or store `chain->ahb_queue`) inside `wsi_common_queue_present()`, which already receives `struct vk_queue *queue`.
   - Option B (minimal): In `wsi_wl_ahb_send_fence()`, cast `chain->base.device` (`struct vk_device *`) via `vk_device_from_handle()` (Mesa internal header `vk_device.h` is already in-tree!) and call `dev->dispatch_table.GetDeviceQueue(chain->base.device, queue_index, 0, &queue)`.
3. **Signal & export the `mali-mali.timeline` `sync_file` FD:**
   - Lazily create one `VkSemaphore` per swapchain image with `VkExportSemaphoreCreateInfo(VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT)`.
   - Call `wsi->QueueSubmit2(queue, 1, &si, VK_NULL_HANDLE)` signaling that semaphore.
   - Call `wsi->GetSemaphoreFdKHR(chain->base.device, &gfi, &sync_fd)`.
   - Call `zwp_ahb_buffer_manager_v1_set_acquire_fence(display->wl_ahb, image->wayland_buffer.buffer, sync_fd)` and `close(sync_fd)`.
4. **Build & verify:**
   - Trigger `build-panvk-wayland.yml` (~6 min with warm `ccache`).
   - Run `WAYLAND_DEBUG=1 vkcube --wsi wayland --c 5` against `hypr-android --headless` and verify `-> zwp_ahb_buffer_manager_v1#*.set_acquire_fence(...)` fires on every frame with `VKCUBE_PIPESTATUS=0`.
