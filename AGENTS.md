# AGENTS.md — `termux-panvk-wayland`

This repository builds an **end-to-end zero-copy Vulkan + Wayland graphics stack for Termux ARM64 on Android Mali GPUs** (starting with `VK_KHR_wayland_surface` on PanVK kbase and progressing to `wlroots` Vulkan + `linux-dmabuf-v1` + `AHardwareBuffer` output into `Termux:GUI`).

---

## 1. Verified Target Hardware & Platform Facts

Do not guess or re-verify these unless targeting a different device:

- **Device / OS**: ARM64 Android 16 tablet (rooted, Termux environment), `2560×1600 @ 60 Hz`.
- **GPU**: **ARM Mali-G68 MC5** (`vendorID=0x13b5`, `deviceID=0x92041010`), using Android's proprietary `/dev/mali0` **kbase** kernel driver (NOT Linux DRM `panthor`/`panfrost`).
- **Kernel device permissions (already world-accessible)**:
  - `/dev/mali0` (`crw-rw-rw-`)
  - `/dev/dri/card0` & `/dev/dri/renderD128` (`crw-rw-rw-`)
  - `/dev/dma_heap/system` (`cr--r--r--`)
- **Why upstream Mesa PanVK cannot be used unmodified**:
  - Upstream Mesa PanVK targets Linux DRM `panthor`/`panfrost`. Android Mali devices require **`zenithblue-oss/panvk-kbase-android`** (the `/dev/mali0` kbase fork of Mesa PanVK).
- **Why Android vendor `/system/lib64/libEGL.so` cannot import Wayland DMA-BUF clients**:
  - Live probe confirmed Android's vendor `libEGL.so` exposes `EGL_ANDROID_image_native_buffer` and `EGL_ANDROID_native_fence_sync`, but **does NOT expose `EGL_EXT_image_dma_buf_import`**.
  - Therefore, zero-copy client-to-compositor `zwp_linux_dmabuf_v1` requires **PanVK on both sides** (clients AND compositor).
- **Verified PanVK kbase extensions already present**:
  - `VK_EXT_external_memory_dma_buf` (rev 1)
  - `VK_EXT_image_drm_format_modifier` (rev 2)
  - `VK_KHR_external_memory_fd` (rev 1)
  - `VK_KHR_external_semaphore_fd` (rev 1)
  - `VK_ANDROID_external_memory_android_hardware_buffer` (rev 5)
  - **Missing in stock prebuilt release**: `VK_KHR_wayland_surface` (because the stock release was built with `-Dplatforms=x11` only).
- **Why plain `sway` (not `swayfx`) is the Vulkan compositor target**:
  - `scenefx` (`swayfx`) only implements a GLES2 renderer (`render/fx_renderer/`) and has no Vulkan backend.
  - `wlroots 0.20` has a complete native **Vulkan renderer** (`-Drenderers=vulkan`) that can both import client DMA-BUFs (`zwp_linux_dmabuf_v1`) and present zero-copy to Termux:GUI via `VK_ANDROID_external_memory_android_hardware_buffer`.
  - Keep `swayfx --native-egl` (from `daz-9/termux-swayfx-panvk`) untouched as the GLES2/effects compositor; this repo targets the **zero-copy Vulkan** stack.

---

## 2. Target Architecture

```text
Wayland Clients (Qt6 RHI Vulkan / Quickshell, Skia/Chromium, foot, Vulkan apps)
   │  VK_KHR_wayland_surface + zwp_linux_dmabuf_v1 (zero-copy DMA-BUF, linear/AFBC)
   ▼
sway + wlroots 0.20 (-Drenderers=vulkan,gles2, PanVK kbase)
   │  VK_ANDROID_external_memory_android_hardware_buffer + native fence sync
   ▼
Termux:GUI HardwareBufferSurfaceView -> Android SurfaceFlinger (zero-copy)
```

---

## 3. Repository Layout

