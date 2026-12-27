// The results, Credits and Power Nodes Survival keeps for each save slot: the iPad's file format, and taking them over
// from where older versions had them.
#include "survival_save.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>

#include "save_io.h"
#include "save_validation.h"
#include "settings.h"

namespace fs = std::filesystem;
using survival_save::get;
using survival_save::kCredits;
using survival_save::kNodes;

namespace {

#define CHECK(x)                                                         \
    do {                                                                 \
        if (!(x)) {                                                      \
            std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); \
            std::exit(1);                                                \
        }                                                                \
    } while (0)

const std::string kScore = "endless_best_score_01", kTimed = "timed_best_combo_04";

struct Profile {
    fs::path root, var;
    explicit Profile(const char* name) {
        root = fs::temp_directory_path() / fs::path(u8"deadspace-surviv\u00e4l-save-" + std::u8string(name, name + std::strlen(name)));
        fs::remove_all(root);
        fs::create_directories(root);
        var = root / "data/data/com.ea.deadspace/files/var";
    }
    ~Profile() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    fs::path ini() const { return root / "port_settings.ini"; }
    fs::path file(int slot) const { return var / ("0" + std::to_string(slot) + "_SurvivalSave.sb"); }
    fs::path text_file(int slot) const { return var / ("0" + std::to_string(slot) + "_SurvivalSave.ini"); }
    void start() const {
        save_io::set_profile_root(root);
        settings::load(save_io::path_utf8(ini()));
        survival_save::load(save_io::path_utf8(var));
    }
    static void put(const fs::path& p, const std::string& text) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << text;
    }
    static std::string text(const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        return {std::istreambuf_iterator<char>(f), {}};
    }
};
bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

bool valid_file(const fs::path& p) {
    const std::string s = Profile::text(p);
    return save_validation::inspect(std::span(reinterpret_cast<const uint8_t*>(s.data()), s.size())).status == save_validation::Status::valid;
}

// A file put together here byte by byte, as docs/SAVE_FORMAT.md describes it: the reader and writer must agree with it.
struct Sb {
    std::string s;
    Sb& u16(unsigned v) { s += char(v & 255), s += char(v >> 8); return *this; }
    Sb& u32(unsigned v) { return u16(v & 0xffff).u16(v >> 16); }
    Sb& text(const std::string& t) { u32(unsigned(t.size())); s += t; return *this; }
    Sb& chunk(const char* tag, const std::string& body) {
        uint32_t h = 0x811c9dc5;
        for (const char c : body) h = (h * 0x01000193u) ^ uint8_t(c);
        s += tag;
        u32(unsigned(body.size())).u32(h);
        s += body;
        while (s.size() % 4) s += '\0';
        return *this;
    }
};
std::string file_of(const Sb& headers, const Sb& data, const Sb& strings) {
    Sb f;
    f.s = "SBIN";
    f.u32(2).chunk("STRU", "").chunk("FIEL", "").chunk("ENUM", "").chunk("OHDR", headers.s).chunk("DATA", data.s);
    return f.chunk("STRS", strings.s).chunk("SYMB", Sb{}.u32(0).s).s;
}

