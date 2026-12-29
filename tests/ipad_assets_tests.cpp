// Which of the iPad's files the game gets, and the Heavy Pulse Rifle's sounds. All files are synthetic.
#include "ipad_assets.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "host_file.h"
#include "ipad_sounds.h"

namespace {

namespace fs = std::filesystem;

void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

struct Folder {
    fs::path root = fs::temp_directory_path() / fs::path(u8"deadspace-ipad-assets-t\u00ebst");
    Folder() { fs::remove_all(root); }
    ~Folder() { std::error_code ec; fs::remove_all(root, ec); }
    static void write(const fs::path& file, const std::vector<std::uint8_t>& bytes = {1}) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }
    std::string android() const { return host_file::utf8(root / "assets"); }
    std::string ios() const { return host_file::utf8(root / "ios_assets"); }
};

void test_ipad_only_files() {
    Folder f;
    for (const auto name : ipad_assets::kIpadOnly) Folder::write(f.root / "ios_assets" / name);
    Folder::write(f.root / "ios_assets/published/models/slasher.m3g");
    Folder::write(f.root / "ios_assets/published/maps/01_gov_01.scene.sb");

    const ipad_assets::Overlay all(f.android(), f.ios(), false);
    require(all.ipad_only_files() == int(ipad_assets::kIpadOnly.size()), "every listed file is found");
    for (const auto name : ipad_assets::kIpadOnly)
        require(all.find(name) == f.ios() + "/" + std::string(name), "and comes from the iPad's folder");
    for (const char* name : {"published/models/slasher.m3g", "published/maps/01_gov_01.scene.sb", "published/models/isaac.m3g",
                             "published/models/../models/burst_rifle.m3g", "models/burst_rifle.m3g", ""})
        require(!all.find(name), "nothing else does");

    Folder::write(f.root / "assets" / ipad_assets::kIpadOnly[0]);
    fs::remove(f.root / "ios_assets" / ipad_assets::kIpadOnly[1]);
    const ipad_assets::Overlay some(f.android(), f.ios(), false);
    require(!some.find(ipad_assets::kIpadOnly[0]), "a file Android has stays Android's");
    require(!some.find(ipad_assets::kIpadOnly[1]), "a file the iPad does not have is not offered");
    using Names = std::vector<std::string>;
    const auto listing = [](const ipad_assets::Overlay& overlay, const char* folder) {
        Names names = {"slasher.m3g"};
        overlay.add_to_listing(folder, names);
        return names;
    };
    require(listing(all, "published/models") == Names{"slasher.m3g", "burst_rifle.bin", "burst_rifle.m3g"}, "they show in a listing");
    require(listing(some, "published/models") == Names{"slasher.m3g"}, "unless they are not served");
    require(listing(all, "published/textures").size() == 5 && listing(all, "published").size() == 1, "each in its own folder");
    require(some.ipad_only_files() == int(ipad_assets::kIpadOnly.size()) - 2 && some.find(ipad_assets::kIpadOnly[2]), "the rest is");
}

void test_player_model() {
    Folder f;
    for (const auto name : ipad_assets::kPlayerModel) {
        Folder::write(f.root / "assets" / name);
        Folder::write(f.root / "ios_assets" / name);
    }
    const ipad_assets::Overlay off(f.android(), f.ios(), false), on(f.android(), f.ios(), true);
    for (const auto name : ipad_assets::kPlayerModel) {
        require(!off.find(name), "the player's model is Android's unless asked for");
        require(on.find(name) == f.ios() + "/" + std::string(name), "and the iPad's then");
    }
    require(on.player_model() && !off.player_model(), "which can be told");
    fs::remove(f.root / "ios_assets" / ipad_assets::kPlayerModel[0]);
    const ipad_assets::Overlay half(f.android(), f.ios(), true);
    require(!half.player_model() && !half.find(ipad_assets::kPlayerModel[1]), "never half of it");
}

void test_android_only() {
    Folder f;
    for (const auto name : ipad_assets::kPlayerModel) Folder::write(f.root / "assets" / name);
    for (const std::string& ios : {f.ios(), std::string()}) {
        const ipad_assets::Overlay none(f.android(), ios, true);
        require(none.ipad_only_files() == 0 && !none.player_model(), "without iPad files there is nothing");
        for (const auto name : ipad_assets::kIpadOnly) require(!none.find(name), "no listed file");
        for (const auto name : ipad_assets::kPlayerModel) require(!none.find(name), "and no player model");
    }
    std::vector<std::string> names;
    ipad_assets::Overlay(f.android(), f.ios(), true).add_to_listing("published/models", names);
    require(names.empty(), "and listings stay as they are");
    ipad_assets::init(f.android(), f.ios());
    require(ipad_assets::directory().empty(), "and no folder to look for sounds in");
}

// ---------------------------------------------------------------- sounds
struct Tone {
    std::string name;
    std::uint32_t rate;
    std::uint16_t channels;
    std::uint32_t frames;
    std::int16_t value;
};

