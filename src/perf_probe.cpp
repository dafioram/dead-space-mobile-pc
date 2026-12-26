#include "perf_probe.h"

#include <SDL.h>
#include <SDL_opengl.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#ifdef __linux__
#include <sys/utsname.h>
#include <unistd.h>
#endif

#include "hle/gles.h"
#include "hle/hle.h"
#include "host_file.h"
#include "log.h"
#include "perf_stats.h"
#include "render/native.h"
#include "settings.h"

namespace perf {

bool g_on = false;

namespace {

constexpr const char* kStageNames[kStages] = {
    "loop", "input", "game code", "port calls", "geometry", "shadow logic", "draw calls", "shadow draws", "light maps", "post", "textures",
    "after game", "overlay", "companion", "present", "swap", "GPU wait", "pacing"};
constexpr const char* kCountNames[kCounts] = {
    "draws", "triangles", "vertices", "scene draws", "shadow draws", "light tile draws", "still scene draws", "light maps drawn",
    "target switches", "full-screen copies", "post passes", "buffer bytes", "texture uploads", "texture bytes", "shaders built",
    "port calls", "code words compiled", "lights", "fog draws"};
constexpr int kReportSeconds = 5, kCallsEvery = 32, kPassesEvery = 32;

enum class Kind : char { normal, calls, passes };

double now_ms() {
    static const double per_ms = 1000.0 / double(SDL_GetPerformanceFrequency());
    return double(SDL_GetPerformanceCounter()) * per_ms;
}

struct Frame {
    unsigned long long number = 0;
    Kind kind = Kind::normal;
    double ms = 0, gpu_ms = -1, at = 0;
    std::array<double, kStages> stage{};
    std::array<std::uint64_t, kCounts> count{};
    double waiting() const { return stage[kSwap] + stage[kGpuWait]; }
};

Host g_host;
thread_local bool t_main = false;
Frame g_frame;
double g_started = 0, g_frame_start = 0, g_last = 0;
Stage g_stage = kLoop;
std::vector<Stage> g_stack;
double g_median = 0;

void to_stage(Stage s) {
    const double t = now_ms();
    g_frame.stage[g_stage] += t - g_last;
    g_last = t;
    g_stage = s;
}

// ---------------------------------------------------------------- calls from the game to the port
struct Call {
    std::uint64_t n = 0;
    double ms = 0;  // without the game code it calls back into
};
struct OpenCall {
    std::uint32_t number;
    double start, inside;
};
std::vector<Call> g_calls;
int g_call_frames = 0;  // that these are from
std::vector<OpenCall> g_open_calls;
std::vector<double> g_open_games;

// ---------------------------------------------------------------- the GPU's time
PFNGLGENQUERIESPROC p_glGenQueries;
PFNGLBEGINQUERYPROC p_glBeginQuery;
PFNGLENDQUERYPROC p_glEndQuery;
PFNGLGETQUERYOBJECTIVPROC p_glGetQueryObjectiv;
PFNGLGETQUERYOBJECTUI64VPROC p_glGetQueryObjectui64v;
bool g_timer = false, g_timing = false;
constexpr int kQueries = 16;
GLuint g_queries[kQueries];
int g_next_query = 0;
std::deque<std::pair<Frame, int>> g_late;  // frames whose GPU time is not known yet, and their query (-1: none)

struct Pass {
    double ms = 0, gpu_wait = 0;
    int n = 0;
};
std::vector<std::string> g_pass_order;
std::map<std::string, Pass> g_passes, g_frame_passes;
std::string g_pass;
double g_pass_start = 0;

void end_pass() {
    if (g_pass.empty()) return;
    const double before = now_ms();
    glFinish();
    const double t = now_ms();
    Pass& p = g_frame_passes[g_pass];
    p.ms += t - g_pass_start;
    p.gpu_wait += t - before;
    g_pass.clear();
}

// ---------------------------------------------------------------- the machine
std::string read_text(const std::filesystem::path& p, std::size_t limit = 4096) {
    std::ifstream f(p, std::ios::binary);
    std::string s(limit, '\0');
    f.read(s.data(), std::streamsize(limit));
    s.resize(std::size_t(std::max<std::streamsize>(0, f.gcount())));
    while (!s.empty() && (s.back() == '\n' || s.back() == '\0' || s.back() == ' ')) s.pop_back();
    return s;
}

// How long the GPU has worked for this process, in ms; -1 if the driver does not tell.
double gpu_busy_ms() {
#ifdef __linux__
    std::error_code ec;
    std::set<std::string> seen;
    double ms = 0;
    for (const auto& f : std::filesystem::directory_iterator("/proc/self/fdinfo", ec)) {
        const GpuClient g = parse_fdinfo(read_text(f.path(), 8192));
        if (g.id.empty() || !seen.insert(g.id).second) continue;
        ms += double(g.busy_ns) / 1e6;
    }
    return ms > 0 ? ms : -1;
#else
    return -1;
#endif
}

struct Machine {
    std::string cpu, gpu, heat, threads;
};
std::mutex g_machine_mutex;
Machine g_machine;
std::atomic<bool> g_watching{false};
std::thread g_watcher;

#ifdef __linux__
double mhz(const std::string& khz_or_hz, double unit) { return khz_or_hz.empty() ? 0 : std::strtod(khz_or_hz.c_str(), nullptr) / unit; }

void watch() {
    namespace fs = std::filesystem;
    std::map<std::string, std::uint64_t> ticks_before;
    double at_before = 0;
    const double ticks_per_ms = double(sysconf(_SC_CLK_TCK)) / 1000.0;
    while (g_watching) {
        Machine m;
        std::error_code ec;
        char buf[256];
        std::set<fs::path> sorted;
        for (const auto& p : fs::directory_iterator("/sys/devices/system/cpu/cpufreq", ec)) sorted.insert(p.path());
        for (const auto& p : sorted) {
            std::snprintf(buf, sizeof buf, "cpu %s: %.0f of %.0f MHz (%s)  ", read_text(p / "related_cpus").c_str(), mhz(read_text(p / "scaling_cur_freq"), 1000),
                          mhz(read_text(p / "cpuinfo_max_freq"), 1000), read_text(p / "scaling_governor").c_str());
            m.cpu += buf;
        }
        sorted.clear();
        for (const auto& p : fs::directory_iterator("/sys/class/devfreq", ec)) sorted.insert(p.path());
        for (const auto& p : sorted) {
            const std::string name = p.filename().string();
            std::snprintf(buf, sizeof buf, "%s: %.0f of %.0f MHz (%s)  ", name.c_str(), mhz(read_text(p / "cur_freq"), 1e6), mhz(read_text(p / "max_freq"), 1e6),
                          read_text(p / "governor").c_str());
            m.gpu += buf;
        }
        for (const auto& p : fs::directory_iterator("/sys/class/drm", ec))
            if (const std::string busy = read_text(p.path() / "device/gpu_busy_percent"); !busy.empty()) m.gpu += p.path().filename().string() + " busy " + busy + "%  ";
        std::vector<std::pair<double, std::string>> zones;
        for (const auto& p : fs::directory_iterator("/sys/class/thermal", ec))
            if (p.path().filename().string().starts_with("thermal_zone"))
                if (const std::string t = read_text(p.path() / "temp"); !t.empty()) zones.push_back({std::strtod(t.c_str(), nullptr) / 1000.0, read_text(p.path() / "type")});
        std::sort(zones.rbegin(), zones.rend());
        for (std::size_t i = 0; i < zones.size() && i < 6; i++) {
            std::snprintf(buf, sizeof buf, "%s %.0f C  ", zones[i].second.c_str(), zones[i].first);
            m.heat += buf;
        }
        for (const auto& p : fs::directory_iterator("/sys/class/thermal", ec))
            if (p.path().filename().string().starts_with("cooling_device"))
                if (const std::string s = read_text(p.path() / "cur_state"); !s.empty() && s != "0")
                    m.heat += "| slowed down: " + read_text(p.path() / "type") + " " + s + " of " + read_text(p.path() / "max_state") + "  ";
        const double t = now_ms(), passed = t - at_before;
        std::vector<std::pair<double, std::string>> busy;
        std::map<std::string, std::uint64_t> ticks;
        for (const auto& p : fs::directory_iterator("/proc/self/task", ec)) {
            const std::string id = p.path().filename().string();
            const std::uint64_t n = parse_thread_ticks(read_text(p.path() / "stat"));
            ticks[id] = n;
            const auto it = ticks_before.find(id);
            if (at_before <= 0 || it == ticks_before.end() || passed <= 0) continue;
            const double percent = 100.0 * double(n - it->second) / (passed * ticks_per_ms);
            if (percent >= 1.5) busy.push_back({percent, id == std::to_string(getpid()) ? "main" : read_text(p.path() / "comm") + "/" + id});
        }
        ticks_before = std::move(ticks);
        at_before = t;
        std::sort(busy.rbegin(), busy.rend());
        for (std::size_t i = 0; i < busy.size() && i < 10; i++) {
            std::snprintf(buf, sizeof buf, "%s %.0f%%  ", busy[i].second.c_str(), busy[i].first);
            m.threads += buf;
        }
        {
            std::lock_guard lk(g_machine_mutex);
            g_machine = std::move(m);
        }
        for (int i = 0; i < 10 && g_watching; i++) SDL_Delay(100);
    }
}
#endif

void log_machine_once() {
    const auto gl = [](GLenum e) { const auto* s = reinterpret_cast<const char*>(glGetString(e)); return s ? s : "?"; };
    LOGI("[perf] GL: %s | %s | %s", gl(GL_VENDOR), gl(GL_RENDERER), gl(GL_VERSION));
    LOGI("[perf] %s, %d logical processors, %d MB memory, video driver %s", SDL_GetPlatform(), SDL_GetCPUCount(), SDL_GetSystemRAM(),
         SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?");
    for (const char* name : {"XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP", "MESA_LOADER_DRIVER_OVERRIDE", "GALLIUM_DRIVER", "FD_MESA_DEBUG", "IR3_SHADER_DEBUG", "TU_DEBUG",
                             "MESA_GL_VERSION_OVERRIDE", "vblank_mode", "LIBGL_ALWAYS_SOFTWARE", "SDL_VIDEODRIVER"})
        if (const char* v = SDL_getenv(name)) LOGI("[perf] environment: %s=%s", name, v);
#ifdef __linux__
    utsname u{};
    if (uname(&u) == 0) LOGI("[perf] kernel: %s %s %s", u.sysname, u.release, u.machine);
    LOGI("[perf] board: %s", read_text("/proc/device-tree/model").c_str());
    LOGI("[perf] the driver %s how long the GPU works for this game", gpu_busy_ms() >= 0 ? "tells" : "does not tell (yet)");
#endif
}

// ---------------------------------------------------------------- settings
struct Look {
    bool native = true;
    int lights = 0, specular = 0, shadows = 0;
    bool light_shadows = false;
    int ao = 0, bloom = 0, sharpen = 0;
    bool vignette = false;
    int filtering = 1, msaa = 0;
    render::Experiment x;
};
Look current_look() {
    return {render::enabled(), render::lights_level(), render::specular(), render::shadows(), render::light_shadows(), render::ao(), render::bloom(),
            render::sharpen(), render::vignette(), render::anisotropy(), hle::msaa_samples(), {}};
}
void apply(const Look& l) {
    render::set_enabled(l.native);
    render::set_lights(l.lights);
    render::set_specular(l.specular);
    render::set_shadows(l.shadows);
    render::set_light_shadows(l.light_shadows);
    render::set_ao(l.ao);
    render::set_bloom(l.bloom);
    render::set_sharpen(l.sharpen);
    render::set_vignette(l.vignette);
    render::set_anisotropy(l.filtering);
    if (hle::msaa_samples() != l.msaa) hle::set_msaa(l.msaa);
    render::set_experiment(l.x);
}
std::string describe(const Look& l) {
    char b[256];
    if (!l.native) std::snprintf(b, sizeof b, "Legacy, anti-aliasing %d", l.msaa);
    else std::snprintf(b, sizeof b, "Native, lights %d, specular %d, shadows %d, light shadows %d, AO %d, bloom %d, sharpening %d, vignette %d, filtering %dx, anti-aliasing %d",
                       l.lights, l.specular, l.shadows, l.light_shadows, l.ao, l.bloom, l.sharpen, l.vignette, l.filtering, l.msaa);
    return b;
}

// ---------------------------------------------------------------- reports
struct Window {
    double start = 0, gpu_busy = -1;
    std::vector<Frame> normal, all_calls;
    int pass_frames = 0;
    int hitches = 0;
    void restart() {
        *this = {now_ms(), gpu_busy_ms(), {}, {}, 0, 0};
        std::fill(g_calls.begin(), g_calls.end(), Call{});
        g_call_frames = 0;
    }
} g_window;

template <class F> double mean(const std::vector<Frame>& v, F f) {
    double s = 0;
    for (const Frame& x : v) s += f(x);
    return v.empty() ? 0 : s / double(v.size());
}
double mean_gpu(const std::vector<Frame>& v) {
    double s = 0;
    int n = 0;
    for (const Frame& f : v)
        if (f.gpu_ms >= 0) s += f.gpu_ms, n++;
    return n ? s / n : -1;
}
std::string stages_text(const std::vector<Frame>& v) {
    std::string s;
    char b[64];
    for (int i = 0; i < kStages; i++) {
        const double ms = mean(v, [i](const Frame& f) { return f.stage[size_t(i)]; });
        if (ms < 0.01) continue;
        std::snprintf(b, sizeof b, "%s%s %.2f", s.empty() ? "" : ", ", kStageNames[i], ms);
        s += b;
    }
    return s;
}
std::string passes_text(const std::map<std::string, Pass>& passes) {
    std::string s;
    char b[128];
    for (const std::string& name : g_pass_order) {
        const auto it = passes.find(name);
        if (it == passes.end() || !it->second.n) continue;
        std::snprintf(b, sizeof b, "%s%s %.2f (waited %.2f)", s.empty() ? "" : ", ", name.c_str(), it->second.ms / it->second.n, it->second.gpu_wait / it->second.n);
        s += b;
    }
    return s;
}

void log_calls() {
    if (g_window.all_calls.empty() || !g_call_frames) return;
    const double frames = double(g_call_frames);
    double total = 0;
    std::vector<std::pair<double, std::size_t>> top;
    for (std::size_t i = 0; i < g_calls.size(); i++)
        if (g_calls[i].n) top.push_back({g_calls[i].ms, i}), total += g_calls[i].ms;
    std::sort(top.rbegin(), top.rend());
    std::string s;
    char b[200];
    for (std::size_t i = 0; i < top.size() && i < 16; i++) {
        const Call& c = g_calls[top[i].second];
        std::snprintf(b, sizeof b, "%s%s %.0fx %.2f", s.empty() ? "" : ", ", g_host.call_name(std::uint32_t(top[i].second)).c_str(), double(c.n) / frames, c.ms / frames);
        s += b;
    }
    LOGI("[perf]   calls of the game to the port, ms a frame (%.0f measured frames, total %.2f, game code alone %.2f): %s", frames, total / frames,
         mean(g_window.all_calls, [](const Frame& f) { return f.stage[kGame]; }), s.c_str());
}

void report() {
    const auto& v = g_window.normal;
    if (v.size() < 3) return g_window.restart();
    std::vector<double> ms;
    for (const Frame& f : v) ms.push_back(f.ms);
    const FrameTimes t = frame_times(ms);
    const double seconds = (now_ms() - g_window.start) / 1000.0, busy = gpu_busy_ms();
    const std::size_t frames = v.size() + g_window.all_calls.size() + std::size_t(g_window.pass_frames);
    const double busy_ms = busy >= 0 && g_window.gpu_busy >= 0 ? (busy - g_window.gpu_busy) / double(frames) : -1, timer_ms = mean_gpu(v);
    const double gpu = busy_ms >= 0 ? busy_ms : timer_ms;
    LOGI("[perf] ---- %.1f FPS over %.1f s | %s | %s", 1000.0 / t.average, seconds, g_host.place().c_str(), describe(current_look()).c_str());
    LOGI("[perf]   frame: average %.2f ms, middle %.2f, slowest 1%% %.2f, longest %.2f, hitches %d | held up by %s", t.average, t.median, t.worst1, t.longest, g_window.hitches,
         bottleneck(t.average, mean(v, [](const Frame& f) { return f.waiting(); }), mean(v, [](const Frame& f) { return f.stage[kPace]; }), gpu));
    LOGI("[perf]   main thread, ms: %s", stages_text(v).c_str());
    char timer[32] = "no timer", engine[48] = "not told";
    if (timer_ms >= 0) std::snprintf(timer, sizeof timer, "%.2f", timer_ms);
    if (busy_ms >= 0) std::snprintf(engine, sizeof engine, "%.2f (busy %.0f%%)", busy_ms, 100.0 * busy_ms * double(frames) / (seconds * 1000.0));
    LOGI("[perf]   GPU, ms a frame: timer %s, driver %s | part by part: %s", timer, engine, g_window.pass_frames ? passes_text(g_passes).c_str() : "-");
    std::string counts;
    for (int i = 0; i < kCounts; i++) {
        const double n = mean(v, [i](const Frame& f) { return double(f.count[size_t(i)]); });
        if (n <= 0) continue;
        char b[80];
        std::snprintf(b, sizeof b, "%s%s %.*f", counts.empty() ? "" : ", ", kCountNames[i], n < 10 ? 1 : 0, n);
        counts += b;
    }
    LOGI("[perf]   a frame has: %s", counts.c_str());
    log_calls();
    {
        std::lock_guard lk(g_machine_mutex);
        if (!g_machine.cpu.empty()) LOGI("[perf]   clocks: %s%s", g_machine.cpu.c_str(), g_machine.gpu.c_str());
        if (!g_machine.heat.empty()) LOGI("[perf]   heat: %s", g_machine.heat.c_str());
        if (!g_machine.threads.empty()) LOGI("[perf]   threads: %s", g_machine.threads.c_str());
    }
    g_median = t.median;
    g_passes.clear();
    g_window.restart();
}

// ---------------------------------------------------------------- one line per frame
std::FILE* g_csv = nullptr;
void write_csv(const Frame& f) {
    if (!g_csv) return;
    std::fprintf(g_csv, "%llu,%.1f,%c,%.3f,%.3f", f.number, f.at, "ncp"[int(f.kind)], f.ms, f.gpu_ms);
    for (double s : f.stage) std::fprintf(g_csv, ",%.3f", s);
    for (std::uint64_t n : f.count) std::fprintf(g_csv, ",%llu", static_cast<unsigned long long>(n));
    std::fputc('\n', g_csv);
}

// ---------------------------------------------------------------- the test of the settings (F3)
struct Step {
    std::string name;
    Look look;
};
struct Result {
    double fps = 0, ms = 0, cpu = 0, timer = -1, busy = -1;
    std::string passes;
};
struct Test {
    bool running = false;
    Look before;
    int swap = 0;
    std::vector<Step> steps;
    std::vector<Result> results;
    double since = 0, busy = -1, measured_at = 0;
    enum { settle, measure, parts } phase = settle;
    int frames = 0, skipped = 0;
    std::vector<Frame> seen;
    double message_until = 0;
} g_test;

std::vector<Step> test_steps(const Look& now) {
    std::vector<Step> v;
    v.push_back({"as you have it now", now});
    Look legacy = now;
    legacy.native = false;
    v.push_back({"Legacy", legacy});
    Look off;
    off.filtering = now.filtering, off.msaa = now.msaa;
    v.push_back({"Native, all effects off", off});
    const auto with = [&](const char* name, auto change) {
        Look l = off;
        change(l);
        v.push_back({name, l});
    };
    if (off.filtering > 1) with("  off, texture filtering 1x", [](Look& l) { l.filtering = 1; });
    if (off.msaa) with("  off, anti-aliasing off", [](Look& l) { l.msaa = 0; });
    else with("  off, anti-aliasing 4x", [](Look& l) { l.msaa = 4; });
    with("  off, three picture layers written", [](Look& l) { l.x.write_normals = true; });
    with("  Vignette only (the copies and the final pass)", [](Look& l) { l.vignette = true; });
    with("  Bloom", [](Look& l) { l.bloom = 1; });
    with("  Sharpening", [](Look& l) { l.sharpen = 1; });
    with("  Ambient Occlusion", [](Look& l) { l.ao = 2; });
    with("  Shadows", [](Look& l) { l.shadows = 2; });
    with("  Shadows, the old way: each right after its mesh", [](Look& l) { l.shadows = 2, l.x.shadows_each = true; });
    with("  Shadows, not drawn into the shadow map", [](Look& l) { l.shadows = 2, l.x.no_shadow_draws = true; });
    with("  Shadows, drawn but not looked up", [](Look& l) { l.shadows = 2, l.x.no_shadow_look_up = true; });
    with("  Dynamic Lights", [](Look& l) { l.lights = 2; });
    with("  Dynamic Lights, the old way: all for every pixel", [](Look& l) { l.lights = 2, l.x.light_loop = 1; });
    with("  Dynamic Lights, with lists", [](Look& l) { l.lights = 2, l.x.light_loop = 2; });
    with("  Dynamic Lights, 32 at most", [](Look& l) { l.lights = 2, l.x.max_lights = 32; });
    with("  Dynamic Lights, 8 at most", [](Look& l) { l.lights = 2, l.x.max_lights = 8; });
    with("  Dynamic Lights, found but none lit", [](Look& l) { l.lights = 2, l.x.max_lights = 0; });
    with("  Dynamic Lights, on a quarter of the picture", [](Look& l) { l.lights = 2, l.x.quarter_final = true; });
    with("  Dynamic Lights and Specular", [](Look& l) { l.lights = 2, l.specular = 2; });
    with("  Dynamic Lights and Light Shadows", [](Look& l) { l.lights = 2, l.light_shadows = true; });
    with("  Dynamic Lights and Light Shadows, the old way", [](Look& l) { l.lights = 2, l.light_shadows = l.x.shadows_each = true, l.x.light_loop = 1; });
    const auto all = [](Look& l) { l.lights = l.specular = l.shadows = l.ao = 2, l.bloom = l.sharpen = 1, l.light_shadows = l.vignette = true; };
    with("everything on", all);
    with("everything on, the old way", [&](Look& l) { all(l), l.x.shadows_each = true, l.x.light_loop = 1; });
    with("everything on, final pass on a quarter of the picture", [&](Look& l) { all(l), l.x.quarter_final = true; });
    with("everything on, nothing sent to the GPU", [&](Look& l) { all(l), l.x.no_draws = true; });
    Look old = now;
    old.x.shadows_each = true, old.x.light_loop = 1;
    v.push_back({"as you have it now, the old way", old});
    v.push_back({"as you have it now, again", now});
    return v;
}

void begin_step() {
    const Step& s = g_test.steps[g_test.results.size()];
    LOGI("[perf]   step %zu: %s", g_test.results.size() + 1, s.name.c_str());
    apply(s.look);
    g_test.phase = Test::settle;
    g_test.since = now_ms();
    g_test.frames = 0;
    g_test.seen.clear();
}
void end_test(const char* why) {
    apply(g_test.before);
    SDL_GL_SetSwapInterval(g_test.swap);
    g_test.running = false;
    g_test.message_until = now_ms() + 8000;
    LOGI("[perf] ==== TEST OF THE SETTINGS %s | %s | %dx%d", why, g_host.place().c_str(), g_host.width, g_host.height);
    LOGI("[perf]   FPS      frame ms  main thread  GPU timer  GPU busy   setting");
    for (std::size_t i = 0; i < g_test.results.size(); i++) {
        const Result& r = g_test.results[i];
        LOGI("[perf]  %6.1f  %8.2f  %11.2f  %9.2f  %8.2f   %s", r.fps, r.ms, r.cpu, r.timer, r.busy, g_test.steps[i].name.c_str());
    }
    for (std::size_t i = 0; i < g_test.results.size(); i++)
        LOGI("[perf]   parts, ms: %s: %s", g_test.steps[i].name.c_str(), g_test.results[i].passes.c_str());
    LOGI("[perf] ==== main thread: without waiting for the GPU or the display. -1: not known. Parts: each includes the main thread's work for it");
    g_window.restart();
    g_passes.clear();
}
void begin_test() {
    g_test = {};
    g_test.running = true;
    g_test.before = current_look();
    g_test.swap = SDL_GL_GetSwapInterval();
    g_test.steps = test_steps(g_test.before);
    SDL_GL_SetSwapInterval(0);
    LOGI("[perf] ==== test of the settings begins, %zu steps, VSync and the frame rate limit are off for it", g_test.steps.size());
    begin_step();
}
// after each frame, with that frame's data
void test_frame(const Frame& f) {
    const double t = now_ms(), passed = t - g_test.since;
    g_test.frames++;
    if (g_test.phase == Test::settle) {
        if (passed < 1200 || g_test.frames < 8) return;
        g_test.phase = Test::measure;
        g_test.since = t;
        g_test.frames = 0;
        g_test.busy = gpu_busy_ms();
    } else if (g_test.phase == Test::measure) {
        g_test.seen.push_back(f);
        if ((passed < 2500 || g_test.frames < 20) && passed < 8000) return;
        Result r;
        r.ms = passed / g_test.frames;
        r.fps = 1000.0 / r.ms;
        r.cpu = mean(g_test.seen, [](const Frame& x) { return x.ms - x.waiting() - x.stage[kPace]; });
        r.timer = mean_gpu(g_test.seen);
        const double busy = gpu_busy_ms();
        if (busy >= 0 && g_test.busy >= 0) r.busy = (busy - g_test.busy) / g_test.frames;
        g_test.results.push_back(r);
        g_test.phase = Test::parts;
        g_test.frames = 0;
        g_passes.clear();
    } else if (g_test.frames >= 5) {
        g_test.results.back().passes = passes_text(g_passes);
        if (g_test.results.size() == g_test.steps.size()) return end_test("FINISHED");
        begin_step();
    }
}

void finished(const Frame& f) {  // all of it is known now
    write_csv(f);
    if (g_test.running) return;
    if (f.kind == Kind::normal) g_window.normal.push_back(f);
    else if (f.kind == Kind::calls) g_window.all_calls.push_back(f);
}

Kind kind_of(unsigned long long n) {
    if (g_test.running) return g_test.phase == Test::parts ? Kind::passes : Kind::normal;
    if (n % kCallsEvery == 8) return Kind::calls;
    if (n % kPassesEvery == 24) return Kind::passes;
    return Kind::normal;
}

}  // namespace

void enter(Stage s) {
    if (!t_main) return;
    g_stack.push_back(g_stage);
    to_stage(s);
}
void leave() {
    if (!t_main || g_stack.empty()) return;
    const Stage back = g_stack.back();
    g_stack.pop_back();
    to_stage(back);
}
void count(Count c, std::uint64_t n) {
    if (t_main) g_frame.count[c] += n;
}

void CallZone::call_enter(std::uint32_t number) {
    if (!t_main) return;
    g_frame.count[kCallsMade]++;
    if (g_frame.kind != Kind::calls) return;
    enter(kCalls);
    g_open_calls.push_back({number, g_last, 0});
}
void CallZone::call_leave() {
    if (!t_main || g_frame.kind != Kind::calls || g_open_calls.empty()) return;
    leave();
    const OpenCall c = g_open_calls.back();
    g_open_calls.pop_back();
    if (c.number >= g_calls.size()) g_calls.resize(c.number + 64);
    g_calls[c.number].n++;
    g_calls[c.number].ms += g_last - c.start - c.inside;
}
void GameZone::game_enter() {
    if (!t_main) return;
    enter(kGame);
    g_open_games.push_back(g_last);
}
void GameZone::game_leave() {
    if (!t_main || g_open_games.empty()) return;
    leave();
    if (!g_open_calls.empty()) g_open_calls.back().inside += g_last - g_open_games.back();
    g_open_games.pop_back();
}

void begin_pass(const char* name) {
    if (!t_main || g_frame.kind != Kind::passes) return;
    end_pass();
    g_pass = name;
    if (std::find(g_pass_order.begin(), g_pass_order.end(), g_pass) == g_pass_order.end()) g_pass_order.push_back(g_pass);
    g_pass_start = now_ms();
}

void start(const Host& host, const std::string& csv) {
    if (!g_on) return;
    t_main = true;
    g_host = host;
    const auto load = [](auto& f, const char* name) { return (f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(SDL_GL_GetProcAddress(name))) != nullptr; };
    GLint bits = 0;
    if (load(p_glGenQueries, "glGenQueries") && load(p_glBeginQuery, "glBeginQuery") && load(p_glEndQuery, "glEndQuery") &&
        load(p_glGetQueryObjectiv, "glGetQueryObjectiv") && load(p_glGetQueryObjectui64v, "glGetQueryObjectui64v") && SDL_GL_ExtensionSupported("GL_ARB_timer_query")) {
        PFNGLGETQUERYIVPROC p_glGetQueryiv;
        if (load(p_glGetQueryiv, "glGetQueryiv")) p_glGetQueryiv(GL_TIME_ELAPSED, GL_QUERY_COUNTER_BITS, &bits);
        if (bits > 0) p_glGenQueries(kQueries, g_queries), g_timer = true;
    }
    LOGI("[perf] performance log on. F2 puts a mark in it, F3 tests the settings one by one (stand still, about 2 minutes). GPU timer: %s (%d bits)", g_timer ? "yes" : "no", bits);
    log_machine_once();
    g_csv = host_file::open(csv, "wb");
    if (g_csv) {
        std::fprintf(g_csv, "frame,at_ms,kind,ms,gpu_ms");
        for (const char* n : kStageNames) std::fprintf(g_csv, ",%s ms", n);
        for (const char* n : kCountNames) std::fprintf(g_csv, ",%s", n);
        std::fputc('\n', g_csv);
    }
#ifdef __linux__
    g_watching = true;
    g_watcher = std::thread(watch);
#endif
    g_started = g_frame_start = g_last = now_ms();
    g_window.restart();
}

bool event(const SDL_Event& e) {
    if (!g_on || e.type != SDL_KEYDOWN || e.key.repeat) return false;
    if (e.key.keysym.scancode == SDL_SCANCODE_F2) {
        static int mark = 0;
        LOGI("[perf] ======== MARK %d ======== %s", ++mark, g_host.place().c_str());
        if (!g_test.running) report();
        return true;
    }
    if (e.key.keysym.scancode == SDL_SCANCODE_F3) {
        if (g_test.running) end_test("STOPPED");
        else begin_test();
        return true;
    }
    return false;
}

void frame() {
    if (!g_on) return;
    to_stage(kLoop);
    g_stack.clear(), g_open_calls.clear(), g_open_games.clear();
    const double t = g_last;
    g_frame.ms = t - g_frame_start;
    if (g_frame.number > 0) {
        if (g_frame.kind == Kind::passes)
            for (const auto& [name, p] : g_frame_passes) {
                Pass& all = g_passes[name];
                all.ms += p.ms, all.gpu_wait += p.gpu_wait, all.n++;
            }
        if (g_frame.kind == Kind::passes) g_window.pass_frames++;
        if (g_frame.kind == Kind::calls) g_call_frames++;
        if (g_frame.kind == Kind::normal && !g_test.running && is_hitch(g_frame.ms, g_median) && ++g_window.hitches <= 10) {
            std::string s = stages_text({g_frame});
            LOGI("[perf] HITCH %.0f ms (usually %.0f): %s | code words compiled %llu, textures %llu (%.1f MB), shaders %llu, light maps %llu", g_frame.ms, g_median, s.c_str(),
                 static_cast<unsigned long long>(g_frame.count[kCodeRead]), static_cast<unsigned long long>(g_frame.count[kTextureUploads]),
                 double(g_frame.count[kTextureBytes]) / 1e6, static_cast<unsigned long long>(g_frame.count[kShaders]), static_cast<unsigned long long>(g_frame.count[kMapsDrawn]));
        }
        g_late.push_back({g_frame, g_timing ? g_next_query : -1});
        if (g_timing) g_next_query = (g_next_query + 1) % kQueries;
        while (!g_late.empty()) {
            auto& [f, query] = g_late.front();
            if (query >= 0) {
                GLint ready = 0;
                p_glGetQueryObjectiv(g_queries[query], GL_QUERY_RESULT_AVAILABLE, &ready);
                if (!ready && g_late.size() < size_t(kQueries) - 2) break;
                GLuint64 ns = 0;
                p_glGetQueryObjectui64v(g_queries[query], GL_QUERY_RESULT, &ns);
                f.gpu_ms = double(ns) / 1e6;
                if (!believable_gpu_time(f.gpu_ms, f.ms)) f.gpu_ms = -1;
                if (f.number == g_frame.number) g_frame.gpu_ms = f.gpu_ms;  // (some drivers know at once)
            }
            if (g_test.running && g_test.phase == Test::measure)
                for (Frame& s : g_test.seen)
                    if (s.number == f.number) s.gpu_ms = f.gpu_ms;
            finished(f);
            g_late.pop_front();
        }
        if (g_test.running) test_frame(g_frame);
        else if (now_ms() - g_window.start >= kReportSeconds * 1000.0) report();
    }
    const unsigned long long next = g_frame.number + 1;
    g_frame = {};
    g_frame.number = next;
    g_frame.kind = kind_of(next);
    g_frame.at = t - g_started;
    g_frame_passes.clear();
    g_timing = false;
    g_frame_start = t;  // (this work counts for the new frame, so that nothing is lost)
    g_stage = kLoop;
}

void before_game() {
    if (!g_on) return;
    if (g_timer) p_glBeginQuery(GL_TIME_ELAPSED, g_queries[g_next_query]), g_timing = true;
    if (g_frame.kind == Kind::passes) glFinish(), pass("scene");
}
void before_swap() {
    if (!g_on) return;
    if (g_frame.kind == Kind::passes) end_pass();
    if (g_timing) p_glEndQuery(GL_TIME_ELAPSED);
}

bool uncapped() { return g_test.running; }

void draw(int screen_w, int screen_h) {
    if (!g_on || (!g_test.running && now_ms() > g_test.message_until)) return;
    char b[160];
    if (g_test.running) std::snprintf(b, sizeof b, "TEST %zu/%zu  STAND STILL  F3 STOPS  %s", std::min(g_test.results.size() + 1, g_test.steps.size()), g_test.steps.size(),
                                      g_test.steps[std::min(g_test.results.size(), g_test.steps.size() - 1)].name.c_str());
    else std::snprintf(b, sizeof b, "TEST DONE - RESULTS ARE IN THE LOG");
    const float px = std::max(1.5f, float(screen_h) / 300.0f), w = hle::overlay_text(-10000, -10000, px, b, 0), x = (float(screen_w) - w) * 0.5f, y = float(screen_h) - 16 * px;
    hle::overlay_rect(x - 4 * px, y - 3 * px, w + 8 * px, 13 * px, 0x000000d0u);
    hle::overlay_text(x, y, px, b, 0xffe060ffu);
}

void stop() {
    if (!g_on) return;
    if (g_test.running) end_test("STOPPED");
    else report();
    for (const auto& late : g_late) write_csv(late.first);
    if (g_csv) std::fclose(g_csv), g_csv = nullptr;
    g_watching = false;
    if (g_watcher.joinable()) g_watcher.join();
    g_on = false;
}

}  // namespace perf
