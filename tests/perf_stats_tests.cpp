#include "perf_stats.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed: %s (line %d)\n", #x, __LINE__); std::exit(1); } } while (0)

namespace {
void test_frame_times() {
    CHECK(perf::frame_times({}).average == 0);
    std::vector<double> ms(99, 10.0);
    ms.push_back(110.0);
    const auto t = perf::frame_times(ms);
    CHECK(std::fabs(t.average - 11.0) < 1e-9 && t.median == 10.0 && t.worst1 == 110.0 && t.longest == 110.0);
    CHECK(perf::is_hitch(40, 16) && !perf::is_hitch(20, 5) && !perf::is_hitch(30, 16) && !perf::is_hitch(100, 0));
    CHECK(perf::believable_gpu_time(90, 30) && !perf::believable_gpu_time(1887000, 100) && !perf::believable_gpu_time(-1, 10));
}
void test_fdinfo() {
    // as the msm driver (Adreno) writes it
    const auto g = perf::parse_fdinfo("pos:\t0\nflags:\t02100002\ndrm-driver:\tmsm\ndrm-client-id:\t7\ndrm-engine-gpu:\t1500000000 ns\n"
                                      "drm-cycles-gpu:\t812000\ndrm-maxfreq-gpu:\t812000000 Hz\n");
    CHECK(g.id == "7" && g.busy_ns == 1500000000ull && g.cycles == 812000 && g.max_freq == 812000000);
    // several engines, and a capacity that is no time
    const auto a = perf::parse_fdinfo("drm-client-id: 12\ndrm-engine-gfx: 100 ns\ndrm-engine-compute: 20 ns\ndrm-engine-capacity-gfx: 4");
    CHECK(a.id == "12" && a.busy_ns == 120);
    CHECK(perf::parse_fdinfo("pos: 0\nflags: 0100002\n").id.empty() && perf::parse_fdinfo("").id.empty());
}
void test_threads() {
    CHECK(perf::parse_thread_ticks("41 (deadspace) S 1 41 41 0 -1 4194304 100 0 0 0 250 50 0 0 20 0") == 300);
    CHECK(perf::parse_thread_ticks("42 (a b) c) R 1 41 41 0 -1 4194304 100 0 0 0 7 3 0 0 20 0") == 10);
    CHECK(perf::parse_thread_ticks("") == 0 && perf::parse_thread_ticks("42 (x) R 1") == 0);
}
void test_bottleneck() {
    CHECK(std::strstr(perf::bottleneck(90, 70, 0, 85), "the GPU"));
    CHECK(std::strcmp(perf::bottleneck(90, 70, 0, -1), "the GPU") == 0);
    CHECK(std::strstr(perf::bottleneck(16.7, 12, 0, 2), "VSync"));
    CHECK(std::strstr(perf::bottleneck(16.7, 0.1, 9, 2), "limit"));
    CHECK(std::strcmp(perf::bottleneck(30, 1, 0, 10), "the CPU") == 0);
}
}  // namespace

int main() {
    test_frame_times();
    test_fdinfo();
    test_threads();
    test_bottleneck();
    std::puts("perf_stats_tests passed");
}
