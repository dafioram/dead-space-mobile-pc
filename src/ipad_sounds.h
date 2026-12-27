// The Heavy Pulse Rifle's sounds. Android's soundBase.sb has no entries for them; the iPad has them as FMOD events, whose
// clips are in its .fsb banks. This is what its deadspace.fev says about the six events: which clips play together, how
// loud, and which repeat.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "audio_mixer.h"
#include "fsb_library.h"

namespace ipad_sounds {

struct Layer {
    const char* clip;  // bank.fsb#name; nullptr: unused
    float gain;
};
struct Event {
    std::string_view name;
    std::array<Layer, 2> layers;
    bool loop;
};

// The last two are for survival_sounds.
inline constexpr std::array<const char*, 4> kBanks = {"weapons.fsb", "ambient.fsb", "ui.fsb", "environment.fsb"};
inline constexpr std::array<Event, 6> kEvents = {{
    {"deadspace/burst_rifle/fire_loop", {{{"weapons.fsb#fire_loop", 1.0f}, {"ambient.fsb#BurstRifleShellCasings", 1.0f}}}, true},
    {"deadspace/burst_rifle/shot_end", {{{"weapons.fsb#BurstRifleShotEnd", 1.0f}, {"ambient.fsb#BurstRifleShotEndCasing", 0.87f}}}, false},
    {"deadspace/burst_rifle/charged", {{{"weapons.fsb#wpn_c_beam_charge_jet", 1.0f}}}, false},
    {"deadspace/burst_rifle/warning", {{{"weapons.fsb#warning", 0.56f}}}, false},
    {"deadspace/burst_rifle/overheat", {{{"weapons.fsb#overheat", 1.0f}}}, false},
    {"deadspace/burst_rifle/active_reload_success", {{{"weapons.fsb#ACTIVE_RELOAD_SUCCESS_SX04", 1.0f}}}, false},
}};

inline const Event* find(std::string_view name) {
    const auto it = std::find_if(kEvents.begin(), kEvents.end(), [&](const Event& e) { return e.name == name; });
    return it == kEvents.end() ? nullptr : &*it;
}

// The first layer is the sound itself; without it there is nothing to play.
inline bool available(const fsb_library::Library& banks, const Event& event) { return banks.find(event.layers[0].clip) != nullptr; }

inline std::uint32_t duration_ms(const fsb_library::Library& banks, const Event& event) {
    std::uint32_t ms = 0;
    for (const Layer& layer : event.layers) {
        const auto* entry = layer.clip ? banks.find(layer.clip) : nullptr;
        if (entry && (!event.loop || !ms)) ms = std::max(ms, entry->sample.duration_ms());
    }
    return ms;
}

// Adds `layer` to `mix`, converted to its rate and channels. A shorter layer repeats in a loop and ends in a one-shot; a
// longer one lengthens a one-shot and is cut off in a loop.
inline void add_layer(audio_mixer::Clip& mix, const audio_mixer::Clip& layer, float gain) {
    if (!layer.frame_count || !layer.channels || !layer.sample_rate || !mix.sample_rate || !mix.channels) return;
    if (layer.channels > mix.channels) {  // mono to stereo
        std::vector<float> wide(std::size_t(mix.frame_count) * layer.channels);
        for (std::size_t i = 0; i < wide.size(); ++i) wide[i] = mix.samples[i / layer.channels * mix.channels];
        mix.samples = std::move(wide);
        mix.channels = layer.channels;
    }
    const double step = double(layer.sample_rate) / double(mix.sample_rate);
    const auto length = std::uint32_t(std::ceil(double(layer.frame_count) / step));
    if (!mix.loop && length > mix.frame_count) {
        mix.frame_count = length;
        mix.samples.resize(std::size_t(length) * mix.channels, 0.0f);
    }
    for (std::uint32_t i = 0; i < mix.frame_count; ++i) {
        double at = double(i) * step;
        if (mix.loop) at = std::fmod(at, double(layer.frame_count));
        const auto a = std::uint32_t(at);
        if (a >= layer.frame_count) break;
        const std::uint32_t b = a + 1 < layer.frame_count ? a + 1 : mix.loop ? 0 : a;
        const float t = float(at - double(a));
        for (std::uint32_t c = 0; c < mix.channels; ++c) {
            const std::uint32_t from = std::min<std::uint32_t>(c, layer.channels - 1u);
            const float x = layer.samples[std::size_t(a) * layer.channels + from], y = layer.samples[std::size_t(b) * layer.channels + from];
            float& out = mix.samples[std::size_t(i) * mix.channels + c];
            out = std::clamp(out + (x + (y - x) * t) * gain, -1.0f, 1.0f);
        }
    }
}

inline bool load(const fsb_library::Library& banks, const Event& event, audio_mixer::Clip& out, std::string* err = nullptr) {
    out = {};
    for (const Layer& layer : event.layers) {
        const auto* entry = layer.clip ? banks.find(layer.clip) : nullptr;
        const bool first = &layer == &event.layers[0];
        if (!entry) {
            if (!first) continue;
            if (err) *err = "clip not found";
            return false;
        }
        audio_mixer::Clip clip;
        if (!banks.load_clip(*entry, clip, false, first ? err : nullptr)) {
            if (first) return false;
            continue;
        }
        if (first) {
            out = std::move(clip);
            out.loop = event.loop;
            out.loop_start = 0;
            for (float& v : out.samples) v *= layer.gain;
        } else {
            add_layer(out, clip, layer.gain);
        }
    }
    return true;
}

}  // namespace ipad_sounds