void test_format() {
    Profile p("format");
    p.start();
    survival_save::set(1, {{kCredits, 894}, {kNodes, 2}, {"endless_best_score_01", 15133}, {"timed_best_combo_04", 70000}});
    // the root: credits, nodes, valid and one object for each arena that was played
    Sb headers, data, strings;
    headers.u32(4 << 3 | 1).u32(68 << 3 | 1).u32(84 << 3 | 1);
    data.u16(0).u16(4);
    data.u16(5).u16(64).u16(1).u16(5).u32(12).u32(894).u16(2).u16(5).u32(24).u32(2).u16(3).u16(5).u32(36).u32(1);
    data.u16(4).u16(15).u32(48).u32(1).u16(5).u16(15).u32(60).u32(2);
    data.u16(1).u16(16).u16(6).u16(5).u32(12).u32(15133);
    data.u16(1).u16(16).u16(7).u16(5).u32(12).u32(70000);
    strings.u32(7).text(kCredits).text(kNodes).text("valid").text("survival_survival_01").text("survival_survival_04");
    strings.text("endless_best_score").text("timed_best_combo");
    CHECK(Profile::text(p.file(1)) == file_of(headers, data, strings) && valid_file(p.file(1)));
    p.start();
    CHECK(get(1, kCredits) == 894 && get(1, kNodes) == 2 && get(1, kScore) == 15133 && get(1, kTimed) == 70000 && get(1, "valid") == 1);

    // from an iPad: other order, gaps between objects, a value we do not use; it stays in the file
    Sb h, d, t;
    h.u32(22 << 3 | 1).u32(4 << 3 | 1);
    d.u16(0).u16(4).u16(1).u16(16).u16(2).u16(5).u32(12).u32(31).u16(0xcdcd);
    d.u16(3).u16(40).u16(1).u16(15).u32(12).u32(1).u16(3).u16(5).u32(24).u32(2).u16(4).u16(5).u32(36).u32(7);
    t.u32(4).text("survival_survival_02").text("endless_best_time").text("type").text(kNodes);
    Profile::put(p.file(0), file_of(h, d, t));
    p.start();
    CHECK(get(0, "endless_best_time_02") == 31 && get(0, kNodes) == 7 && get(0, "type") == 2 && get(0, kCredits) == 0);
    survival_save::set(0, kCredits, 5);
    p.start();
    CHECK(get(0, "endless_best_time_02") == 31 && get(0, kNodes) == 7 && get(0, "type") == 2 && get(0, kCredits) == 5);

    // a deleted slot: an empty root, as on the iPad
    survival_save::clear(0);
    CHECK(Profile::text(p.file(0)) == file_of(Sb{}.u32(4 << 3 | 1), Sb{}.u16(0).u16(4).u16(0).u16(4), Sb{}.u32(0)) && valid_file(p.file(0)));
    p.start();
    CHECK(get(0, kNodes) == 0 && get(0, "valid") == 0);
}

void test_slots_are_separate_and_survive_a_restart() {
    Profile p("slots");
    p.start();
    CHECK(get(0, kScore) == 0 && get(-1, kScore) == 0 && get(3, kScore) == 0);
    CHECK(!fs::exists(p.var) && !fs::exists(p.ini()));  // nothing to keep yet
    survival_save::set(0, kScore, 100), survival_save::set(2, kScore, 300), survival_save::set(2, kCredits, 42);
    survival_save::set(3, kScore, 1);  // no such slot
    p.start();
    CHECK(get(0, kScore) == 100 && get(1, kScore) == 0 && get(2, kScore) == 300 && get(2, kCredits) == 42);
    CHECK(!fs::exists(p.file(1)) && !fs::exists(p.ini()));
    survival_save::clear(1), survival_save::clear(2);
    CHECK(!fs::exists(p.file(1)));
    p.start();
    CHECK(get(0, kScore) == 100 && get(2, kScore) == 0 && get(2, kCredits) == 0);
}

void test_waiting_rewards_are_written_together() {
    Profile p("rewards");
    p.start();
    survival_save::set(0, {{kCredits, 894}, {kScore, 100}});
    CHECK(get(0, kCredits) == 894 && get(0, kNodes) == 0);
    survival_save::set(0, {{kCredits, 1000}, {kNodes, 2}});
    p.start();
    CHECK(get(0, kCredits) == 1000 && get(0, kNodes) == 2 && get(0, kScore) == 100 && get(1, kNodes) == 0);

    // a crash during the write leaves both as they were
    save_io::Faults faults;
    faults.write_error = true;
    save_io::test_faults(&faults);
    survival_save::set(0, {{kCredits, 0}, {kNodes, 0}});
    save_io::test_faults(nullptr);
    p.start();
    CHECK(get(0, kCredits) == 1000 && get(0, kNodes) == 2);

    // what an older version left in port_settings.ini does not touch the nodes
    Profile::put(p.ini(), "survival_pending_credits_slot_0 = 6\n");
    p.start();
    CHECK(get(0, kCredits) == 1006 && get(0, kNodes) == 2);
    survival_save::clear(0);
    p.start();
    CHECK(get(0, kCredits) == 0 && get(0, kNodes) == 0);
}

