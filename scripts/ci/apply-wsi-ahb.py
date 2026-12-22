#!/usr/bin/env python3
"""Wire zwp_ahb_buffer_manager_v1 zero-copy AHardwareBuffer Wayland WSI path
into Mesa's src/vulkan/wsi/wsi_common_wayland.c using exact unique anchors.

When a compositor advertises zwp_ahb_buffer_manager_v1 (and not zwp_linux_dmabuf_v1),
e.g. hyprland-android-native on Android vendor Mali-G68 EGL, PanVK allocates
LINEAR AHardwareBuffers, imports their DMA-BUF FD into VkImage, sends the AHB
handle over a Unix socketpair, and passes a real mali-mali.timeline sync_file FD
via zwp_ahb_buffer_manager_v1.set_acquire_fence before wl_surface_attach.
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


AHB_HELPERS = r"""
#if defined(__ANDROID__)
#include <fcntl.h>
#include <dlfcn.h>
#include <sys/socket.h>
#include <android/hardware_buffer.h>
#include "zwp-ahb-buffer-v1-client-protocol.h"
#include "zwp-ahb-buffer-v1-protocol.c"

struct wsi_wl_ahb_api {
   void *lib;
   int (*alloc)(const AHardwareBuffer_Desc *, AHardwareBuffer **);
   void (*release)(AHardwareBuffer *);
   void (*describe)(const AHardwareBuffer *, AHardwareBuffer_Desc *);
   const native_handle_t *(*get_handle)(const AHardwareBuffer *);
   int (*send_handle)(const AHardwareBuffer *, int);
   bool tried;
};

static struct wsi_wl_ahb_api *
wsi_wl_get_ahb_api(void)
{
   static struct wsi_wl_ahb_api api;
   if (!api.tried) {
      api.tried = true;
      api.lib = dlopen("/system/lib64/libandroid.so", RTLD_NOW | RTLD_GLOBAL);
      if (!api.lib)
         api.lib = dlopen("libandroid.so", RTLD_NOW | RTLD_GLOBAL);
      if (api.lib) {
         api.alloc = dlsym(api.lib, "AHardwareBuffer_allocate");
         api.release = dlsym(api.lib, "AHardwareBuffer_release");
         api.describe = dlsym(api.lib, "AHardwareBuffer_describe");
         api.get_handle = dlsym(api.lib, "AHardwareBuffer_getNativeHandle");
         api.send_handle = dlsym(api.lib, "AHardwareBuffer_sendHandleToUnixSocket");
      }
   }
   return (api.alloc && api.release && api.describe && api.get_handle && api.send_handle)
      ? &api : NULL;
}

static uint32_t
wsi_wl_vk_to_drm_format(VkFormat fmt)
{
   switch (fmt) {
   case VK_FORMAT_B8G8R8A8_UNORM:
   case VK_FORMAT_B8G8R8A8_SRGB:
      return DRM_FORMAT_ARGB8888;
   case VK_FORMAT_R8G8B8A8_UNORM:
   case VK_FORMAT_R8G8B8A8_SRGB:
      return DRM_FORMAT_ABGR8888;
   default:
      return DRM_FORMAT_ABGR8888;
   }
}

static uint32_t
wsi_wl_drm_to_ahb_format(uint32_t drm_format)
{
   switch (drm_format) {
   case DRM_FORMAT_ABGR8888:
   case DRM_FORMAT_ARGB8888:
      return AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
   case DRM_FORMAT_XBGR8888:
   case DRM_FORMAT_XRGB8888:
      return AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM;
   default:
      return AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
   }
}