- `.github/workflows/build-panvk-wayland.yml`: GitHub Actions x86_64 → ARM64 Android NDK cross-compile & release pipeline.
- `scripts/ci/fetch-termux-sysroot.py`: Downloads & verifies Termux `aarch64` `.deb` packages into the CI sysroot.
- `scripts/install-panvk-wayland.sh`: On-device Termux installer for release tarballs (with SHA-256 verification and WSI soname symlinks).
- `patches/panvk/`: Patches applied to `panvk-kbase-android` (Wayland WSI / Android bionic / Termux path fixes).
- `patches/wlroots/`: Patches for `wlroots 0.20` (`termuxgui` Vulkan `AHardwareBuffer` swapchain + `linux-dmabuf-v1` on PanVK).
- `patches/sway/`: Termux compatibility patches for `sway`.

---

## 4. Hard Engineering Rules for Agents

1. **NEVER compile Mesa / PanVK locally on the tablet.**
   - All Mesa/PanVK and `wlroots`/`sway` ARM64 cross-compiles MUST run in **GitHub Actions** (`ubuntu-latest` + Android NDK).
   - Locally on Termux, only run fast lint/syntax checks (`bash -n`, `shellcheck`, `python3 -m py_compile`, YAML validation) and runtime tests against downloaded CI artifacts (`vulkaninfo`, `sway -C`, etc.).
2. **Keep patches minimal, numbered, and `git format-patch` / `patch -p1` clean.**
   - Name patches `0001-...patch`, `0002-...patch`, etc. under `patches/{panvk,wlroots,sway}/`.
   - Every patch must apply cleanly with `patch -p1` in CI; never commit build directories or `.so` binaries to git.
3. **Preserve Termux `RUNPATH` / `RPATH` isolation.**
   - All Termux binaries/libraries must use `patchelf` / `-Wl,-rpath` pointing to `$HOME/.local/lib` and `/data/data/com.termux/files/usr/lib` (plus `$PREFIX/lib/panvk-wsi` for WSI sonames where required).
   - Never modify `/system`, `/vendor`, `/apex`, or `/product`.
4. **Verify every release artifact in CI before upload.**
   - Confirm `file` reports `ARM aarch64`.
   - Confirm `libvulkan_panfrost.so` exports `VK_KHR_wayland_surface` (via `strings` / `readelf`).
   - Generate `SHA256SUMS` alongside every release tarball.
5. **Do not break X11 WSI when enabling Wayland WSI.**
   - Always build PanVK with `-Dplatforms=x11,wayland` so XWayland (`VK_KHR_xcb_surface`) continues working alongside native Wayland (`VK_KHR_wayland_surface`).

---

## 5. Milestone Roadmap

- [x] **M1 — PanVK kbase with `VK_KHR_wayland_surface` (GitHub Actions)**
  - Cross-compiled `zenithblue-oss/panvk-kbase-android` with `-Dplatforms=android,x11,wayland` in `.github/workflows/build-panvk-wayland.yml` (Run `48189263780`).
  - Installed artifact on tablet and verified `VK_KHR_wayland_surface` (rev 6) and `VK_KHR_xcb_surface` (rev 6) on `Mali-G68 MC5` (`Mesa 26.3.0-devel`, API `1.3.363`) in `vulkaninfo --summary`.
- [x] **M2 — `wlroots 0.20` (`-Drenderers=vulkan,gles2`) + `sway` CI build**
  - Ported `wlroots 0.20.2` (`termuxgui` backend + Android shims) and `sway 1.12` Termux patches into `patches/wlroots/` and `patches/sway/`.
  - Added `.github/workflows/build-wlroots-sway.yml` (Run `48193369748` — green in 1m31s).
  - Smoke-tested on-device: `WLR_RENDERER=vulkan` initializes PanVK on `Mali-G68 MC5` (`API 1.3.363`) and enumerates both `LINEAR` and ARM AFBC DMA-BUF modifiers (`✓ texture ✓ render`).
