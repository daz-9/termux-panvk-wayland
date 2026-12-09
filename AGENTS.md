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