static VkResult
wsi_wl_ahb_create_image(struct wsi_wl_swapchain *chain,
                        struct wsi_wl_image *image,
                        const VkSwapchainCreateInfoKHR *pCreateInfo,
                        const VkAllocationCallbacks *pAllocator)
{
   struct wsi_wl_display *display = chain->wsi_wl_surface->display;
   const struct wsi_device *wsi = chain->base.wsi;
   struct wsi_wl_ahb_api *api = wsi_wl_get_ahb_api();
   if (!api || !display->wl_ahb)
      return VK_ERROR_OUT_OF_HOST_MEMORY;

   const uint32_t drm_fmt = chain->drm_format ? chain->drm_format : wsi_wl_vk_to_drm_format(pCreateInfo->imageFormat);
   const uint32_t ahb_fmt = wsi_wl_drm_to_ahb_format(drm_fmt);
   const AHardwareBuffer_Desc req = {
      .width = chain->extent.width,
      .height = chain->extent.height,
      .layers = 1,
      .format = ahb_fmt,
      .usage = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
               AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
               AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY |
               AHARDWAREBUFFER_USAGE_CPU_READ_RARELY |
               AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY,
   };
   AHardwareBuffer *ahb = NULL;
   if (api->alloc(&req, &ahb) != 0 || !ahb)
      return VK_ERROR_OUT_OF_DEVICE_MEMORY;

   AHardwareBuffer_Desc desc = {0};
   api->describe(ahb, &desc);
   const uint32_t stride_bytes = desc.stride * 4;
   const native_handle_t *nh = api->get_handle(ahb);
   int dmabuf_fd = -1;
   if (nh) {
      off_t min_sz = (off_t)stride_bytes * (off_t)desc.height;
      for (int i = 0; i < nh->numFds; i++) {
         if (lseek(nh->data[i], 0, SEEK_END) >= min_sz) {
            dmabuf_fd = fcntl(nh->data[i], F_DUPFD_CLOEXEC, 0);
            break;
         }
      }
   }
   if (dmabuf_fd < 0) {
      api->release(ahb);
      return VK_ERROR_OUT_OF_DEVICE_MEMORY;
   }

   const VkSubresourceLayout plane_layout = {
      .offset = 0,
      .rowPitch = stride_bytes,
   };
   const VkImageDrmFormatModifierExplicitCreateInfoEXT mod_ci = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
      .drmFormatModifier = DRM_FORMAT_MOD_LINEAR,
      .drmFormatModifierPlaneCount = 1,
      .pPlaneLayouts = &plane_layout,
   };
   const VkExternalMemoryImageCreateInfo ext_ci = {
      .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
      .pNext = &mod_ci,
      .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
   };
   const VkImageCreateInfo img_ci = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .pNext = &ext_ci,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = pCreateInfo->imageFormat,
      .extent = { chain->extent.width, chain->extent.height, 1 },
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
      .usage = pCreateInfo->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      .sharingMode = pCreateInfo->imageSharingMode,
      .queueFamilyIndexCount = pCreateInfo->queueFamilyIndexCount,
      .pQueueFamilyIndices = pCreateInfo->pQueueFamilyIndices,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
   };

   VkResult res = wsi->CreateImage(chain->base.device, &img_ci, pAllocator, &image->base.image);
   if (res != VK_SUCCESS) {
      close(dmabuf_fd);
      api->release(ahb);
      return res;
   }

   VkMemoryRequirements mem_req = {0};
   wsi->GetImageMemoryRequirements(chain->base.device, image->base.image, &mem_req);

   uint32_t mem_type_idx = 0;
   for (uint32_t i = 0; i < wsi->memory_props.memoryTypeCount; i++) {
      if (mem_req.memoryTypeBits & (1u << i)) {
         mem_type_idx = i;
         break;
      }
   }

   const VkImportMemoryFdInfoKHR import_ci = {
      .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
      .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
      .fd = dmabuf_fd,
   };
   const VkMemoryAllocateInfo alloc_ci = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .pNext = &import_ci,
      .allocationSize = mem_req.size,
      .memoryTypeIndex = mem_type_idx,
   };
   res = wsi->AllocateMemory(chain->base.device, &alloc_ci, pAllocator, &image->base.memory);
   if (res != VK_SUCCESS) {
      wsi->DestroyImage(chain->base.device, image->base.image, pAllocator);
      image->base.image = VK_NULL_HANDLE;
      close(dmabuf_fd);
      api->release(ahb);
      return res;
   }

   res = wsi->BindImageMemory(chain->base.device, image->base.image, image->base.memory, 0);
   if (res != VK_SUCCESS) {
      wsi->FreeMemory(chain->base.device, image->base.memory, pAllocator);
      wsi->DestroyImage(chain->base.device, image->base.image, pAllocator);
      image->base.memory = VK_NULL_HANDLE;
      image->base.image = VK_NULL_HANDLE;
      api->release(ahb);
      return res;
   }

   int sv[2] = { -1, -1 };
   if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
      wsi->FreeMemory(chain->base.device, image->base.memory, pAllocator);
      wsi->DestroyImage(chain->base.device, image->base.image, pAllocator);
      api->release(ahb);
      return VK_ERROR_OUT_OF_HOST_MEMORY;
   }
   if (api->send_handle(ahb, sv[1]) != 0) {
      close(sv[0]);
      close(sv[1]);
      wsi->FreeMemory(chain->base.device, image->base.memory, pAllocator);
      wsi->DestroyImage(chain->base.device, image->base.image, pAllocator);
      api->release(ahb);
      return VK_ERROR_OUT_OF_HOST_MEMORY;
   }
   close(sv[1]);

   struct wl_buffer *buffer =
      zwp_ahb_buffer_manager_v1_create_buffer(display->wl_ahb,
                                              chain->extent.width,
                                              chain->extent.height,
                                              drm_fmt,
                                              sv[0]);
   close(sv[0]);
   if (!buffer) {
      wsi->FreeMemory(chain->base.device, image->base.memory, pAllocator);
      wsi->DestroyImage(chain->base.device, image->base.image, pAllocator);
      api->release(ahb);
      return VK_ERROR_OUT_OF_HOST_MEMORY;
   }

   image->ahb = ahb;
   image->base.dma_buf_fd = -1;
   image->base.num_planes = 1;
   image->base.row_pitches[0] = stride_bytes;
   image->base.drm_modifier = DRM_FORMAT_MOD_LINEAR;
   loader_wayland_wrap_buffer(&image->wayland_buffer, buffer);
   return VK_SUCCESS;
}