- [x] **M3 — Zero-copy Vulkan `AHardwareBuffer` presentation to Termux:GUI**
  - Verified `termuxgui`'s `tgui_hardware_buffer` (`AHardwareBuffer` → `DRM_FORMAT_MOD_LINEAR` DMA-BUF fd) imports directly into `wlroots 0.20.2` Vulkan (`VK_EXT_external_memory_dma_buf`) and presents zero-copy to `Termux:GUI` at `2560×1600 @ 60 Hz`.
  - Fixed R↔B color swap by advertising `DRM_FORMAT_ABGR8888`/`DRM_FORMAT_XBGR8888` in `termuxgui/output.c` and adding `XBGR8888`/`ABGR8888` to `sway 1.12`'s 8-bit render format fallbacks (`patches/sway/0002-support-abgr8888-render-format.patch`, Run `48195428011`).
  - Verified correct vertical orientation with `output TGUI-1 transform flipped-180` and clean linker namespace loading when `LD_LIBRARY_PATH` is unset (using `RUNPATH` via `patchelf`).
- [x] **M4 — End-to-End Client Verification**
  - Verified `vkcube --wsi wayland` (60 frames, `VKCUBE_EXIT=0`), `foot`, and `QSG_RHI_BACKEND=vulkan quickshell` (Qt6 QRhi Vulkan on `Mali-G68 MC5` with `VK_KHR_wayland_surface` + `VK_EXT_external_memory_dma_buf`) running zero-copy inside `WLR_RENDERER=vulkan WLR_BACKENDS=tgui sway`.

---

## 6. CI Bring-Up Findings (2026-12-08)

All five GitHub Actions bring-up runs (`48130971459` → `48139331730`) converged to **`[1189/1190]` objects compiled cleanly** with `-Dplatforms=android,x11,wayland` and `-Dpanfrost-kmds=kbase` (`VK_USE_PLATFORM_WAYLAND_KHR`, `VK_USE_PLATFORM_XCB_KHR`, `VK_USE_PLATFORM_ANDROID_KHR` all active):

1. **Runner LLVM version**: GitHub's `ubuntu-latest` (Ubuntu 26.04 `resolute`) preinstalls LLVM 22, so host tools require `llvm-22-dev`, `libclang-22-dev`, `libclc-22-dev`, `libllvmspirvlib-22-dev`, `spirv-headers`, `spirv-tools`, and `libx11-xcb-dev`.
2. **Upstream PanVK tree preparation**: `zenithblue-oss/panvk-kbase-android` tag `panvk-kbase-v26.3.1` requires `sh ./scripts/prepare-rc5-tree.sh --mesa work/mesa` (not `apply-patches.sh`) to apply the full universal v6–v14 patch series including `jm-v7-wip` (Mali-G68 v9 JM + `gs_bo_pool`).
3. **Resolved link error at `[1190/1190]` (Run `48189263780` — green)**:
   - Added `'-landroid-shmem'` to `c_link_args` and `cpp_link_args` in `.github/workflows/build-panvk-wayland.yml` to satisfy Termux's `<sys/shm.h>` (`libandroid_shmat`/`shmdt`/`shmctl`).
   - Run `48189263780` succeeded in 10m39s; installed on-device and verified `VK_KHR_wayland_surface` (rev 6) + `VK_KHR_xcb_surface` (rev 6) on `Mali-G68 MC5`.


---

## 7. Session Log (2026-12-11): Flip fix, perf diagnosis, async GPU wait

### 7.1 Vertical flip fixed inside wlroots (no more `flipped-180` output transform)
- **Problem**: Termux:GUI's `HardwareBufferSurfaceView` shows buffers vertically mirrored. This was worked around with `output TGUI-1 transform flipped-180` (wrapper config) or the `tgui_fix.c` LD_PRELOAD shim (`~/.local/lib/libtgui_fix.so`).
- **`patches/wlroots/0011-vulkan-tgui-flip-projection.patch`** (`0171bf3`): in `render/vulkan/pass.c`, use `WL_OUTPUT_TRANSFORM_NORMAL` instead of `FLIPPED_180` for the projection when `wlr_tgui_buffer_is_tgui()`; adds that helper to `termuxgui-src` (`allocator.c`, `include/wlr/backend/termuxgui.h`).
- **Regression found on device**: Quickshell top bar vanished and the lower third of the left bar did not render. Cause: Vulkan scissor/clear rects (damage) were not mirrored to match the flipped projection.
- **`patches/wlroots/0012-vulkan-tgui-flip-scissor.patch`** (`a7a060c`): `convert_pixman_box_to_vk_rect()` mirrors Y for tgui buffers (all 4 call sites). Verified OK by user.
- **Launcher**: `~/.local/bin/sway-vulkan` no longer writes the flipped-180 wrapper config; it exports `SWAYFX_TGUI_NO_FLIP=1`. `input.c` only mirrors pointer Y when transform == `FLIPPED_180`, so touch/pointer stay correct.
- Side effect: screencopy of the output buffer is vertically flipped.
- Rollback copy of the previous install: `~/.local/sway-vulkan.bak`.

