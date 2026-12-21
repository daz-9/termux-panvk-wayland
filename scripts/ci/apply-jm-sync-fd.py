#!/usr/bin/env python3
"""Apply Valhall JM (pan_arch < 10) sync_file export via SOFT_FENCE_TRIGGER.

Uses exact unique source anchors so it applies cleanly on top of any
prepare-rc5-tree.sh patch limit (including jm-v7-wip).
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


def main(mesa_dir: str) -> None:
    mesa = Path(mesa_dir)

    # 1. kbase_kmod.h
    kh = mesa / "src/panfrost/lib/kmod/kbase_kmod.h"
    replace_once(
        kh,
        "#define BASE_JD_REQ_EXTERNAL_RESOURCES (1u << 8)\n",
        "#define BASE_JD_REQ_EXTERNAL_RESOURCES (1u << 8)\n"
        "#define BASE_JD_REQ_SOFT_JOB           (1u << 9)\n"
        "#define BASE_JD_REQ_SOFT_FENCE_TRIGGER (BASE_JD_REQ_SOFT_JOB | 0x2u)\n"
        "#define BASE_JD_REQ_SOFT_FENCE_WAIT    (BASE_JD_REQ_SOFT_JOB | 0x3u)\n",
        "SOFT_JOB defines",
    )
    replace_once(
        kh,
        "void kbase_kmod_atom_release(struct pan_kmod_dev *dev, uint64_t atom_num);\n",
        "void kbase_kmod_atom_release(struct pan_kmod_dev *dev, uint64_t atom_num);\n"
        "int kbase_kmod_jm_export_sync_file(struct pan_kmod_dev *dev,\n"
        "                                   const uint64_t *atoms,\n"
        "                                   unsigned count);\n",
        "kbase_kmod_jm_export_sync_file decl",
    )

    # 2. kbase_kmod.c
    kc = mesa / "src/panfrost/lib/kmod/kbase_kmod.c"
    replace_once(
        kc,
        "struct kbase_kmod_dev {\n   struct pan_kmod_dev base;\n",
        "struct kbase_kmod_dev {\n   struct pan_kmod_dev base;\n"
        "   simple_mtx_t jm_stream_lock;\n"
        "   int jm_stream_fd;\n",
        "kbase_kmod_dev jm_stream fields",
    )
    replace_once(
        kc,
        "   kbase_dev->kcpu.fence_fd = -1;\n"
        "   simple_mtx_init(&kbase_dev->kcpu.lock, mtx_plain);\n"
        "   simple_mtx_init(&kbase_dev->kcpu_export.lock, mtx_plain);\n",
        "   kbase_dev->kcpu.fence_fd = -1;\n"
        "   simple_mtx_init(&kbase_dev->kcpu.lock, mtx_plain);\n"
        "   simple_mtx_init(&kbase_dev->kcpu_export.lock, mtx_plain);\n"
        "   kbase_dev->jm_stream_fd = -1;\n"
        "   simple_mtx_init(&kbase_dev->jm_stream_lock, mtx_plain);\n",
        "kbase_kmod_dev_create jm_stream init",
    )
    replace_once(
        kc,
        "   simple_mtx_destroy(&kbase_dev->kcpu_export.lock);\n",
        "   simple_mtx_destroy(&kbase_dev->kcpu_export.lock);\n"
        "   if (kbase_dev->jm_stream_fd >= 0) {\n"
        "      close(kbase_dev->jm_stream_fd);\n"
        "      kbase_dev->jm_stream_fd = -1;\n"
        "   }\n"
        "   simple_mtx_destroy(&kbase_dev->jm_stream_lock);\n",
        "kbase_kmod_dev_destroy jm_stream cleanup",
    )
    export_fn = """#ifndef KBASE_IOCTL_STREAM_CREATE
struct kbase_ioctl_stream_create {
   char name[32];
};
#define KBASE_IOCTL_STREAM_CREATE \\
   _IOW(0x80, 24, struct kbase_ioctl_stream_create)
#endif

