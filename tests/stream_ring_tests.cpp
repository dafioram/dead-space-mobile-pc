#include "render/stream_ring.h"

#include <cstdio>

namespace {

using render::stream_ring::Allocation;
using render::stream_ring::Ring;

int g_failed = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        g_failed++;
    }
}

void test_initial_and_append_alignment() {
    Ring ring(1024, 64);
    check(!ring.initialized(), "ring starts uninitialized");

    Allocation a0 = ring.allocate(100);
    check(a0.offset == 0 && a0.capacity == 1024 && a0.orphan && a0.resized, "first allocation initializes and orphans");

    Allocation a1 = ring.allocate(70);
    check(a1.offset == 128 && !a1.orphan && !a1.resized, "second allocation aligns to 64 bytes without orphan");

    Allocation a2 = ring.allocate(64);
    check(a2.offset == 256 && !a2.orphan && !a2.resized, "third allocation aligns cleanly");

    Allocation a_zero = ring.allocate(0);
    check(!a_zero.orphan && !a_zero.resized && a_zero.offset == ring.offset(), "zero-byte allocation is a no-op");
}

void test_wrap_without_resize() {
    Ring ring(512, 64);
    Allocation a0 = ring.allocate(200);
    check(a0.offset == 0 && a0.orphan && a0.resized, "initial fill");

    Allocation a1 = ring.allocate(200);
    check(a1.offset == 256 && !a1.orphan && !a1.resized, "fits before wrap");

    // Next aligned offset is 512; 200 bytes will not fit -> wrap to 0 and orphan once, no resize.
    Allocation a2 = ring.allocate(200);
    check(a2.offset == 0 && a2.capacity == 512 && a2.orphan && !a2.resized, "wrap orphans at offset 0 without resizing");

    // Subsequent draw appends without orphaning.
    Allocation a3 = ring.allocate(100);
    check(a3.offset == 256 && !a3.orphan && !a3.resized, "post-wrap append does not orphan");
}

void test_oversized_growth_and_reset() {
    Ring ring(256, 16);
    Allocation a0 = ring.allocate(100);
    check(a0.offset == 0 && a0.capacity == 256 && a0.orphan && a0.resized, "initial capacity");

    Allocation big = ring.allocate(600);
    check(big.offset == 0 && big.capacity == 1024 && big.orphan && big.resized, "oversized draw doubles capacity");

    Allocation after = ring.allocate(32);
    check(after.offset == 608 && !after.orphan && !after.resized, "draw after growth aligns to 16 bytes");

    ring.reset();
    check(!ring.initialized() && ring.offset() == 0, "reset clears state");
    Allocation reinit = ring.allocate(64);
    check(reinit.offset == 0 && reinit.orphan && reinit.resized, "post-reset re-initializes cleanly");
}

void test_high_fps_orphan_budget() {
    // 16 MB VBO ring with 60-byte vertices, 300 draws x 150 verts (~9 KB/draw = 2.7 MB/frame):
    // should fit >5 full frames before wrapping once (vs. 300 glBufferData calls per frame).
    Ring vbo(16 * 1024 * 1024, 64);
    int orphans = 0;
    for (int frame = 0; frame < 5; frame++) {
        for (int draw = 0; draw < 300; draw++) {
            Allocation a = vbo.allocate(150 * 60);
            if (a.orphan) orphans++;
        }
    }
    check(orphans == 1, "5 full frames of 300 draws only orphan once (initial allocation)");
}

}  // namespace

int main() {
    test_initial_and_append_alignment();
    test_wrap_without_resize();
    test_oversized_growth_and_reset();
    test_high_fps_orphan_budget();
    if (g_failed) {
        std::fprintf(stderr, "stream_ring_tests: %d failure(s)\n", g_failed);
        return 1;
    }
    std::printf("stream_ring_tests: all passed\n");
    return 0;
}
