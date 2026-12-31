#include "log_history.h"

#include <iostream>
#include <random>
#include <stdexcept>

namespace {

using log_history::Last;

void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}

void write(const std::string& name, const std::string& text) { std::ofstream(host_file::path(name), std::ios::binary) << text; }

std::string read(const std::string& name) {
    std::ifstream f(host_file::path(name), std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

void test_names() {
    require(log_history::previous_name("deadspace.log") == "deadspace.previous.log", "beside the log");
    require(log_history::previous_name("C:\\a.b\\log") == "C:\\a.b\\log.previous", "a dot in the folder is no extension");
    require(log_history::previous_name("/x/run.txt") == "/x/run.previous.txt", "another extension");
}

void test_ends() {
    require(log_history::how_it_ended("") == Last::none, "nothing written");
    require(log_history::how_it_ended("  1.000 I shutting down\n  1.100 I run ended normally\n") == Last::normal, "a normal end");
    require(log_history::how_it_ended("  1.000 I shutting down\n") == Last::normal, "a normal end, written by an older version");
    require(log_history::how_it_ended("  1.000 D frame 60\n") == Last::unexpected, "cut off");
    require(log_history::how_it_ended("  1.000 I shutting down\n  1.100 E CRASH: exception\n") == Last::unexpected, "a crash while closing");
}

void test_keep() {
    const auto dir = std::filesystem::temp_directory_path() / ("dsm-log-history-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    const std::string log = host_file::utf8(dir / u8"tést.log"), old = log_history::previous_name(log);
    require(log_history::keep(log) == Last::none && !std::filesystem::exists(host_file::path(old)), "the first run");
    write(log, std::string(200000, 'x') + "\n  1.000 E CRASH: abort() called\n");
    require(log_history::keep(log) == Last::unexpected, "a crashed run is noticed at the end of a long log");
    require(!std::filesystem::exists(host_file::path(log)) && read(old).size() > 200000, "its log is moved whole");
    write(log, "  1.000 I run ended normally\n");
    require(log_history::keep(log) == Last::normal && read(old).size() < 100, "the next one takes its place");
    std::filesystem::remove_all(dir);
}

}  // namespace

int main() {
    try {
        test_names();
        test_ends();
        test_keep();
        std::cout << "log history tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
