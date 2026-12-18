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
- **Open investigation (visual fluidity)**: Despite 57–60 FPS in Quickshell `FrameAnimation` benchmarks and zero errors in logs, live `sway-vulkan` still feels ~20 fps compared to `swayfx --native-egl` (which feels 60 fps) even after `cfb4ab0` and `c3c4a99`. Next step: capture `sway-vulkan -d > ~/log 2>&1` while moving cursor/scrolling to check whether `wlr_vk_renderer` is hitting `Implicit sync interop not supported, falling back to blocking` on the main thread or where per-frame time is spent.

### Candidate Paths for Full Hardware-Fence 60/90 FPS (Keeping SurfaceFlinger)
1. **Compositor → SurfaceFlinger (replace Termux:GUI socket hop):** Reuse the proven `ANativeWindow` Binder bridge pattern from `hyprland-android-native` (`HyprBridgeActivity` with `defaultFocusHighlightEnabled = false` and `Surface.setFrameRate(90f, ...)` for 90 Hz/60 Hz) to present via **`VK_KHR_android_surface`** (`vkQueuePresentKHR`) or **`ASurfaceTransaction_setBuffer(tx, sc, ahb, acquire_fence_fd)`**, letting SurfaceFlinger/HWComposer handle acquire/release fences in hardware without disabling SurfaceFlinger or taking DRM Master.
2. **Client → Compositor (Valhall JM `SYNC_FD` + Wayland explicit sync):** Implement `VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT` export for **Valhall JM (`jm-v9` / Mali-G68)** in `panvk-kbase-android` (currently CSF-only in `csf-v11/075`), then adopt **`zwp_linux_explicit_synchronization_v1`** passing raw `sync_file` FDs so `wlr_vk_renderer` submits directly without implicit-sync stalls or worker-thread waits.
3. **Hybrid `AHardwareBuffer` client path on vendor Mali-G68 EGL (`hyprland-android-native`):** Since native Hyprland on vendor EGL + `ANativeWindow` already achieves smooth 90 Hz hardware fences, Dual Kawase blur, and `54.3k lines/s` `foot` scroll, an alternative to a full PanVK compositor is importing client `AHardwareBuffer`s into the vendor EGL compositor via `eglCreateImageKHR(EGL_NATIVE_BUFFER_ANDROID)` (building on `0008-android-native-egl-ahb.patch`).
4. **Client target scope:** Even with full zero-copy Vulkan, keep multi-`PanelWindow` Quickshell on `QT_QUICK_BACKEND=software` (+ compositor GPU layer animations); focus PanVK Wayland WSI on **single-swapchain** GPU clients (games, `mpv`, WebGL/Chromium Vulkan, GTK4 Vulkan, `wgpu`).
