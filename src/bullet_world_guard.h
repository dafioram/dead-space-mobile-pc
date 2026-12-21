#pragma once

#include <cstdint>

namespace bullet_world_guard {

// Verified libDeadSpace.so (ARMv7) Bullet struct offsets:
//   btCollisionWorld:
//     m_collisionObjects.m_size      +0x08  (int32_t)
//     m_collisionObjects.m_capacity  +0x0c  (int32_t)
//     m_collisionObjects.m_data      +0x10  (btCollisionObject**)
//   btCollisionObject:
//     m_broadphaseHandle             +0xbc  (btBroadphaseProxy*)
inline constexpr std::uint32_t kColObjectsSizeOffset = 0x08u;
inline constexpr std::uint32_t kColObjectsCapOffset = 0x0cu;
inline constexpr std::uint32_t kColObjectsDataOffset = 0x10u;
inline constexpr std::uint32_t kColObjBroadphaseHandleOffset = 0xbcu;
inline constexpr std::int32_t kMaxSaneCollisionObjects = 65536;

inline std::int32_t count_occurrences(const std::uint32_t* data, std::int32_t size, std::uint32_t target) {
    if (!data || size <= 0) return 0;
    std::int32_t count = 0;
    for (std::int32_t i = 0; i < size; ++i) {
        if (data[i] == target) ++count;
    }
    return count;
}

inline bool contains_object(const std::uint32_t* data, std::int32_t size, std::uint32_t target) {
    return count_occurrences(data, size, target) > 0;
}

// Swap-removes every occurrence of `target` from Bullet's unordered m_collisionObjects array.
inline std::int32_t remove_all_occurrences(std::uint32_t* data, std::int32_t& size, std::uint32_t target) {
    if (!data || size <= 0) return 0;
    std::int32_t removed = 0;
    std::int32_t i = 0;
    while (i < size) {
        if (data[i] == target) {
            data[i] = data[size - 1];
            --size;
            ++removed;
        } else {
            ++i;
        }
    }
    return removed;
}

// Removes duplicate occurrences of `target`, keeping at most the first entry so Bullet's own
// single-match btAlignedObjectArray::remove() leaves zero copies behind.
inline std::int32_t remove_extra_occurrences(std::uint32_t* data, std::int32_t& size, std::uint32_t target) {
    if (!data || size <= 1) return 0;
    bool kept_first = false;
    std::int32_t removed = 0;
    std::int32_t i = 0;
    while (i < size) {
        if (data[i] == target) {
            if (!kept_first) {
                kept_first = true;
                ++i;
            } else {
                data[i] = data[size - 1];
                --size;
                ++removed;
            }
        } else {
            ++i;
        }
    }
    return removed;
}

// Swap-removes any entry in m_collisionObjects that fails `is_valid(col_obj)`, invoking
// `on_pruned(index, col_obj)` before removal so callers can log diagnostics.
template <class IsValidFn, class OnPrunedFn>
inline std::int32_t prune_invalid_entries(std::uint32_t* data, std::int32_t& size, IsValidFn&& is_valid,
                                          OnPrunedFn&& on_pruned) {
    if (!data || size <= 0) return 0;
    std::int32_t pruned = 0;
    std::int32_t i = 0;
    while (i < size) {
        const std::uint32_t col_obj = data[i];
        if (!is_valid(col_obj)) {
            on_pruned(i, col_obj);
            data[i] = data[size - 1];
            --size;
            ++pruned;
        } else {
            ++i;
        }
    }
    return pruned;
}

// Installs Bullet btCollisionWorld invariant hooks (addCollisionObject / removeCollisionObject / updateAabbs).
void install();

}  // namespace bullet_world_guard
