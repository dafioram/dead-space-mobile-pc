// Pure helpers of the performance log (perf_probe.cpp): no game, GL or SDL.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace perf {

struct FrameTimes {
    double average = 0, median = 0, worst1 = 0, longest = 0;  // ms; worst1: average of the slowest 1 % (at least one)
};
inline FrameTimes frame_times(std::vector<double> ms) {
    FrameTimes r;
    if (ms.empty()) return r;
    std::sort(ms.begin(), ms.end());
    for (double v : ms) r.average += v;
    r.average /= double(ms.size());
    r.median = ms[ms.size() / 2];
    r.longest = ms.back();
    const std::size_t n = std::max<std::size_t>(1, ms.size() / 100);
    for (std::size_t i = ms.size() - n; i < ms.size(); i++) r.worst1 += ms[i];
    r.worst1 /= double(n);
    return r;
}

// A frame that stands out: more than twice the usual one, and long enough to be felt.
inline bool is_hitch(double ms, double median) { return ms > 25.0 && median > 0.0 && ms > 2.0 * median; }

// Some drivers' timers now and then return nonsense: far more than fits into the few frames that can overlap.
inline bool believable_gpu_time(double gpu_ms, double frame_ms) { return gpu_ms >= 0 && gpu_ms <= 5.0 * frame_ms + 20.0; }

// /proc/self/fdinfo/N of a GPU file. A client can have several files with the same id; count it once.
struct GpuClient {
    std::string id;             // drm-client-id; empty: not a GPU file, or a driver that tells nothing
    std::uint64_t busy_ns = 0;  // all engines
    std::uint64_t cycles = 0, max_freq = 0;
};
inline GpuClient parse_fdinfo(std::string_view text) {
    GpuClient g;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string line(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = line.substr(0, colon);
        std::size_t v = line.find_first_not_of(" \t", colon + 1);
        const std::string value = v == std::string::npos ? "" : line.substr(v);
        const auto number = [&] { return std::strtoull(value.c_str(), nullptr, 10); };
        if (key == "drm-client-id") g.id = value;
        else if (key.starts_with("drm-engine-") && !key.starts_with("drm-engine-capacity-")) g.busy_ns += number();
        else if (key.starts_with("drm-cycles-")) g.cycles += number();
        else if (key.starts_with("drm-maxfreq-")) g.max_freq = std::max<std::uint64_t>(g.max_freq, number());
    }
    return g;
}

// /proc/self/task/N/stat: user + system time in clock ticks. The name, in brackets, can hold spaces and brackets.
inline std::uint64_t parse_thread_ticks(std::string_view stat) {
    const std::size_t close = stat.rfind(')');
    if (close == std::string_view::npos) return 0;
    std::uint64_t field = 3, ticks = 0;  // the state follows the name
    std::size_t p = close + 1;
    while (p < stat.size()) {
        while (p < stat.size() && stat[p] == ' ') p++;
        const std::size_t e = std::min(stat.find(' ', p), stat.size());
        if (field == 14 || field == 15) ticks += std::strtoull(std::string(stat.substr(p, e - p)).c_str(), nullptr, 10);
        if (field == 15) break;
        field++;
        p = e;
    }
    return ticks;
}

// What holds the frame up, from the time the main thread spent waiting and how busy the GPU was (-1: unknown).
inline const char* bottleneck(double frame_ms, double waiting_ms, double pacing_ms, double gpu_ms) {
    if (frame_ms <= 0) return "unknown";
    if (pacing_ms > 0.15 * frame_ms) return "nothing: it waits for the frame rate limit";
    if (gpu_ms >= 0 ? gpu_ms > 0.85 * frame_ms : waiting_ms > 0.4 * frame_ms) return "the GPU";
    if (waiting_ms > 0.25 * frame_ms) return gpu_ms >= 0 ? "waiting for the display (VSync), or for a GPU at low speed" : "the GPU or the display (VSync)";
    return "the CPU";
}

}  // namespace perf
