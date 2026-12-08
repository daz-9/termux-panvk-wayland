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
VK_ICD_FILENAMES="$PREFIX/share/vulkan/icd.d/panfrost_icd.aarch64.json" \
  vulkaninfo --summary | grep -E "VK_KHR_wayland_surface|VK_KHR_xcb_surface|deviceName"
```
