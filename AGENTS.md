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

- [ ] **M1 — PanVK kbase with `VK_KHR_wayland_surface` (GitHub Actions)**
  - Cross-compile `zenithblue-oss/panvk-kbase-android` with `-Dplatforms=x11,wayland` in `.github/workflows/build-panvk-wayland.yml`.
  - Install artifact on tablet via `scripts/install-panvk-wayland.sh` and verify `VK_KHR_wayland_surface` appears in `vulkaninfo --summary`.
- [ ] **M2 — `wlroots 0.20` (`-Drenderers=vulkan,gles2`) + `sway` CI build**
  - Port the `termuxgui` backend patches from `daz-9/termux-swayfx-panvk` into `patches/wlroots/`.
  - Enable `zwp_linux_dmabuf_v1` with `DRM_FORMAT_MOD_LINEAR` on the Vulkan renderer.
- [ ] **M3 — Zero-copy Vulkan `AHardwareBuffer` presentation to Termux:GUI**
  - Implement `VK_ANDROID_external_memory_android_hardware_buffer` swapchain import + fence sync in the `termuxgui` backend for `wlroots`'s Vulkan renderer.
- [ ] **M4 — End-to-End Client Benchmarks**
  - Test `vkcube-wayland`, `foot`, and `QSG_RHI_BACKEND=vulkan` Quickshell against `sway --renderer=vulkan` and compare GPU %, CPU %, RSS, and frame pacing against `swayfx --native-egl`.

---

## 6. CI Bring-Up Findings (2026-12-08)

All five GitHub Actions bring-up runs (`48130971459` → `48139331730`) converged to **`[1189/1190]` objects compiled cleanly** with `-Dplatforms=android,x11,wayland` and `-Dpanfrost-kmds=kbase` (`VK_USE_PLATFORM_WAYLAND_KHR`, `VK_USE_PLATFORM_XCB_KHR`, `VK_USE_PLATFORM_ANDROID_KHR` all active):

1. **Runner LLVM version**: GitHub's `ubuntu-latest` (Ubuntu 26.04 `resolute`) preinstalls LLVM 22, so host tools require `llvm-22-dev`, `libclang-22-dev`, `libclc-22-dev`, `libllvmspirvlib-22-dev`, `spirv-headers`, `spirv-tools`, and `libx11-xcb-dev`.
2. **Upstream PanVK tree preparation**: `zenithblue-oss/panvk-kbase-android` tag `panvk-kbase-v26.3.1` requires `sh ./scripts/prepare-rc5-tree.sh --mesa work/mesa` (not `apply-patches.sh`) to apply the full universal v6–v14 patch series including `jm-v7-wip` (Mali-G68 v9 JM + `gs_bo_pool`).
3. **Final remaining link error at `[1190/1190]` (Run `48139331730`)**:
   - `ld.lld: error: undefined symbol: libandroid_shmat / libandroid_shmdt / libandroid_shmctl` referenced by `src/x11/x11_display.c` and `src/vulkan/wsi/wsi_common_x11.c`.
   - **Root cause**: Termux's `<sys/shm.h>` (pulled in via `-I$TERMUX_PREFIX/include`) redirects SysV SHM calls to `libandroid-shmem.so`, which is already extracted into the sysroot by `fetch-termux-sysroot.py` but not yet passed to the linker.
   - **Next 1-line fix (first thing next session)**: Add `'-landroid-shmem'` to `c_link_args` and `cpp_link_args` in `.github/workflows/build-panvk-wayland.yml` (and verify `libandroid-shmem.so` is in `NEEDED` / present on Termux).

