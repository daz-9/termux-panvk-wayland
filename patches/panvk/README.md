# Local `panvk` Patches (`patches/panvk/`)

Applied by `.github/workflows/build-panvk-wayland.yml` on top of `zenithblue-oss/panvk-kbase-android` (`panvk-kbase-v26.3.1`) after `scripts/prepare-rc5-tree.sh`.

| Patch | Purpose | Source / Status |
| :--- | :--- | :--- |
| [`0001-jm-v9-sync-file-export.patch`](0001-jm-v9-sync-file-export.patch) | Enables real kernel `sync_file` export on Valhall JM (`pan_arch < 10`, Mali-G68 / `kbase 11.35`, atom stride `56`) via `KBASE_IOCTL_STREAM_CREATE` + `BASE_JD_REQ_SOFT_FENCE_TRIGGER`. Removes the `export_sync_file = NULL` override in `panvk_physical_device.c`. | Local (live-verified on Exynos 1380 `/dev/mali0`; pending CI runtime test) |
| [`0002-kbase-close-imported-sync-files.patch`](0002-kbase-close-imported-sync-files.patch) | Closes imported `sync_file` FDs on payload retirement (reset, signal, replacement, completion), preserves ownership during active waits, retains timed-out waiters, and switches `dup()` → `fcntl(F_DUPFD_CLOEXEC)`. | Backported from [`zenithblue-oss/panvk-kbase-android#66`](https://github.com/zenithblue-oss/panvk-kbase-android/pull/66) (`hazerbvisor`, related fix by `The412Banner/droiddeck-nonadreno-drivers`) |

See [`docs/JM_V9_SYNC_FD.md`](../../docs/JM_V9_SYNC_FD.md) for the full technical notes, device probe results, and upstream PR/issue tracking.
