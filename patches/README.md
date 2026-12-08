# Patches

Patches are applied in lexical order (`patch -p1`) during GitHub Actions cross-compilation:

- `panvk/` — Patches applied to `zenithblue-oss/panvk-kbase-android` (e.g. Android/Bionic Wayland WSI fixes).
- `wlroots/` — Patches applied to `wlroots 0.20.x` (`termuxgui` backend, Vulkan `AHardwareBuffer` swapchain, `linux-dmabuf-v1`).
- `sway/` — Termux compatibility patches for `sway`.
