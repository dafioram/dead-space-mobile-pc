#pragma once

#include <algorithm>
#include <cstddef>

namespace render::stream_ring {

// Pure, GL-free ring-buffer offset allocator for streaming VBO/IBO uploads.
// Appends consecutive draws into disjoint regions of a fixed-size GPU buffer
// and only requests a single buffer orphan when wrapping or growing, avoiding
// tens of thousands of per-draw glBufferData() reallocations per second at
// high frame rates.
struct Allocation {
    std::size_t offset = 0;    // byte offset in the GPU buffer for this draw
    std::size_t capacity = 0;  // required GPU buffer size after this call
    bool orphan = false;       // true on first use, wrap, or capacity growth
    bool resized = false;      // true if capacity grew (or first allocation)
};

class Ring {
public:
    Ring(std::size_t initial_capacity, std::size_t alignment)
        : capacity_(std::max<std::size_t>(initial_capacity, std::max<std::size_t>(alignment, 1))),
          alignment_(std::max<std::size_t>(alignment, 1)) {}

    std::size_t capacity() const { return capacity_; }
    std::size_t offset() const { return offset_; }
    std::size_t alignment() const { return alignment_; }
    bool initialized() const { return initialized_; }

    void reset() {
        offset_ = 0;
        initialized_ = false;
    }

    Allocation allocate(std::size_t bytes) {
        if (bytes == 0) {
            return {offset_, capacity_, false, false};
        }
        if (!initialized_) {
            initialized_ = true;
            if (bytes > capacity_) {
                capacity_ = grow_capacity(capacity_, bytes, alignment_);
            }
            offset_ = bytes;
            return {0, capacity_, true, true};
        }
        const std::size_t aligned = align_up(offset_, alignment_);
        if (bytes > capacity_) {
            capacity_ = grow_capacity(capacity_, bytes, alignment_);
            offset_ = bytes;
            return {0, capacity_, true, true};
        }
        if (aligned + bytes > capacity_) {
            offset_ = bytes;
            return {0, capacity_, true, false};
        }
        offset_ = aligned + bytes;
        return {aligned, capacity_, false, false};
    }

    static std::size_t align_up(std::size_t value, std::size_t alignment) {
        if (alignment <= 1) return value;
        const std::size_t rem = value % alignment;
        return rem == 0 ? value : value + (alignment - rem);
    }

private:
    static std::size_t grow_capacity(std::size_t current, std::size_t needed, std::size_t alignment) {
        std::size_t cap = std::max<std::size_t>(current, alignment);
        while (cap < needed) {
            cap = cap > (static_cast<std::size_t>(-1) / 2) ? needed : cap * 2;
        }
        return align_up(cap, alignment);
    }

    std::size_t capacity_ = 0;
    std::size_t alignment_ = 16;
    std::size_t offset_ = 0;
    bool initialized_ = false;
};

}  // namespace render::stream_ring