void test_resetting_the_settings_keeps_them() {
    Profile p("reset");
    Profile::put(p.ini(), "bloom = 1\nsurvival_slot_0_endless_best_score_01 = 77\n");
    p.start();
    fs::remove(p.ini());
    p.start();
    CHECK(get(0, kScore) == 77);
}

void test_take_over() {
    Profile p("take-over");
    Profile::put(p.ini(),
                 "bloom = 1\nsurvival_best_total_01 = 9999\nsurvival_pending_credits_slot_0 = 343\nsurvival_pending_credits_slot_1 = 0\n"
                 "survival_slot_0_endless_best_score_01 = 500\nsurvival_slot_0_endless_best_time_01 = 31\nsurvival_slot_2_timed_best_combo_04 = 12\n");
    p.start();
    CHECK(get(0, kScore) == 500 && get(0, kCredits) == 343 && get(2, kTimed) == 12 && get(1, kCredits) == 0);
    CHECK(get(0, "endless_best_time_01") == 31000);  // seconds then, milliseconds now
    std::string ini = Profile::text(p.ini());
    CHECK(has(ini, "bloom = 1") && has(ini, "survival_best_total_01") && !has(ini, "survival_slot_") && !has(ini, "credits_slot_0"));
    CHECK(!has(Profile::text(p.file(0)), "credits_moved") && !fs::exists(p.file(1)));
    p.start();
    CHECK(get(0, kCredits) == 343);

    // the Credits are paid; then an older version is played, which has its own, and even the same number again
    survival_save::set(0, kCredits, 0);
    Profile::put(p.ini(), "survival_pending_credits_slot_0 = 343\nsurvival_slot_0_endless_best_score_01 = 400\nsurvival_slot_0_timed_best_combo_04 = 3\n");
    p.start();
    CHECK(get(0, kCredits) == 343 && get(0, kScore) == 500 && get(0, kTimed) == 3);
    Profile::put(p.ini(), "survival_pending_credits_slot_0 = 7\nsurvival_slot_0_endless_best_score_01 = 600\n");
    p.start();
    CHECK(get(0, kCredits) == 350 && get(0, kScore) == 600);
}

void test_take_over_of_the_text_file() {
    Profile p("text");
    Profile::put(p.text_file(0), "# Dead Space PC\r\ncredits = 12209\r\nnodes = 3\r\nendless_best_score_01 = 8\r\nendless_best_time_02 = 9999999\r\nno number = x\ncredits 5\ntimed_best_combo_04 = 99999999999999\n");
    p.start();
    CHECK(get(0, kCredits) == 12209 && get(0, kNodes) == 3 && get(0, kScore) == 8 && valid_file(p.file(0)));
    CHECK(get(0, "endless_best_time_02") == 2147483647);
    CHECK(!fs::exists(p.text_file(0)) && has(Profile::text(fs::path(p.text_file(0)) += ".bak"), "credits = 12209"));
    CHECK(!has(Profile::text(p.file(0)), "ini_moved") && !fs::exists(p.file(1)));
    p.start();
    CHECK(get(0, kCredits) == 12209 && get(0, kNodes) == 3);

    // that version is played again
    survival_save::set(0, {{kCredits, 0}, {kScore, 50}});
    Profile::put(p.text_file(0), "credits = 10\nnodes = 1\nendless_best_score_01 = 40\n");
    p.start();
    CHECK(get(0, kCredits) == 10 && get(0, kNodes) == 4 && get(0, kScore) == 50);

    // the game ended before the text file was put aside: not added again
    survival_save::set(0, "ini_moved", 1);
    Profile::put(p.text_file(0), "credits = 10\nnodes = 1\n");
    p.start();
    CHECK(get(0, kCredits) == 10 && get(0, kNodes) == 4 && get(0, "ini_moved") == 0 && !fs::exists(p.text_file(0)));

    // the new file cannot be written: the text file stays
    Profile q("text-no-write");
    Profile::put(q.text_file(0), "credits = 10\n");
    save_io::Faults faults;
    faults.write_error = true;
    save_io::test_faults(&faults);
    q.start();
    save_io::test_faults(nullptr);
    CHECK(fs::exists(q.text_file(0)) && !fs::exists(q.file(0)));
    q.start();
    CHECK(get(0, kCredits) == 10 && !fs::exists(q.text_file(0)));

    // it had not finished taking over port_settings.ini itself
    Profile r("text-interrupted");
    Profile::put(r.text_file(0), "credits = 343\ncredits_moved = 343\n");
    Profile::put(r.ini(), "survival_pending_credits_slot_0 = 343\n");
    r.start();
    CHECK(get(0, kCredits) == 343 && !has(Profile::text(r.ini()), "credits_slot_0"));
}