### 7.2 Performance diagnosis (Mali-G68 MC5, PanVK kbase)
> [!NOTE]
> **Resolved on 2026-12-21 / 2026-12-22:** Valhall JM (`jm-v9`) `SYNC_FD` export (`KBASE_IOCTL_STREAM_CREATE` + `BASE_JD_REQ_SOFT_FENCE_TRIGGER`, `features=0x3`), the direct `ANativeWindow` + `ASurfaceTransaction` `sway-vulkan-android` backend, and zero-copy `zwp_ahb_buffer_v1` + `set_acquire_fence` are now merged to `main` and verified live. See [docs/JM_V9_SYNC_FD.md](docs/JM_V9_SYNC_FD.md) and [docs/ZWP_AHB_BUFFER_V1.md](docs/ZWP_AHB_BUFFER_V1.md). The historical diagnosis below is retained for context.

- Log: `VkSemaphore is not exportable/importable to a sync_file` -> `Implicit sync interop not supported, falling back to blocking`.
- Root cause: the fork `zenithblue-oss/panvk-kbase-android` has SYNC_FD export only for **CSF** GPUs (`csf-v11/075`, KCPU-queue based). The G68 is **Valhall JM (arch 9)**; `patches/jm-v9/` (31 patches) has no sync_file export. `VK_KHR_external_semaphore_fd` is advertised but SYNC_FD is not usable.
- Consequence: `vulkan_sync_render_pass_release()` called `vkWaitSemaphores` on the sway main thread after every render pass.
- Profile (attach-only, vkcube load, 10 s): sway main thread ~68% of one big core; strace over 12 s: `read` 6.3 s (2.2 ms/call, kbase completion events), `ioctl` 5.6 s (8459 calls), `futex` 6.2 s (workers idle).
- Note: workflow default profile is `g615-v11-csf`; the G68 needs a JM profile (e.g. `g57-v9-jm`). Confirm which profile built the installed driver.

### 7.3 `patches/wlroots/0013-vulkan-tgui-async-gpu-wait.patch` (`7b14d47`)
- For termuxgui output buffers only, the post-pass GPU wait moves to a worker thread (`tgui_wait_thread`) that waits on the renderer timeline semaphore and signals an `eventfd`.
- The eventfd is passed to `wlr_tgui_buffer_set_acquire_fence()`; the existing present thread already polls the acquire fence before `tgui_surface_view_set_buffer`.
- Falls back to the old blocking wait on any failure; worker joined in `vulkan_destroy`.
- CI run `48862519469` green; installed into `~/.local/sway-vulkan` (RUNPATH set with `patchelf --set-rpath "$HOME/.local/sway-vulkan/lib:$HOME/.local/lib:$PREFIX/lib"` on `bin/sway` and `bin/swaymsg`, because CI binaries lack the sway-vulkan lib dir in RUNPATH).
- User feedback: feels better than before, but still less fluid than `i3 + fastcompmgr` and `swayfx --native-egl`; the complaint is **frame-time inconsistency on everything**.

### 7.4 Findings & conclusions
- `termux_reinstall/benchmarks/RESULTS.md`: sway-vulkan (tgui, QS software) ~59.7 fps panel animation, WM CPU ~12%, similar to native-egl (61.3 fps). QS with the Vulkan backend is much worse (28-34 fps, ~826 MB RSS): **keep `QT_QUICK_BACKEND=software`**.
- Termux is pinned to big cores via root, so little-core scheduling is not the cause.
- Remaining jitter hypotheses (unmeasured): mailbox frame dropping in the present thread; pacing driven by `FRAME_COMPLETE` rather than a steady clock; PanVK kbase JM submit-time variance / GPU devfreq ramp. A bridge-style `ASurfaceTransaction` presenter would improve presentation/pacing but would not remove the missing-fence problem.
- Conclusion: for a plain 2D desktop, `swayfx --native-egl` is the better daily driver; sway-vulkan's value is Vulkan clients via zero-copy `linux-dmabuf` and an open GPU stack.

