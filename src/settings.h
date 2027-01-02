// Port settings that are not part of the game's own save data (userdata/port_settings.ini).
#pragma once
#include <optional>
#include <string>

namespace settings {
void load(const std::string& path);
bool loaded_from_file();  // true if path existed on disk when load() ran
bool save();  // false is logged; keep the runtime preference even if persistence fails
int get_int(const std::string& key, int def);
void set_int(const std::string& key, int value);  // saves immediately
std::string get_string(const std::string& key, const std::string& def);
void set_string(const std::string& key, const std::string& value);  // saves immediately
// Stores a resolved default in memory without eagerly creating the settings file;
// if the file was already written during this session, flushes it immediately.
void seed_string(const std::string& key, const std::string& value);
void seed_int(const std::string& key, int value);
// The stored value; a missing key is seeded with `def` (see seed_string), so that players find it in the file.
int get_or_seed_int(const std::string& key, int def);
// Writes the settings, seeded defaults included, if there is no file at all yet (first run). An existing file,
// readable or not, is left alone. Returns true if it was created.
bool create_if_absent();
void erase_key(const std::string& key);        // removes a single key if present and saves immediately
void erase_prefix(const std::string& prefix);  // removes matching keys and saves immediately

// While changes are held, every function above works on the values in memory as always, but nothing is written: the file
// keeps the values from before, even if the game ends here. Main thread.
void hold();
// The value `key` had when hold() was called, or nothing if it was not set.
std::optional<std::string> held_value(const std::string& key);
void restore_held(const std::string& key);  // gives `key` that value again, or removes it
bool release();                             // ends it, and writes the file if anything is different from before
}  // namespace settings
