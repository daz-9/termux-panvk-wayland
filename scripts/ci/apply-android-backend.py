#!/usr/bin/env python3
"""Wire the Android ANativeWindow + ASurfaceTransaction backend into wlroots
and add libsway_android.so target to sway/meson.build using exact anchors.
"""
import sys
from pathlib import Path


def replace_once(path: Path, old: str, new: str, label: str) -> None:
    text = path.read_text()
    count = text.count(old)
    if count != 1:
        raise RuntimeError(f"{path}: anchor '{label}' matched {count} times (expected 1)")
    path.write_text(text.replace(old, new, 1))
    print(f"[+] {path.name}: applied {label}")


def patch_wlroots(root: Path) -> None:
    # 1. backend/backend.c
    bc = root / "backend/backend.c"
    replace_once(
        bc,
        "#if WLR_HAS_TERMUXGUI_BACKEND\n#include <wlr/backend/termuxgui.h>\n#endif\n",
        "#if WLR_HAS_TERMUXGUI_BACKEND\n#include <wlr/backend/termuxgui.h>\n#endif\n\n"
        "#if WLR_HAS_ANDROID_BACKEND\n#include <wlr/backend/android.h>\n#endif\n",
        "include wlr/backend/android.h",
    )
    replace_once(
        bc,
        "static struct wlr_backend *attempt_tgui_backend(struct wl_event_loop *loop) {\n",
        "static struct wlr_backend *attempt_android_backend(struct wl_event_loop *loop) {\n"
        "#if WLR_HAS_ANDROID_BACKEND\n"
        "\tstruct wlr_backend *backend = wlr_android_backend_create(loop);\n"
        "\tif (backend == NULL) {\n"
        "\t\treturn NULL;\n"
        "\t}\n"
        "\tsize_t outputs = parse_outputs_env(\"WLR_ANDROID_OUTPUTS\");\n"
        "\tif (outputs == 0) {\n"
        "\t\toutputs = 1;\n"
        "\t}\n"
        "\tfor (size_t i = 0; i < outputs; ++i) {\n"
        "\t\twlr_android_output_create(backend);\n"
        "\t}\n"
        "\treturn backend;\n"
        "#else\n"
        "\twlr_log(WLR_ERROR, \"Cannot create Android backend: disabled at compile-time\");\n"
        "\treturn NULL;\n"
        "#endif\n"
        "}\n\n"
        "static struct wlr_backend *attempt_tgui_backend(struct wl_event_loop *loop) {\n",
        "attempt_android_backend",
    )
    replace_once(
        bc,
        "\t} else if (strcmp(name, \"tgui\") == 0) {\n\t\tbackend = attempt_tgui_backend(loop);\n",
        "\t} else if (strcmp(name, \"tgui\") == 0) {\n\t\tbackend = attempt_tgui_backend(loop);\n"
        "\t} else if (strcmp(name, \"android\") == 0) {\n\t\tbackend = attempt_android_backend(loop);\n",
        "dispatch android backend by name",
    )

    # 2. meson files
    replace_once(
        root / "backend/meson.build",
        "all_backends = ['drm', 'libinput', 'x11', 'termuxgui']\n",
        "all_backends = ['drm', 'libinput', 'x11', 'termuxgui', 'android']\n",
        "all_backends += android",
    )
    replace_once(
        root / "include/meson.build",
        "if not features.get('termuxgui-backend')\n\texclude_files += 'backend/termuxgui.h'\nendif\n",
        "if not features.get('termuxgui-backend')\n\texclude_files += 'backend/termuxgui.h'\nendif\n"
        "if not features.get('android-backend')\n\texclude_files += 'backend/android.h'\nendif\n",
        "exclude backend/android.h when disabled",
    )
    replace_once(
        root / "include/wlr/config.h.in",
        "#mesondefine WLR_HAS_TERMUXGUI_BACKEND\n",
        "#mesondefine WLR_HAS_TERMUXGUI_BACKEND\n#mesondefine WLR_HAS_ANDROID_BACKEND\n",
        "WLR_HAS_ANDROID_BACKEND",
    )
    replace_once(
        root / "meson.build",
        "\t'termuxgui-backend': false,\n",
        "\t'termuxgui-backend': false,\n\t'android-backend': false,\n",
        "android-backend feature flag",
    )
    replace_once(
        root / "meson.options",
        "choices: ['auto', 'drm', 'libinput', 'x11', 'termuxgui']",
        "choices: ['auto', 'drm', 'libinput', 'x11', 'termuxgui', 'android']",
        "meson.options android choice",
    )

    # 3. render/allocator/allocator.c
    ac = root / "render/allocator/allocator.c"
    replace_once(
        ac,
        "#if WLR_HAS_TERMUXGUI_BACKEND\n#include \"backend/multi.h\"\n#include \"backend/termuxgui.h\"\n#endif\n",
        "#if WLR_HAS_TERMUXGUI_BACKEND\n#include \"backend/multi.h\"\n#include \"backend/termuxgui.h\"\n#endif\n"
        "#if WLR_HAS_ANDROID_BACKEND\n#include \"backend/multi.h\"\n#include \"backend/android.h\"\n#endif\n",
        "include backend/android.h in allocator.c",
    )
    replace_once(
        ac,
        "\tif (wlr_backend_is_tgui(backend)) {\n"
        "\t\tstruct wlr_tgui_backend *tgui_backend = tgui_backend_from_backend(backend);\n"
        "\t\t*allocator = wlr_tgui_backend_get_allocator(tgui_backend);\n"
        "\t}\n",
        "\tif (wlr_backend_is_tgui(backend)) {\n"
        "\t\tstruct wlr_tgui_backend *tgui_backend = tgui_backend_from_backend(backend);\n"
        "\t\t*allocator = wlr_tgui_backend_get_allocator(tgui_backend);\n"
        "\t}\n"
        "#if WLR_HAS_ANDROID_BACKEND\n"
        "\tif (wlr_backend_is_android(backend)) {\n"
        "\t\tstruct wlr_android_backend *android_backend = android_backend_from_backend(backend);\n"
        "\t\t*allocator = wlr_android_backend_get_allocator(android_backend);\n"
        "\t}\n"
        "#endif\n",
        "android backend allocator hook",
    )

    # 4. render/vulkan/renderer.c: attach acquire fence to AHB buffers for android backend
    vc = root / "render/vulkan/renderer.c"
    replace_once(
        vc,
        "#if WLR_HAS_TERMUXGUI_BACKEND\n#include <wlr/backend/termuxgui.h>\n#endif\n",
        "#if WLR_HAS_TERMUXGUI_BACKEND\n#include <wlr/backend/termuxgui.h>\n#endif\n"
        "#if WLR_HAS_ANDROID_BACKEND\n#include <wlr/backend/android.h>\n#include <wlr/render/allocator.h>\n#endif\n",
        "include backend/android.h in vulkan renderer",
    )
    replace_once(
        vc,
        "bool vulkan_sync_render_pass_release(struct wlr_vk_renderer *renderer,\n",
        "#if WLR_HAS_ANDROID_BACKEND\n"
        "static int android_export_sync_file(struct wlr_vk_renderer *renderer,\n"
        "\t\tstruct wlr_vk_command_buffer *cb) {\n"
        "\tstruct wlr_vk_device *dev = renderer->dev;\n"
        "\tif (dev->api.vkQueueSubmit2KHR == NULL || dev->api.vkGetSemaphoreFdKHR == NULL ||\n"
        "\t\t\t!dev->sync_file_import_export) {\n"
        "\t\treturn -1;\n"
        "\t}\n"
        "\tstatic VkDevice cached_dev = VK_NULL_HANDLE;\n"
        "\tstatic VkSemaphore cached_sem = VK_NULL_HANDLE;\n"
        "\tif (cached_dev != dev->dev || cached_sem == VK_NULL_HANDLE) {\n"
        "\t\tconst VkExportSemaphoreCreateInfo exp_info = {\n"
        "\t\t\t.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,\n"
        "\t\t\t.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,\n"
        "\t\t};\n"
        "\t\tconst VkSemaphoreCreateInfo sem_info = {\n"
        "\t\t\t.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,\n"
        "\t\t\t.pNext = &exp_info,\n"
        "\t\t};\n"
        "\t\tVkSemaphore sem = VK_NULL_HANDLE;\n"
        "\t\tif (vkCreateSemaphore(dev->dev, &sem_info, NULL, &sem) != VK_SUCCESS) {\n"
        "\t\t\treturn -1;\n"
        "\t\t}\n"
        "\t\tcached_dev = dev->dev;\n"
        "\t\tcached_sem = sem;\n"
        "\t}\n"
        "\tconst VkSemaphoreSubmitInfo wait_info = {\n"
        "\t\t.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,\n"
        "\t\t.semaphore = renderer->timeline_semaphore,\n"
        "\t\t.value = cb->timeline_point,\n"
        "\t\t.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,\n"
        "\t};\n"
        "\tconst VkSemaphoreSubmitInfo sig_info = {\n"
        "\t\t.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,\n"
        "\t\t.semaphore = cached_sem,\n"
        "\t\t.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,\n"
        "\t};\n"
        "\tconst VkSubmitInfo2 submit_info = {\n"
        "\t\t.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,\n"
        "\t\t.waitSemaphoreInfoCount = 1,\n"
        "\t\t.pWaitSemaphoreInfos = &wait_info,\n"
        "\t\t.signalSemaphoreInfoCount = 1,\n"
        "\t\t.pSignalSemaphoreInfos = &sig_info,\n"
        "\t};\n"
        "\tif (dev->api.vkQueueSubmit2KHR(dev->queue, 1, &submit_info, VK_NULL_HANDLE) != VK_SUCCESS) {\n"
        "\t\treturn -1;\n"
        "\t}\n"
        "\tconst VkSemaphoreGetFdInfoKHR get_fd = {\n"
        "\t\t.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,\n"
        "\t\t.semaphore = cached_sem,\n"
        "\t\t.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,\n"
        "\t};\n"
        "\tint sync_fd = -1;\n"
        "\tif (dev->api.vkGetSemaphoreFdKHR(dev->dev, &get_fd, &sync_fd) != VK_SUCCESS) {\n"
        "\t\treturn -1;\n"
        "\t}\n"
        "\treturn sync_fd;\n"
        "}\n"
        "#endif\n\n"
        "bool vulkan_sync_render_pass_release(struct wlr_vk_renderer *renderer,\n",
        "android_export_sync_file helper",
    )
    replace_once(
        vc,
        "\tif (!renderer->dev->implicit_sync_interop && pass->signal_timeline == NULL) {\n"
        "#if WLR_HAS_TERMUXGUI_BACKEND\n"
        "\t\tif (wlr_tgui_buffer_is_tgui(pass->render_buffer->wlr_buffer)) {\n"
        "\t\t\tint fence = tgui_async_wait_fence(renderer, cb);\n"
        "\t\t\tif (fence >= 0) {\n"
        "\t\t\t\twlr_tgui_buffer_set_acquire_fence(\n"
        "\t\t\t\t\tpass->render_buffer->wlr_buffer, fence);\n"
        "\t\t\t\treturn true;\n"
        "\t\t\t}\n"
        "\t\t}\n"
        "#endif\n",
        "\tif (!renderer->dev->implicit_sync_interop && pass->signal_timeline == NULL) {\n"
        "#if WLR_HAS_TERMUXGUI_BACKEND\n"
        "\t\tif (wlr_tgui_buffer_is_tgui(pass->render_buffer->wlr_buffer)) {\n"
        "\t\t\tint fence = tgui_async_wait_fence(renderer, cb);\n"
        "\t\t\tif (fence >= 0) {\n"
        "\t\t\t\twlr_tgui_buffer_set_acquire_fence(\n"
        "\t\t\t\t\tpass->render_buffer->wlr_buffer, fence);\n"
        "\t\t\t\treturn true;\n"
        "\t\t\t}\n"
        "\t\t}\n"
        "#endif\n"
        "#if WLR_HAS_ANDROID_BACKEND\n"
        "\t\tif (wlr_ahb_buffer_get_ahb(pass->render_buffer->wlr_buffer) != NULL) {\n"
        "\t\t\tint fence = android_export_sync_file(renderer, cb);\n"
        "#if WLR_HAS_TERMUXGUI_BACKEND\n"
        "\t\t\tif (fence < 0) {\n"
        "\t\t\t\tfence = tgui_async_wait_fence(renderer, cb);\n"
        "\t\t\t}\n"
        "#endif\n"
        "\t\t\tif (fence >= 0) {\n"
        "\t\t\t\twlr_android_buffer_set_acquire_fence(\n"
        "\t\t\t\t\tpass->render_buffer->wlr_buffer, fence);\n"
        "\t\t\t\treturn true;\n"
        "\t\t\t}\n"
        "\t\t}\n"
        "#endif\n",
        "android direct sync_file acquire fence hook",
    )
    replace_once(
        vc,
        "#if WLR_HAS_TERMUXGUI_BACKEND\n"
        "\tif (sync_file_fd >= 0) {\n"
        "\t\tint tgui_fd = dup(sync_file_fd);\n"
        "\t\tif (tgui_fd >= 0) {\n"
        "\t\t\twlr_tgui_buffer_set_acquire_fence(pass->render_buffer->wlr_buffer, tgui_fd);\n"
        "\t\t}\n"
        "\t}\n"
        "#endif\n",
        "#if WLR_HAS_TERMUXGUI_BACKEND\n"
        "\tif (sync_file_fd >= 0) {\n"
        "\t\tint tgui_fd = dup(sync_file_fd);\n"
        "\t\tif (tgui_fd >= 0) {\n"
        "\t\t\twlr_tgui_buffer_set_acquire_fence(pass->render_buffer->wlr_buffer, tgui_fd);\n"
        "\t\t}\n"
        "\t}\n"
        "#endif\n"
        "#if WLR_HAS_ANDROID_BACKEND\n"
        "\tif (sync_file_fd >= 0 && wlr_ahb_buffer_get_ahb(pass->render_buffer->wlr_buffer) != NULL) {\n"
        "\t\tint afd = dup(sync_file_fd);\n"
        "\t\tif (afd >= 0) {\n"
        "\t\t\twlr_android_buffer_set_acquire_fence(pass->render_buffer->wlr_buffer, afd);\n"
        "\t\t}\n"
        "\t}\n"
        "#endif\n",
        "android sync_file acquire fence hook",
    )