### 7.5 Next steps (optional)
1. Patch `0014`: frame-time log in the tgui backend (interval between `set_buffer` calls, per-pass GPU time) to quantify jitter.
2. A/B `WLR_RENDERER=gles2` vs vulkan; read `/sys/class/devfreq/*mali*` clock/governor with `su` (read-only).
3. Consider steady-clock pacing instead of `FRAME_COMPLETE`-driven, or non-dropping mailbox.
4. Optional large item: bridge-style `ASurfaceTransaction` presenter (APK + AIDL + input path).
5. Long shot: add SYNC_FD export for `jm-v9` in the PanVK fork (soft fence atoms).
6. Cleanup: remove `tgui_fix` transform override, `~/.local/sway-vulkan.bak`, leftover `~/dl-sway`, `~/prof`.

---

## 8. Candidate Paths & Lessons from `hyprland-android-native` (2026-12-18)

`hyprland-android-native` validated that direct `ANativeWindow` presentation via a Kotlin/AIDL Binder bridge (`HyprBridgeActivity`) + vendor Mali-G68 EGL (`eglSwapInterval(1)` with on-demand VSync) delivers smooth **90 Hz** hardware-fenced presentation (and `54.3k lines/s` `foot` 2D scroll with Dual Kawase blur), bypassing both the Termux:GUI socket hop and `/dev/mali0` kbase implicit-sync stalls.

If revisiting the Vulkan / zero-copy GPU client route, the concrete candidates are:

1. **Candidate A — Direct `ANativeWindow` Binder bridge for `sway-vulkan`:**
   - Replace Termux:GUI with a Binder bridge (`wlroots-android-bridge` / `HyprBridgeActivity` pattern, including `defaultFocusHighlightEnabled = false` and `Surface.setFrameRate(90f/60f, ...)`).
   - Present PanVK directly via `VK_KHR_android_surface` (`vkQueuePresentKHR`) or `ASurfaceTransaction_setBuffer(tx, sc, ahb, acquire_fence_fd)`.
   - *Scope:* Medium (~few days); fixes Compositor → SurfaceFlinger pacing and unlocks 90 Hz, but does not by itself add `jm-v9` `SYNC_FD` export.
2. **Candidate B — PanVK `jm-v9` `SYNC_FD` export + `zwp_linux_explicit_synchronization_v1`:**
   - Add `VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT` export for Mali-G68 (Valhall JM, `patches/jm-v9/`) in `panvk-kbase-android` (mirroring `csf-v11/075`).
   - Wire Wayland explicit sync (`zwp_linux_explicit_synchronization_v1`) with raw `sync_file` FDs between PanVK clients and `wlr_vk_renderer` so GPU fences stay in hardware end-to-end without main-thread or worker-thread stalls.
   - *Scope:* Large (kernel/kbase + Mesa + wlroots fence debugging).
3. **Candidate C — Hybrid `AHardwareBuffer` client import on `hyprland-android-native`:**
   - Keep the already-smooth 90 Hz vendor Mali-G68 EGL compositor and import GPU client `AHardwareBuffer`s via `eglCreateImageKHR(EGL_NATIVE_BUFFER_ANDROID)` (reusing the pattern in `0008-android-native-egl-ahb.patch` / `0009-android-ahb-allocator.patch`).
   - *Scope:* Medium-large (requires a client-side AHB Wayland buffer shim/protocol).
4. **Candidate D — Single-swapchain Vulkan client target:**
   - Regardless of path, keep Quickshell on `QT_QUICK_BACKEND=software` (+ compositor GPU layer animations as in `hyprland.qml`); reserve PanVK Wayland WSI for single-swapchain 3D/video/browser clients (`vkcube`, games, `mpv`, Chromium/Firefox Vulkan, GTK4 Vulkan, `wgpu`).