void test_interrupted_take_over_never_pays_twice() {
    Profile p("interrupted");
    const std::string old = "survival_pending_credits_slot_0 = 343\nsurvival_slot_0_endless_best_score_01 = 500\n";
    // the save folder was written, port_settings.ini not
    p.start();
    survival_save::set(0, {{kCredits, 343}, {"credits_moved", 343}, {kScore, 500}});
    Profile::put(p.ini(), old);
    p.start();
    CHECK(get(0, kCredits) == 343 && get(0, kScore) == 500);
    CHECK(!has(Profile::text(p.ini()), "credits_slot_0") && !has(Profile::text(p.file(0)), "credits_moved"));

    // the save folder cannot be written: nothing is lost, and the next start does it
    Profile q("no-write");
    Profile::put(q.ini(), old);
    save_io::Faults faults;
    faults.write_error = true;
    save_io::test_faults(&faults);
    q.start();
    save_io::test_faults(nullptr);
    CHECK(get(0, kCredits) == 343 && has(Profile::text(q.ini()), "credits_slot_0 = 343") && !fs::exists(q.file(0)));
    survival_save::set(0, kCredits, 0);  // paid to the Story in the same session
    q.start();
    CHECK(get(0, kCredits) == 0 && get(0, kScore) == 500 && !has(Profile::text(q.ini()), "credits_slot_0"));
}

void test_damaged_file() {
    Profile p("damaged");
    p.start();
    survival_save::set(0, {{kCredits, 894}, {kScore, 100}});
    const std::string good = Profile::text(p.file(0));
    for (size_t i = 0; i < good.size(); i++) {  // any changed or missing byte: no crash, and the file stays as it is
        for (std::string bad : {good.substr(0, i), std::string(good).replace(i, 1, 1, char(good[i] ^ 0x41))}) {
            Profile::put(p.file(0), bad);
            Profile::put(p.ini(), "survival_pending_credits_slot_0 = 7\n");
            p.start();
            if (get(0, kCredits) == 901) continue;  // (a byte that nothing depends on, such as padding)
            survival_save::set(0, kScore, 5);
            CHECK(get(0, kCredits) == 0 && Profile::text(p.file(0)) == bad && has(Profile::text(p.ini()), "credits_slot_0 = 7"));
        }
    }
    Profile q("not-a-file");
    fs::create_directories(q.file(0));
    q.start();
    survival_save::set(0, kScore, 5);
    CHECK(get(0, kScore) == 5 && fs::is_directory(q.file(0)));
}

}  // namespace

int main() {
    test_format();
    test_slots_are_separate_and_survive_a_restart();
    test_waiting_rewards_are_written_together();
    test_resetting_the_settings_keeps_them();
    test_take_over();
    test_take_over_of_the_text_file();
    test_interrupted_take_over_never_pays_twice();
    test_damaged_file();
    std::puts("survival_save tests passed");
}