int
kbase_kmod_jm_export_sync_file(struct pan_kmod_dev *dev,
                               const uint64_t *atoms,
                               unsigned count)
{
   struct kbase_kmod_dev *kd = container_of(dev, struct kbase_kmod_dev, base);
   if (kd->is_csf) {
      errno = ENOTSUP;
      return -1;
   }

   simple_mtx_lock(&kd->jm_stream_lock);
   if (kd->jm_stream_fd < 0) {
      struct kbase_ioctl_stream_create sc = { .name = "panvk_sync" };
      int sfd = ioctl(dev->fd, KBASE_IOCTL_STREAM_CREATE, &sc);
      if (sfd < 0) {
         simple_mtx_unlock(&kd->jm_stream_lock);
         return -1;
      }
      kd->jm_stream_fd = sfd;
   }
   int stream_fd = kd->jm_stream_fd;
   simple_mtx_unlock(&kd->jm_stream_lock);

   /* Keep only currently active (incomplete) atoms as pre-dependencies. */
   uint64_t live[8];
   unsigned nlive = 0;
   simple_mtx_lock(&kd->atoms_lock);
   for (unsigned i = 0; i < count && nlive < ARRAY_SIZE(live); i++) {
      if (!atoms[i])
         continue;
      for (unsigned s = 0; s < KBASE_MAX_ATOMS; s++) {
         if (kd->atoms[s].atom_number == atoms[i] && !kd->atoms[s].completed) {
            bool dup = false;
            for (unsigned j = 0; j < nlive; j++) {
               if (live[j] == atoms[i]) {
                  dup = true;
                  break;
               }
            }
            if (!dup)
               live[nlive++] = atoms[i];
            break;
         }
      }
   }
   simple_mtx_unlock(&kd->atoms_lock);

   /* A JM atom has 2 pre_dep slots; wait on any extras on CPU (rare). */
   for (unsigned i = 2; i < nlive; i++)
      kbase_wait_atom(kd, live[i], -1);

   struct kbase_atom_slot *slot =
      kbase_atom_alloc(kd, NULL, 0, BASE_JD_REQ_SOFT_FENCE_TRIGGER, true);
   if (!slot)
      return -1;

   struct base_fence fence = {
      .basep = {
         .fd = -1,
         .stream_fd = stream_fd,
      },
   };
   struct base_jd_atom atom = {
      .jc = (uintptr_t)&fence,
      .atom_number = (uint8_t)slot->atom_number,
      .core_req = BASE_JD_REQ_SOFT_FENCE_TRIGGER,
   };
   for (unsigned i = 0; i < 2 && i < nlive; i++) {
      atom.pre_dep[i].atom_id = (uint8_t)live[i];
      atom.pre_dep[i].dependency_type = BASE_JD_DEP_TYPE_ORDER;
   }

   struct kbase_ioctl_job_submit sub = {
      .addr = (uintptr_t)&atom,
      .nr_atoms = 1,
      .stride = kd->atom_stride,
   };
   if (ioctl(dev->fd, KBASE_IOCTL_JOB_SUBMIT, &sub) < 0) {
      simple_mtx_lock(&kd->atoms_lock);
      slot->atom_number = 0;
      simple_mtx_unlock(&kd->atoms_lock);
      return -1;
   }

   if (fence.basep.fd < 0)
      errno = ENOENT;
   return fence.basep.fd;
}

const struct pan_kmod_ops kbase_kmod_ops = {
"""
    replace_once(
        kc,
        "const struct pan_kmod_ops kbase_kmod_ops = {\n",
        export_fn,
        "kbase_kmod_jm_export_sync_file impl",
    )

    # 3. panvk_physical_device.c
    pd = mesa / "src/panfrost/vulkan/panvk_physical_device.c"
    replace_once(
        pd,
        "   device->drm_syncobj_type = kbase_cpu_sync_type;\n"
        "   if (pan_arch(device->kmod.dev->props.gpu_id) < 10)\n"
        "      device->drm_syncobj_type.export_sync_file = NULL;\n",
        "   device->drm_syncobj_type = kbase_cpu_sync_type;\n",
        "enable JM export_sync_file",
    )
    replace_once(
        pd,
        "kbase_cpu_sync_export_sync_file(struct vk_device *device,\n"
        "                                struct vk_sync *sync,\n"
        "                                int *sync_file)\n"
        "{\n"
        "   struct kbase_cpu_sync *ks = container_of(sync, struct kbase_cpu_sync, sync);\n"
        "   struct panvk_device *dev = to_panvk_device(device);\n",
        "kbase_cpu_sync_export_sync_file(struct vk_device *device,\n"
        "                                struct vk_sync *sync,\n"
        "                                int *sync_file)\n"
        "{\n"
        "   struct kbase_cpu_sync *ks = container_of(sync, struct kbase_cpu_sync, sync);\n"
        "   struct panvk_device *dev = to_panvk_device(device);\n"
        "   struct panvk_physical_device *phys_dev = to_panvk_physical_device(device->physical);\n"
        "   const bool is_jm = pan_arch(phys_dev->kmod.dev->props.gpu_id) < 10;\n",
        "is_jm flag in export_sync_file",
    )
    replace_once(
        pd,
        "      for (unsigned i = 0; i < PANVK_KBASE_SYNC_TARGET_COUNT; i++) {\n"
        "         if (!ks->targets[i])\n"
        "            continue;\n"
        "         if (!ks->target_addrs[i]) {\n",
        "      for (unsigned i = 0; i < PANVK_KBASE_SYNC_TARGET_COUNT; i++) {\n"
        "         if (!ks->targets[i])\n"
        "            continue;\n"
        "         if (is_jm) {\n"
        "            vals[count++] = ks->targets[i];\n"
        "            continue;\n"
        "         }\n"
        "         if (!ks->target_addrs[i]) {\n",
        "collect JM atom targets",
    )
    replace_once(
        pd,
        "   if (count == UINT32_MAX) {\n"
        "      result = kbase_cpu_sync_wait_one(device, ks, VK_SYNC_WAIT_COMPLETE,\n",
        "   if (is_jm) {\n"
        "      fd = kbase_kmod_jm_export_sync_file(dev->kmod.dev, vals, count);\n"
        "      goto out;\n"
        "   }\n"
        "\n"
        "   if (count == UINT32_MAX) {\n"
        "      result = kbase_cpu_sync_wait_one(device, ks, VK_SYNC_WAIT_COMPLETE,\n",
        "dispatch to kbase_kmod_jm_export_sync_file",
    )


if __name__ == "__main__":
    main(sys.argv[1])
