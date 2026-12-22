# `zwp_ahb_buffer_v1` — Zero-Copy PanVK Vulkan → Vendor-EGL Hyprland

Status: **Merged to `main` & verified live** (`set_acquire_fence` verified on `feat/ahb-acquire-fence`, `vkcube --wsi wayland --c 120`, `rc=0`, live resize OK).  
Branches merged:
- `daz-9/hyprland-android-native` (`CI run 50906816736`)
- `daz-9/termux-panvk-wayland` (`CI run 50913984664`, `set_acquire_fence` verified in `CI run 50970991878`)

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
  - PanVK NEW (`zwp_ahb_buffer_manager_v1` + `set_acquire_fence`): **5.201 s / 23.1 FPS** (`+26%`)
  - PanVK NEW (`zwp_ahb_buffer_manager_v1`, no acquire fence): 5.341 s / 22.5 FPS (`+23%`)
  - PanVK OLD (`wl_shm` fallback): 6.547 s / 18.3 FPS
- **Quickshell (`profile_hyprland_quickshell_gpu.py`, `hyprland-gpu.qml`, `widgets`):**
  - `software` (`wl_shm` partial damage): **55.8 FPS**, 17.9 ms avg, **72.2 MB RSS**, 24.4% CPU
  - `vulkan` (zero-copy AHB): 39.4 FPS, 25.4 ms avg, **341.7 MB RSS** *(down from ~464 MB on `wl_shm` Vulkan — **-122 MB RSS**!)*, 29.3% CPU
- **Chromium note:** Termux's Chromium rejects Vulkan on Wayland (`wayland_surface_factory.cc:248`: `'--ozone-platform=wayland' is not compatible with Vulkan`).

## 3. `set_acquire_fence` (Completed & Verified Live — `CI run 50970991878`)

Both sides are now live:
- **Hyprland server (`src/ahb/AHBBuffer.cpp`):** accepts `set_acquire_fence` and drains FDs on the GPU via `eglCreateSyncKHR(EGL_SYNC_NATIVE_FENCE_ANDROID)` + `eglWaitSyncKHR` + `eglDestroySyncKHR` inside `CHyprOpenGLImpl::begin()`.
- **PanVK client (`scripts/ci/apply-wsi-ahb.py`, branch `feat/ahb-acquire-fence`):**
  1. Uses `VK_FROM_HANDLE(vk_device, vk_dev, chain->base.device)` → `vk_dev->dispatch_table.GetDeviceQueue(chain->base.device, queue_index, 0, &queue)` (avoiding `dlsym(RTLD_DEFAULT, "vkGetDeviceQueue")`).
  2. Lazily creates one `SYNC_FD`-exportable `VkSemaphore` per swapchain image.
  3. Calls `wsi->QueueSubmit2(queue, 1, &si, VK_NULL_HANDLE)` signaling that semaphore, exports the `mali-mali.timeline` `sync_file` FD via `wsi->GetSemaphoreFdKHR()`, sends it over `zwp_ahb_buffer_manager_v1_set_acquire_fence()`, and closes the FD.

### Verification (`WAYLAND_DEBUG=1 vkcube --wsi wayland --c 5` on `hypr-android --headless`)
- `zwp_ahb_buffer_manager_v1#36.set_acquire_fence(wl_buffer#39..41, fd 23)` fired on every presented frame before live resize (`2560×1600 → 2019×1251`).
- `VKCUBE_PIPESTATUS=0`, zero protocol errors, zero `SIGSEGV`s.
- `vkcube --wsi wayland --c 120`: **5.201 s / 23.1 FPS** (`rc=0`).