std::vector<std::uint8_t> bank(const std::vector<Tone>& tones) {
    std::vector<std::uint8_t> out, data;
    const auto u16 = [](std::vector<std::uint8_t>& b, std::uint32_t v) { b.push_back(std::uint8_t(v)), b.push_back(std::uint8_t(v >> 8)); };
    const auto u32 = [&](std::vector<std::uint8_t>& b, std::uint32_t v) { u16(b, v & 0xffff), u16(b, v >> 16); };
    std::vector<std::uint8_t> table;
    for (const Tone& t : tones) {
        const std::size_t at = table.size();
        u16(table, 80);
        std::string name = t.name.substr(0, 29);
        name.resize(30, '\0');
        table.insert(table.end(), name.begin(), name.end());
        const std::uint32_t bytes = (t.frames * t.channels * 2 + 31) & ~31u;
        u32(table, t.frames), u32(table, bytes), u32(table, 0), u32(table, t.frames - 1), u32(table, fsb4::kModePcm16), u32(table, t.rate);
        u16(table, 255), u16(table, 128), u16(table, 128), u16(table, t.channels);
        table.resize(at + 80);
        for (std::uint32_t i = 0; i < t.frames * t.channels; ++i) u16(data, std::uint16_t(t.value));
        while (data.size() % 32) data.push_back(0);
    }
    out = {'F', 'S', 'B', '4'};
    u32(out, std::uint32_t(tones.size())), u32(out, std::uint32_t(table.size())), u32(out, std::uint32_t(data.size())), u32(out, 0x40000), u32(out, 0x40);
    out.resize(fsb4::kHeaderSize);
    out.insert(out.end(), table.begin(), table.end());
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

const ipad_sounds::Event& event(const char* name) {
    const auto* e = ipad_sounds::find(name);
    require(e, "the event is known");
    return *e;
}
bool near(float a, float b) { return std::fabs(a - b) < 0.002f; }

void test_sounds() {
    Folder f;
    const std::vector<Tone> weapons = {{"ACTIVE_RELOAD_SUCCESS_SX04", 1000, 1, 100, 8192}, {"BurstRifleShotEnd", 1000, 1, 100, 8192},
                                       {"fire_loop", 1000, 1, 100, 8192}, {"overheat", 2000, 1, 100, 8192},
                                       {"warning", 1000, 2, 100, 8192}, {"wpn_c_beam_charge_jet", 1000, 1, 100, 8192}};
    Folder::write(f.root / "weapons.fsb", bank(weapons));
    Folder::write(f.root / "ambient.fsb", bank({{"BurstRifleShellCasings", 1000, 1, 60, 4096}, {"BurstRifleShotEndCasing", 500, 2, 100, 4096}}));
    Folder::write(f.root / "ui.fsb", bank({{"timer1", 1000, 1, 100, 4096}}));
    Folder::write(f.root / "environment.fsb", bank({{"prop_decon_alarm_01b", 1000, 1, 100, 4096}}));
    fsb_library::Library banks;
    for (const char* name : ipad_sounds::kBanks) require(banks.index_file(f.root / name), "the bank is read");

    audio_mixer::Clip clip;
    for (const auto& e : ipad_sounds::kEvents) {
        require(ipad_sounds::available(banks, e) && ipad_sounds::load(banks, e, clip), "every event has its clips");
        require(clip.frame_count && clip.samples.size() == std::size_t(clip.frame_count) * clip.channels, "of the right size");
        require(clip.loop == (e.name == "deadspace/burst_rifle/fire_loop"), "only the firing repeats");
        require(e.name.size() < 64 && ipad_sounds::find(e.name) == &e, "and is found by its name");
    }
    require(!ipad_sounds::find("deadspace/corer/fire_projectile") && !ipad_sounds::find("deadspace/burst_rifle"), "others are not");

    ipad_sounds::load(banks, event("deadspace/burst_rifle/warning"), clip);
    require(clip.channels == 2 && near(clip.samples[7], 0.25f * 0.56f), "the volume of an event is applied");

    const auto& loop = event("deadspace/burst_rifle/fire_loop");
    ipad_sounds::load(banks, loop, clip);
    require(clip.frame_count == 100 && clip.loop_start == 0, "a loop is as long as its first clip");
    require(near(clip.samples[10], 0.375f) && near(clip.samples[95], 0.375f), "and the shorter one repeats in it");
    require(ipad_sounds::duration_ms(banks, loop) == 100, "its length says so too");

    const auto& shot = event("deadspace/burst_rifle/shot_end");
    ipad_sounds::load(banks, shot, clip);
    require(clip.channels == 2 && clip.sample_rate == 1000 && clip.frame_count == 200, "a longer second clip is played to its end");
    require(near(clip.samples[20], 0.25f + 0.125f * 0.87f) && near(clip.samples[21], clip.samples[20]), "over the first");
    require(near(clip.samples[380], 0.125f * 0.87f), "and alone after it");
    require(ipad_sounds::duration_ms(banks, shot) == 200, "and counts for the length");

    fsb_library::Library only_weapons, only_ambient, none;
    require(only_weapons.index_file(f.root / "weapons.fsb") && only_ambient.index_file(f.root / "ambient.fsb"), "one bank each");
    require(ipad_sounds::load(only_weapons, shot, clip) && clip.frame_count == 100, "without the second clip the first is played");
    for (const auto* banks_without : {&only_ambient, &none}) {
        require(!ipad_sounds::available(*banks_without, shot) && !ipad_sounds::load(*banks_without, shot, clip), "without the first nothing");
        require(clip.samples.empty(), "and nothing is left over");
    }
}

}  // namespace

int main() {
    try {
        test_ipad_only_files();
        test_player_model();
        test_android_only();
        test_sounds();
        std::cout << "ipad_assets_tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