static void
wsi_wl_ahb_send_fence(struct wsi_wl_swapchain *chain,
                      struct wsi_wl_image *image,
                      uint32_t queue_index)
{
   struct wsi_wl_display *display = chain->wsi_wl_surface->display;
   const struct wsi_device *wsi = chain->base.wsi;
   if (!display->wl_ahb || !wsi->GetSemaphoreFdKHR || !wsi->QueueSubmit2)
      return;

   if (image->ahb_fence_sem == VK_NULL_HANDLE) {
      const VkExportSemaphoreCreateInfo exp_ci = {
         .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
         .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
      };
      const VkSemaphoreCreateInfo sem_ci = {
         .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
         .pNext = &exp_ci,
      };
      if (wsi->CreateSemaphore(chain->base.device, &sem_ci, NULL,
                               &image->ahb_fence_sem) != VK_SUCCESS)
         return;
   }

   VK_FROM_HANDLE(vk_device, vk_dev, chain->base.device);
   if (!vk_dev || !vk_dev->dispatch_table.GetDeviceQueue)
      return;

   VkQueue queue = VK_NULL_HANDLE;
   vk_dev->dispatch_table.GetDeviceQueue(chain->base.device, queue_index, 0, &queue);
   if (queue == VK_NULL_HANDLE)
      return;

   const VkSemaphoreSubmitInfo sig = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = image->ahb_fence_sem,
      .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
   };
   const VkSubmitInfo2 si = {
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .signalSemaphoreInfoCount = 1,
      .pSignalSemaphoreInfos = &sig,
   };
   if (wsi->QueueSubmit2(queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS)
      return;

   const VkSemaphoreGetFdInfoKHR gfi = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
      .semaphore = image->ahb_fence_sem,
      .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
   };
   int sync_fd = -1;
   if (wsi->GetSemaphoreFdKHR(chain->base.device, &gfi, &sync_fd) == VK_SUCCESS && sync_fd >= 0) {
      zwp_ahb_buffer_manager_v1_set_acquire_fence(display->wl_ahb,
                                                  image->wayland_buffer.buffer,
                                                  sync_fd);
      close(sync_fd);
   }
}
#endif
"""


def main(mesa_dir: str) -> None:
    p = Path(mesa_dir) / "src/vulkan/wsi/wsi_common_wayland.c"

    # 1. Include generated protocol right before struct wsi_wl_display
    replace_once(
        p,
        "struct wsi_wl_display {\n",
        "#if defined(__ANDROID__)\n"
        "#include <fcntl.h>\n"
        "#include <dlfcn.h>\n"
        "#include <sys/socket.h>\n"
        "#include <android/hardware_buffer.h>\n"
        "#include \"zwp-ahb-buffer-v1-client-protocol.h\"\n"
        "#include \"zwp-ahb-buffer-v1-protocol.c\"\n"
        "#endif\n"
        "struct wsi_wl_display {\n",
        "include zwp-ahb-buffer-v1 protocol",
    )

    # 1b. Inject AHB helpers right before wsi_wl_image_init where all structs are complete
    helpers_body = AHB_HELPERS.replace('#include <dlfcn.h>\n', '')
    helpers_body = helpers_body.replace('#include <sys/socket.h>\n', '')
    helpers_body = helpers_body.replace('#include <android/hardware_buffer.h>\n', '')
    helpers_body = helpers_body.replace('#include "zwp-ahb-buffer-v1-client-protocol.h"\n', '')
    helpers_body = helpers_body.replace('#include "zwp-ahb-buffer-v1-protocol.c"\n', '')
    replace_once(
        p,
        "static VkResult\nwsi_wl_swapchain_queue_present(",
        helpers_body + "\nstatic VkResult\nwsi_wl_swapchain_queue_present(",
        "inject AHB helpers before wsi_wl_swapchain_queue_present",
    )

    # 2. Add wl_ahb field to wsi_wl_display
    replace_once(
        p,
        "   struct zwp_linux_dmabuf_v1 *wl_dmabuf;\n",
        "   struct zwp_linux_dmabuf_v1 *wl_dmabuf;\n"
        "#if defined(__ANDROID__)\n"
        "   struct zwp_ahb_buffer_manager_v1 *wl_ahb;\n"
        "#endif\n",
        "add wl_ahb to wsi_wl_display",
    )

    # 3. Add ahb + ahb_fence_sem to wsi_wl_image
    replace_once(
        p,
        "   struct wp_linux_drm_syncobj_timeline_v1 *wl_syncobj_timeline[WSI_ES_COUNT];\n",
        "   struct wp_linux_drm_syncobj_timeline_v1 *wl_syncobj_timeline[WSI_ES_COUNT];\n"
        "#if defined(__ANDROID__)\n"
        "   void *ahb;\n"
        "   VkSemaphore ahb_fence_sem;\n"
        "#endif\n",
        "add ahb fields to wsi_wl_image",
    )

    # 4. Add WSI_WL_BUFFER_AHB enum value
    replace_once(
        p,
        "   WSI_WL_BUFFER_SHM_MEMCPY,\n",
        "   WSI_WL_BUFFER_SHM_MEMCPY,\n"
        "#if defined(__ANDROID__)\n"
        "   WSI_WL_BUFFER_AHB,\n"
        "#endif\n",
        "add WSI_WL_BUFFER_AHB enum",
    )

    # 5. Bind zwp_ahb_buffer_manager_v1 in registry_handle_global
    replace_once(
        p,
        "   if (strcmp(interface, wp_presentation_interface.name) == 0) {\n",
        "#if defined(__ANDROID__)\n"
        "   if (strcmp(interface, zwp_ahb_buffer_manager_v1_interface.name) == 0) {\n"
        "      display->wl_ahb =\n"
        "         wl_registry_bind(registry, name, &zwp_ahb_buffer_manager_v1_interface, 1);\n"
        "   }\n"
        "#endif\n"
        "   if (strcmp(interface, wp_presentation_interface.name) == 0) {\n",
        "bind zwp_ahb_buffer_manager_v1",
    )

    # 6. Destroy wl_ahb in wsi_wl_display_finish
    replace_once(
        p,
        "   if (display->wl_dmabuf)\n      zwp_linux_dmabuf_v1_destroy(display->wl_dmabuf);\n",
        "   if (display->wl_dmabuf)\n      zwp_linux_dmabuf_v1_destroy(display->wl_dmabuf);\n"
        "#if defined(__ANDROID__)\n"
        "   if (display->wl_ahb)\n      zwp_ahb_buffer_manager_v1_destroy(display->wl_ahb);\n"
        "#endif\n",
        "destroy wl_ahb",
    )

    # 7. Select WSI_WL_BUFFER_AHB when compositor advertises wl_ahb without wl_dmabuf
    # (runs unconditionally after if (wsi_device->sw) { ... } else { ... } because
    # panvk-kbase sets wsi_device->sw = true when no DRM dmabuf global is present).
    replace_once(
        p,
        "   result = wsi_swapchain_init(wsi_device, &chain->base, device,\n",
        "#if defined(__ANDROID__)\n"
        "   if (wsi_wl_surface->display->wl_ahb && !wsi_wl_surface->display->wl_dmabuf && wsi_wl_get_ahb_api()) {\n"
        "      buffer_type = WSI_WL_BUFFER_AHB;\n"
        "      drm_image_params = (struct wsi_drm_image_params) {\n"
        "         .base.image_type = WSI_IMAGE_TYPE_DRM,\n"
        "      };\n"
        "      image_params = &drm_image_params.base;\n"
        "   }\n"
        "#endif\n"
        "   result = wsi_swapchain_init(wsi_device, &chain->base, device,\n",
        "select WSI_WL_BUFFER_AHB unconditionally",
    )

    # 7b. Disable blit/explicit_sync on AHB swapchain (PanVK renders directly into AHB VkImage).
    replace_once(
        p,
        "   result = wsi_swapchain_init(wsi_device, &chain->base, device,\n"
        "                               pCreateInfo, image_params, pAllocator);\n"
        "   if (result != VK_SUCCESS)\n"
        "      goto fail;\n",
        "   result = wsi_swapchain_init(wsi_device, &chain->base, device,\n"
        "                               pCreateInfo, image_params, pAllocator);\n"
        "   if (result != VK_SUCCESS)\n"
        "      goto fail;\n"
        "#if defined(__ANDROID__)\n"
        "   if (buffer_type == WSI_WL_BUFFER_AHB) {\n"
        "      chain->base.blit.type = WSI_SWAPCHAIN_NO_BLIT;\n"
        "      chain->base.image_info.explicit_sync = false;\n"
        "   }\n"
        "#endif\n",
        "disable blit and explicit_sync on AHB swapchain",
    )

    # 8. Handle WSI_WL_BUFFER_AHB in wsi_wl_image_init
    replace_once(
        p,
        "   result = wsi_create_image(&chain->base, &chain->base.image_info,\n                             &image->base);\n   if (result != VK_SUCCESS)\n      return result;\n",
        "#if defined(__ANDROID__)\n"
        "   if (chain->buffer_type == WSI_WL_BUFFER_AHB) {\n"
        "      result = wsi_wl_ahb_create_image(chain, image, pCreateInfo, pAllocator);\n"
        "      if (result != VK_SUCCESS)\n"
        "         return result;\n"
        "      if (!image->wayland_buffer.buffer)\n"
        "         goto fail_image;\n"
        "      wl_buffer_add_listener(image->wayland_buffer.buffer, &buffer_listener, image);\n"
        "      return VK_SUCCESS;\n"
        "   }\n"
        "#endif\n"
        "   result = wsi_create_image(&chain->base, &chain->base.image_info,\n                             &image->base);\n   if (result != VK_SUCCESS)\n      return result;\n",
        "handle WSI_WL_BUFFER_AHB in wsi_wl_image_init",
    )

    # 9. Send real sync_file acquire fence before wl_surface_attach
    replace_once(
        p,
        "   assert(image_index < chain->base.image_count);\n   wl_surface_attach(wsi_wl_surface->wayland_surface.wrapper,\n",
        "   assert(image_index < chain->base.image_count);\n"
        "#if defined(__ANDROID__)\n"
        "   if (chain->buffer_type == WSI_WL_BUFFER_AHB) {\n"
        "      wsi_wl_ahb_send_fence(chain, &chain->images[image_index], 0);\n"
        "   }\n"
        "#endif\n"
        "   wl_surface_attach(wsi_wl_surface->wayland_surface.wrapper,\n",
        "send AHB acquire fence before wl_surface_attach",
    )


if __name__ == "__main__":
    main(sys.argv[1])
