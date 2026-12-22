// Which anti-aliasing level a run starts with, and when that is saved (port_settings.ini key "msaa").
// Options > Graphics saves the player's own choice separately (patches::frame).
#pragma once

#include "settings.h"

namespace msaa_setting {

inline constexpr int kDefault = 4;

// `cli` is --msaa N, or -1 without it. The flag is for this run only.
inline int requested(int cli) { return cli >= 0 ? cli : settings::get_int("msaa", kDefault); }

// The driver may accept fewer samples than asked for. Remember that for the saved setting, but never for --msaa.
inline void accepted(int cli, int samples) {
    if (cli < 0 && settings::get_int("msaa", kDefault) != samples) settings::set_int("msaa", samples);
}

}  // namespace msaa_setting
