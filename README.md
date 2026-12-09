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

Add `output TGUI-1 transform flipped-180` to your Sway config for correct vertical orientation on `Termux:GUI`'s `HardwareBufferSurfaceView`. Inside Sway, `VK_ICD_FILENAMES` and `QSG_RHI_BACKEND=vulkan` are inherited automatically by clients (`vkcube --wsi wayland`, `quickshell`, `foot`, etc.).
