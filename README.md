# termux-panvk-wayland

GitHub Actions cross-compilation pipeline and patches for a **zero-copy Vulkan + Wayland stack on Termux ARM64** (Android Mali `/dev/mali0` kbase GPUs).

## Goals
1. Cross-compile [`zenithblue-oss/panvk-kbase-android`](https://github.com/zenithblue-oss/panvk-kbase-android) for Termux `aarch64` with **`-Dplatforms=x11,wayland`** to enable `VK_KHR_wayland_surface` alongside `VK_KHR_xcb_surface`.
2. Cross-compile **`wlroots 0.20` (`-Drenderers=vulkan,gles2`) + `sway`** with `zwp_linux_dmabuf_v1` and zero-copy `AHardwareBuffer` presentation into `Termux:GUI`.

See [AGENTS.md](AGENTS.md) for verified hardware details, architecture, and the milestone roadmap.

## Installing Prebuilt PanVK Wayland Release (Termux)

```bash
./scripts/install-panvk-wayland.sh
```

Then verify Wayland WSI support:

```bash
env -u LD_LIBRARY_PATH \
  VK_ICD_FILENAMES="$PREFIX/share/vulkan/icd.d/panfrost_icd.aarch64.json" \
  vulkaninfo --summary | grep -E "VK_KHR_wayland_surface|VK_KHR_xcb_surface|deviceName"
```

## Running PanVK Vulkan & Sway

Two environment rules apply when running PanVK on Android/Termux:

1. **Set the PanVK ICD**: `VK_ICD_FILENAMES="$PREFIX/share/vulkan/icd.d/panfrost_icd.aarch64.json"`
2. **Keep `LD_LIBRARY_PATH` unset** (`unset LD_LIBRARY_PATH` / `env -u LD_LIBRARY_PATH`): setting `LD_LIBRARY_PATH` breaks Android's linker namespace when PanVK loads `/system/lib64/libnativewindow.so`. Binaries use `RUNPATH` via `patchelf` instead.

### Launching the Vulkan Compositor

#### Native `ANativeWindow` + `ASurfaceTransaction` (recommended, 90 Hz / 60 Hz, zero `Termux:GUI`, zero root)

Reuses `dev.hyprandroid.bridge` APK and `libhypr_android_bridge.so` from `hyprland-android-native` unchanged:

```bash
~/.local/bin/sway-vulkan-android          # 90 Hz (default)
~/.local/bin/sway-vulkan-android --hz 60  # 60 Hz
```

#### Legacy `Termux:GUI` backend

```bash
env -u LD_LIBRARY_PATH \
  VK_ICD_FILENAMES="$PREFIX/share/vulkan/icd.d/panfrost_icd.aarch64.json" \
  WLR_RENDERER=vulkan \
  WLR_BACKENDS=tgui \
  QT_QPA_PLATFORM=wayland \
  QSG_RHI_BACKEND=vulkan \
  sway
```

Add `output TGUI-1 transform flipped-180` to your Sway config for correct vertical orientation on `Termux:GUI`'s `HardwareBufferSurfaceView`. Inside Sway, `VK_ICD_FILENAMES` is inherited automatically by clients (`vkcube --wsi wayland`, `foot`, etc.).

> **Quickshell note:** Keep Quickshell on `QT_QUICK_BACKEND=software` (and unset `QSG_RHI_BACKEND`) when running on `sway-vulkan`. Qt6 creates a separate `QRhi` + swapchain per top-level `PanelWindow`, which balloons RSS to ~826 MB on Vulkan and causes 167–311 ms drawer toggle stalls; software rendering runs at ~57–60 FPS with ~148 MB RSS.

## Fixes & Notes Log

### 2026-12-22 (`main` / `feat/wlroots-android-sync-fd`)
- **Zero-copy `zwp_ahb_buffer_v1` + `set_acquire_fence` (`f6cb5cc`, CI runs `50906816736`, `50913984664`, `50970991878`)**: Wired real `mali-mali.timeline` `sync_file` acquire fences from PanVK Wayland WSI clients to vendor-EGL `hyprland-android-native` (`eglWaitSyncKHR`). Verified live with `WAYLAND_DEBUG=1 vkcube --wsi wayland --c 5` (`set_acquire_fence` fired on every frame, live resize OK, `rc=0`) and `vkcube --wsi wayland --c 120` (**`5.201 s / 23.1 FPS`**, `+26%` over `wl_shm` `18.3 FPS`). See [docs/ZWP_AHB_BUFFER_V1.md](docs/ZWP_AHB_BUFFER_V1.md).
- **Direct `wlroots` `sync_file` export for `sway-vulkan-android` (`feat/wlroots-android-sync-fd`, CI run `50972850280`)**: In progress — replaces the `eventfd` `poll()` fallback with direct `vkQueueSubmit2KHR` → `vkGetSemaphoreFdKHR(SYNC_FD)` into `ASurfaceTransaction_setBuffer()`.

### 2026-12-21 (`feat/jm-v9-sync-fd`)
- **Valhall JM (`jm-v9`) `SYNC_FD` export (`CI run 50891722368`)**: Verified live on Exynos 1380 `mali_kbase 11.35` (`atom_stride=56`) that `KBASE_IOCTL_STREAM_CREATE` + `BASE_JD_REQ_SOFT_FENCE_TRIGGER` returns real kernel `mali-mali.timeline` `sync_file` FDs unprivileged. Added `scripts/ci/apply-jm-sync-fd.py`, backported PR `#66` (`patches/panvk/0002-kbase-close-imported-sync-files.patch`), and added `ccache` to `build-panvk-wayland.yml`. Confirmed `SYNC_FD` `features=0x3` (`EXPORTABLE | IMPORTABLE`) and live A/B performance + near-instant startup improvement.
- **Direct `ANativeWindow*` + `ASurfaceTransaction` backend (`CI run 50900073896`)**: Added `patches/wlroots/android-src/`, `scripts/ci/apply-android-backend.py`, and `scripts/sway-vulkan-android` reusing `hyprland-android-native`'s `dev.hyprandroid.bridge` APK and `libhypr_android_bridge.so` unchanged. Fixed `LINEAR` `AHardwareBuffer` allocation (`0009-android-ahb-allocator.patch` CPU usage flags) and guarded `ASurfaceTransaction_setBuffer()` with `SYNC_IOC_FILE_INFO` so `eventfd` fallbacks are never passed as `sync_file` FDs. Verified working live (colors, orientation, touch, keyboard, menus/windows). See [docs/JM_V9_SYNC_FD.md](docs/JM_V9_SYNC_FD.md).

### 2026-12-10
- **Termux:GUI output pacing & mailbox presentation (`cfb4ab0`)**: Updated `patches/wlroots/termuxgui-src/backend/termuxgui/output.c` to pace `TGUI_EVENT_FRAME_COMPLETE` to 1 frame in flight (`present_queue == 0`), drain excess `idle_queue` buffers, drop stale queued frames (mailbox semantics) in `present_queue_thread`, and fix an off-by-one `commit_seq` in `present_complete`.
- **Vulkan `SYNC_FD` acquire fence for Termux:GUI (`b3630a3`)**: Added `patches/wlroots/0010-vulkan-tgui-acquire-fence.patch` so `vulkan_sync_render_pass_release()` duplicates `sync_file_fd` into `wlr_tgui_buffer_set_acquire_fence()`. Without this, `present_queue_thread` called `tgui_surface_view_set_buffer()` before PanVK finished rendering, causing ~20 fps visual stutter despite 60 Hz submission.
- **Side-by-side `~/.local/sway-vulkan` `RUNPATH` fix**: CI builds `sway` with `RUNPATH=$HOME/.local/lib:$PREFIX/lib`. When extracting `sway-vulkan-termux-aarch64.tar.gz` into `~/.local/sway-vulkan/` alongside `swayfx` (which places a non-Vulkan `libwlroots-0.20.so` in `~/.local/lib`), patch `RUNPATH` with `patchelf` so `~/.local/sway-vulkan/lib` is searched first:
  ```bash
  NEW_RPATH="$HOME/.local/sway-vulkan/lib:$HOME/.local/lib:$PREFIX/lib"
  patchelf --set-rpath "$NEW_RPATH" "$HOME/.local/sway-vulkan/bin/sway"
  patchelf --set-rpath "$NEW_RPATH" "$HOME/.local/sway-vulkan/lib/libwlroots-0.20.so"
  ```
- **Launcher (`~/.local/bin/sway-vulkan`)**: Set `QT_QUICK_BACKEND=software` (unsetting `QSG_RHI_BACKEND`) and wrapped `sway` in `dbus-launch --exit-with-session` when `DBUS_SESSION_BUS_ADDRESS` is unset so `qs-native-go daemon` connects cleanly.
- **Open investigation (visual fluidity — confirmed sync fallback below)**: Despite 57–60 FPS in Quickshell `FrameAnimation` benchmarks and zero errors in logs, live `sway-vulkan` still feels ~20 fps compared to `swayfx --native-egl` (which feels 60 fps) even after `cfb4ab0` and `c3c4a99`. See the `2026-12-19` headless `sway-vulkan -d` probe below confirming `wlr_vk_renderer` falls back to blocking sync at startup.

### 2026-12-19
- **Confirmed `Implicit sync interop not supported, falling back to blocking` via headless `sway-vulkan -d` probe** (no DRM master, no `su`, no screen takeover):
  ```bash
  env -u LD_LIBRARY_PATH \
    VK_ICD_FILENAMES="$PREFIX/share/vulkan/icd.d/panfrost_icd.aarch64.json" \
    vulkaninfo --summary
  ```
  ```text
  WARNING: panvk is not a conformant Vulkan implementation, testing use only.
  VK_KHR_external_fence_capabilities     : extension revision 1
  VK_KHR_external_memory_capabilities    : extension revision 1
  VK_KHR_external_semaphore_capabilities : extension revision 1
  VK_KHR_wayland_surface                 : extension revision 6
  VK_KHR_xcb_surface                     : extension revision 6
  	apiVersion         = 1.3.363
  	driverVersion      = 26.2.99
  	deviceName         = Mali-G68 MC5
  	driverName         = panvk
  	driverInfo         = Mesa 26.3.0-devel (git-e8f941eb3f, p0175, 2026-12-08)
  ```
  Device extensions advertised by `vulkaninfo`:
  ```text
  	VK_EXT_external_memory_dma_buf                     : extension revision 1
  	VK_EXT_image_drm_format_modifier                   : extension revision 2
  	VK_KHR_external_fence_fd                           : extension revision 1
  	VK_KHR_external_semaphore_fd                       : extension revision 1
  	VK_KHR_synchronization2                            : extension revision 1
  	VK_KHR_timeline_semaphore                          : extension revision 2
  	synchronization2                                   = true
  ```
  Headless `sway-vulkan -d` startup probe (`WLR_BACKENDS=headless WLR_RENDERER=vulkan`):
  ```bash
  timeout 3 env -u LD_LIBRARY_PATH \
    WLR_BACKENDS=headless \
    WLR_RENDERER=vulkan \
    WLR_HEADLESS_OUTPUTS=1 \
    VK_ICD_FILENAMES="$PREFIX/share/vulkan/icd.d/panfrost_icd.aarch64.json" \
    XDG_RUNTIME_DIR="$PREFIX/tmp" \
    ~/.local/sway-vulkan/bin/sway -d -c /dev/null
  ```
  ```text
  00:00:00.041 [INFO] [wlr] [render/vulkan/vulkan.c:253] Vulkan device: 'Mali-G68 MC5'
  00:00:00.041 [INFO] [wlr] [render/vulkan/vulkan.c:254]   Device type: 'integrated'
  00:00:00.041 [INFO] [wlr] [render/vulkan/vulkan.c:255]   Supported API version: 1.3.363
  00:00:00.041 [INFO] [wlr] [render/vulkan/vulkan.c:256]   Driver version: 26.2.99
  00:00:00.042 [DEBUG] [wlr] [render/vulkan/vulkan.c:536] VkSemaphore is not exportable to a sync_file
  00:00:00.042 [DEBUG] [wlr] [render/vulkan/vulkan.c:539] VkSemaphore is not importable from a sync_file
  00:00:00.042 [DEBUG] [wlr] [render/vulkan/vulkan.c:544] DMA-BUF sync_file import/export not supported
  00:00:00.042 [INFO] [wlr] [render/vulkan/vulkan.c:554] Implicit sync interop not supported, falling back to blocking
  00:00:00.042 [DEBUG] [wlr] [render/vulkan/vulkan.c:568] Sampler YCbCr conversion supported
  00:00:00.042 [DEBUG] [wlr] [render/vulkan/vulkan.c:589] Requesting a high-priority device queue
  00:00:00.060 [DEBUG] [wlr] [render/vulkan/vulkan.c:626] Failed to obtain a high-priority device queue, falling back to regular queue priority
  ```
  DMA-BUF modifiers advertised as `✓ texture  ✓ render` include `LINEAR (0x0000000000000000)` and `BLOCK_SIZE=16x16` / `32x8` variants (e.g. `0x0800000000000041`, `0x0800000000000042`, `0x0800000000000061`, `0x0800000000000062`, `0x0800000000000341`, `0x0800000000000351`) on `R8`, `GR88`, `RG24`, `BG24`, `XR24`, etc.
  - **Takeaway:** Although `panvk` advertises `VK_KHR_external_semaphore_fd` and `VK_KHR_external_fence_fd`, Valhall JM (`jm-v9`) rejects `sync_file` import/export, so `wlr_vk_renderer` immediately falls back to blocking sync from frame zero. Fixing this requires implementing `SYNC_FD` support inside `panvk-kbase-android`, not a `sway-vulkan` config change.

### Candidate Paths for Full Hardware-Fence 60/90 FPS (Keeping SurfaceFlinger)
1. **Compositor → SurfaceFlinger (replace Termux:GUI socket hop):** Reuse the proven `ANativeWindow` Binder bridge pattern from `hyprland-android-native` (`HyprBridgeActivity` with `defaultFocusHighlightEnabled = false` and `Surface.setFrameRate(90f, ...)` for 90 Hz/60 Hz) to present via **`VK_KHR_android_surface`** (`vkQueuePresentKHR`) or **`ASurfaceTransaction_setBuffer(tx, sc, ahb, acquire_fence_fd)`**, letting SurfaceFlinger/HWComposer handle acquire/release fences in hardware without disabling SurfaceFlinger or taking DRM Master.
2. **Client → Compositor (Valhall JM `SYNC_FD` + Wayland explicit sync):** Implement `VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT` export for **Valhall JM (`jm-v9` / Mali-G68)** in `panvk-kbase-android` (currently CSF-only in `csf-v11/075`), then adopt **`zwp_linux_explicit_synchronization_v1`** passing raw `sync_file` FDs so `wlr_vk_renderer` submits directly without implicit-sync stalls or worker-thread waits.
3. **Hybrid `AHardwareBuffer` client path on vendor Mali-G68 EGL (`hyprland-android-native`):** Since native Hyprland on vendor EGL + `ANativeWindow` already achieves smooth 90 Hz hardware fences, Dual Kawase blur, and `54.3k lines/s` `foot` scroll, an alternative to a full PanVK compositor is importing client `AHardwareBuffer`s into the vendor EGL compositor via `eglCreateImageKHR(EGL_NATIVE_BUFFER_ANDROID)` (building on `0008-android-native-egl-ahb.patch`).
4. **Client target scope:** Even with full zero-copy Vulkan, keep multi-`PanelWindow` Quickshell on `QT_QUICK_BACKEND=software` (+ compositor GPU layer animations); focus PanVK Wayland WSI on **single-swapchain** GPU clients (games, `mpv`, WebGL/Chromium Vulkan, GTK4 Vulkan, `wgpu`).
