#include "bullet_world_guard.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace bullet_world_guard;

int main() {
    // 1. count_occurrences / contains_object
    {
        std::uint32_t arr[] = {0x100u, 0x200u, 0x100u, 0x300u};
        assert(count_occurrences(arr, 4, 0x100u) == 2);
        assert(count_occurrences(arr, 4, 0x200u) == 1);
        assert(count_occurrences(arr, 4, 0x400u) == 0);
        assert(contains_object(arr, 4, 0x300u));
        assert(!contains_object(arr, 4, 0x999u));
        assert(count_occurrences(nullptr, 4, 0x100u) == 0);
        assert(count_occurrences(arr, 0, 0x100u) == 0);
    }

    // 2. remove_all_occurrences strips every copy (including back-to-back and tail)
    {
        std::uint32_t arr[] = {0x10u, 0x20u, 0x10u, 0x30u, 0x10u};
        std::int32_t size = 5;
        const std::int32_t removed = remove_all_occurrences(arr, size, 0x10u);
        assert(removed == 3);
        assert(size == 2);
        assert(!contains_object(arr, size, 0x10u));
        assert(contains_object(arr, size, 0x20u));
        assert(contains_object(arr, size, 0x30u));
    }

    // 3. remove_extra_occurrences leaves exactly one copy for Bullet's single-match remove
    {
        std::uint32_t arr[] = {0x10u, 0x20u, 0x20u, 0x30u, 0x20u};
        std::int32_t size = 5;
        const std::int32_t removed = remove_extra_occurrences(arr, size, 0x20u);
        assert(removed == 2);
        assert(size == 3);
        assert(count_occurrences(arr, size, 0x20u) == 1);
        assert(contains_object(arr, size, 0x10u));
        assert(contains_object(arr, size, 0x30u));
    }

    // 4. remove_extra_occurrences is a no-op when object appears 0 or 1 times
    {
        std::uint32_t arr[] = {0x10u, 0x20u, 0x30u};
        std::int32_t size = 3;
        assert(remove_extra_occurrences(arr, size, 0x20u) == 0);
        assert(size == 3);
        assert(remove_extra_occurrences(arr, size, 0x99u) == 0);
        assert(size == 3);
    }

    // 5. prune_invalid_entries removes null and null-proxy entries (including consecutive/tail)
    {
        std::uint32_t arr[] = {0x11u, 0x00u, 0x22u, 0xbad1u, 0xbad2u};
        std::int32_t size = 5;
        std::vector<std::uint32_t> pruned_objs;
        const std::int32_t pruned = prune_invalid_entries(
            arr, size,
            [](std::uint32_t obj) { return obj != 0u && obj != 0xbad1u && obj != 0xbad2u; },
            [&](std::int32_t, std::uint32_t obj) { pruned_objs.push_back(obj); });
        assert(pruned == 3);
        assert(size == 2);
        assert(pruned_objs.size() == 3);
        assert(contains_object(arr, size, 0x11u));
        assert(contains_object(arr, size, 0x22u));
        assert(!contains_object(arr, size, 0x00u));
        assert(!contains_object(arr, size, 0xbad1u));
        assert(!contains_object(arr, size, 0xbad2u));
    }

    // 6. prune_invalid_entries handles empty or all-invalid arrays safely
    {
        std::uint32_t arr[] = {0u, 0u};
        std::int32_t size = 2;
        const std::int32_t pruned = prune_invalid_entries(
            arr, size, [](std::uint32_t) { return false; }, [](std::int32_t, std::uint32_t) {});
        assert(pruned == 2);
        assert(size == 0);
    }

    std::printf("bullet_world_guard_tests: all tests passed\n");
    return 0;
}
