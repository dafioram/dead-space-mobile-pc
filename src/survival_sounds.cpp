#include "survival_sounds.h"

#include "log.h"
#include "native_audio.h"

namespace survival_sounds {
namespace {

// The recordings and volumes are those of the events in the iPad's deadspace.fev.
struct Recording {
    const char* bank;
    const char* name;
    float volume;
};
constexpr Recording kSounds[] = {
    {"ui.fsb", "Cash_Register", 1.0f},                  // deadspace/ui/credit_bonus
    {"ui.fsb", "timer1", 1.0f},                         // deadspace/ui/time_bonus
    {"ui.fsb", "PROP_DS_RIG_USE_HEALTH_MED_01", 1.0f},  // deadspace/ui/health_bonus
    {"ui.fsb", "store_cancel_01", 1.0f},                // deadspace/ui/combo_lost
    {"ui.fsb", "wpn_c_beam_charge_choir", 1.0f},        // deadspace/ui/combo_max
};
constexpr Recording kAlarm{"environment.fsb", "prop_decon_alarm_01b", 0.316f};      // deadspace/props/alarms/alarm_01
constexpr Recording kCounting{"ui.fsb", "Vidiprinter Typeout Sound", 1.0f};  // deadspace/ui/survival_results

std::string g_folder;
int g_alarm = -1, g_counting = -1;

int start(const Recording& r, bool loop) {
    if (g_folder.empty()) return -1;
    const int handle = native_audio::play_bank_clip(g_folder + r.bank, r.name, loop, r.volume);
    if (handle >= 0) LOGD("[survival] sound %s", r.name);
    return handle;
}
void keep(int& handle, const Recording& r, bool on) {
    if (on == (handle >= 0)) return;
    if (on) {
        handle = start(r, true);
        return;
    }
    native_audio::stop_handle(handle);
    handle = -1;
}

}  // namespace

void init(const std::string& ipad_files) { g_folder = ipad_files.empty() ? "" : ipad_files + "/published/sounds/"; }
void play(Sound sound) { start(kSounds[std::size_t(sound)], false); }
void alarm(bool on) { keep(g_alarm, kAlarm, on); }
void counting(bool on) { keep(g_counting, kCounting, on); }
void stop() {
    alarm(false);
    counting(false);
}

}  // namespace survival_sounds
