#include "bullet_world_guard.h"

#include "cpu.h"
#include "elf_loader.h"
#include "log.h"
#include "memory.h"

#include <cstdint>

namespace bullet_world_guard {
namespace {

u32 g_fn_remove_col_obj = 0;
thread_local bool g_in_cleanup_remove = false;

bool access_collision_objects(u32 world, u32*& data_out, std::int32_t& size_out) {
    data_out = nullptr;
    size_out = 0;
    if (!world || !mem::range_mapped(world + kColObjectsSizeOffset, 12)) return false;
    const auto size = static_cast<std::int32_t>(mem::r32(world + kColObjectsSizeOffset));
    const auto cap = static_cast<std::int32_t>(mem::r32(world + kColObjectsCapOffset));
    const u32 data_va = mem::r32(world + kColObjectsDataOffset);
    if (size <= 0 || size > kMaxSaneCollisionObjects || cap < size) return false;
    if (!data_va || !mem::range_mapped(data_va, static_cast<u32>(size) * 4u)) return false;
    data_out = mem::ptr<u32>(data_va);
    size_out = size;
    return data_out != nullptr;
}

u32 read_broadphase_handle(u32 col_obj) {
    if (!col_obj || !mem::range_mapped(col_obj + kColObjBroadphaseHandleOffset, 4)) return 0;
    return mem::r32(col_obj + kColObjBroadphaseHandleOffset);
}

void on_add_collision_object(cpu::Ctx& c) {
    const u32 world = c.arg(0);
    const u32 col_obj = c.arg(1);
    if (!world || !col_obj) return;

    u32* data = nullptr;
    std::int32_t size = 0;
    const bool have_array = access_collision_objects(world, data, size);
    const std::int32_t existing_count = have_array ? count_occurrences(data, size, col_obj) : 0;
    const u32 existing_handle = read_broadphase_handle(col_obj);
    if (existing_count == 0 && existing_handle == 0) return;

    const u32 lr = c.lr();
    LOGW("physics guard: duplicate btCollisionWorld::addCollisionObject(world=0x%x, colObj=0x%x, "
         "existing=%d, handle=0x%x, group=0x%x, mask=0x%x, caller=%s)",
         world, col_obj, existing_count, existing_handle, c.arg(2), c.arg(3), cpu::symbolize(lr).c_str());

    if (g_fn_remove_col_obj && !g_in_cleanup_remove) {
        g_in_cleanup_remove = true;
        cpu::call(g_fn_remove_col_obj, {world, col_obj});
        g_in_cleanup_remove = false;
    }

    // Ensure zero stale copies remain before Bullet's addCollisionObject appends the new registration.
    if (access_collision_objects(world, data, size)) {
        const std::int32_t extra = remove_all_occurrences(data, size, col_obj);
        if (extra > 0) {
            mem::w32(world + kColObjectsSizeOffset, static_cast<u32>(size));
        }
    }
}

void on_remove_collision_object(cpu::Ctx& c) {
    const u32 world = c.arg(0);
    const u32 col_obj = c.arg(1);
    if (!world || !col_obj) return;

    u32* data = nullptr;
    std::int32_t size = 0;
    if (!access_collision_objects(world, data, size)) return;

    const std::int32_t extra = remove_extra_occurrences(data, size, col_obj);
    if (extra > 0) {
        mem::w32(world + kColObjectsSizeOffset, static_cast<u32>(size));
        LOGW("physics guard: stripped %d duplicate m_collisionObjects entry(s) for colObj=0x%x in "
             "removeCollisionObject (caller=%s)",
             extra, col_obj, cpu::symbolize(c.lr()).c_str());
    }
}

void on_update_aabbs(cpu::Ctx& c) {
    const u32 world = c.arg(0);
    u32* data = nullptr;
    std::int32_t size = 0;
    if (!access_collision_objects(world, data, size)) return;

    const std::int32_t orig_size = size;
    const std::int32_t pruned = prune_invalid_entries(
        data, size,
        [](u32 col_obj) { return read_broadphase_handle(col_obj) != 0; },
        [orig_size](std::int32_t idx, u32 col_obj) {
            LOGW("physics guard: pruned colObj=0x%x with null broadphase handle at m_collisionObjects[%d/%d] "
                 "before btCollisionWorld::updateAabbs",
                 col_obj, idx, orig_size);
        });
    if (pruned > 0) {
        mem::w32(world + kColObjectsSizeOffset, static_cast<u32>(size));
    }
}

}  // namespace

void install() {
    const u32 fn_add = elf::find("_ZN16btCollisionWorld18addCollisionObjectEP17btCollisionObjectii");
    const u32 fn_remove = elf::find("_ZN16btCollisionWorld21removeCollisionObjectEP17btCollisionObject");
    const u32 fn_update = elf::find("_ZN16btCollisionWorld11updateAabbsEv");
    g_fn_remove_col_obj = fn_remove;

    const bool ok_add = fn_add && cpu::hook_entry(fn_add, "btCollisionWorld::addCollisionObject", on_add_collision_object);
    const bool ok_remove =
        fn_remove && cpu::hook_entry(fn_remove, "btCollisionWorld::removeCollisionObject", on_remove_collision_object);
    const bool ok_update = fn_update && cpu::hook_entry(fn_update, "btCollisionWorld::updateAabbs", on_update_aabbs);

    if (ok_add && ok_remove && ok_update) {
        LOGI("physics guard: Bullet collision-world duplicate/null-proxy protection active");
    } else {
        LOGW("physics guard: Bullet collision-world hooks incomplete (add=%d remove=%d update=%d)", ok_add ? 1 : 0,
             ok_remove ? 1 : 0, ok_update ? 1 : 0);
    }
}

}  // namespace bullet_world_guard