def patch_sway(root: Path) -> None:
    sm = root / "sway/meson.build"
    replace_once(
        sm,
        "executable(\n"
        "\t'sway',\n"
        "\tsway_sources + wl_protos_src,\n"
        "\tinclude_directories: [sway_inc],\n"
        "\tdependencies: sway_deps,\n"
        "\tlink_with: [lib_sway_common],\n"
        "\tinstall: true\n"
        ")\n",
        "executable(\n"
        "\t'sway',\n"
        "\tsway_sources + wl_protos_src,\n"
        "\tinclude_directories: [sway_inc],\n"
        "\tdependencies: sway_deps,\n"
        "\tlink_with: [lib_sway_common],\n"
        "\tinstall: true\n"
        ")\n\n"
        "shared_library(\n"
        "\t'sway_android',\n"
        "\tsway_sources + wl_protos_src,\n"
        "\tinclude_directories: [sway_inc],\n"
        "\tdependencies: sway_deps,\n"
        "\tlink_with: [lib_sway_common],\n"
        "\tinstall: true\n"
        ")\n",
        "libsway_android.so shared_library target",
    )


if __name__ == "__main__":
    mode, path = sys.argv[1], Path(sys.argv[2])
    if mode == "wlroots":
        patch_wlroots(path)
    elif mode == "sway":
        patch_sway(path)
    else:
        raise ValueError(f"unknown mode: {mode}")
