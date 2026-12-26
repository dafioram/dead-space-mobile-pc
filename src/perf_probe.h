// The performance log of --perf (docs/PERF_LOG.md). Everything here does nothing without that option.
//
// Every frame: the main thread's time by stage, counters, and the GPU's time where the driver has timer queries.
// Some frames are measured more closely, and kept out of the averages: "call frames" time every call the game makes to
// the port; "pass frames" wait for the GPU after each part of the picture, which works with any driver.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

union SDL_Event;

namespace perf {

extern bool g_on;
inline bool on() { return g_on; }

enum Stage : int {  // of the main thread, each without the ones inside it
    kLoop, kInput, kGame, kCalls, kGeometry, kShadowLogic, kDraw, kShadowDraw, kLightMaps, kPost, kTextures,
    kAfterGame, kOverlay, kCompanion, kPresent, kSwap, kGpuWait, kPace, kStages
};
enum Count : int {
    kDraws, kTriangles, kVertices, kSceneDraws, kShadowDraws, kTileDraws, kStillDraws, kMapsDrawn, kTargetSwitches, kCopies,
    kPostPasses, kBufferBytes, kTextureUploads, kTextureBytes, kShaders, kCallsMade, kCodeRead, kLights, kFog, kCounts
};

void enter(Stage s);
void leave();
void count(Count c, std::uint64_t n);
inline void add(Count c, std::uint64_t n = 1) {
    if (g_on) count(c, n);
}
struct Zone {
    const bool used = g_on;
    explicit Zone(Stage s) { if (used) enter(s); }
    ~Zone() { if (used) leave(); }
    Zone(const Zone&) = delete;
    Zone& operator=(const Zone&) = delete;
};

// A call from the game to the port, by its number (cpu.cpp).
struct CallZone {
    const bool used = g_on;
    explicit CallZone(std::uint32_t number) { if (used) call_enter(number); }
    ~CallZone() { if (used) call_leave(); }
    CallZone(const CallZone&) = delete;
    CallZone& operator=(const CallZone&) = delete;
private:
    static void call_enter(std::uint32_t number);
    static void call_leave();
};
// The port calling the game, also from inside one of those calls.
struct GameZone {
    const bool used = g_on;
    GameZone() { if (used) game_enter(); }
    ~GameZone() { if (used) game_leave(); }
    GameZone(const GameZone&) = delete;
    GameZone& operator=(const GameZone&) = delete;
private:
    static void game_enter();
    static void game_leave();
};

// The part of the picture drawn from here on (pass frames).
void begin_pass(const char* name);
inline void pass(const char* name) {
    if (g_on) begin_pass(name);
}

struct Host {
    std::function<std::string()> place;           // level and position
    std::function<std::string(std::uint32_t)> call_name;
    int width = 0, height = 0;
};
// With the GL context current, before the main loop. `csv` gets one line per frame.
void start(const Host& host, const std::string& csv);
bool event(const SDL_Event& e);  // F2: a mark in the log; F3: starts or stops the test of the settings
void frame();                    // at the top of the main loop
void before_game();              // around everything of a frame that uses the GPU
void before_swap();
bool uncapped();                 // the test runs without a frame rate limit
void draw(int screen_w, int screen_h);
void stop();

}  // namespace perf
