// The crash log on Linux: Dynarmic has its own SIGSEGV handler on top of ours. A bad access by guest code
// must be recovered there, and every real crash must still reach ours and be reported. Each case crashes a child
// process on purpose and reads what it printed.
#include "cpu.h"
#include "crash.h"
#include "memory.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

#include <sys/wait.h>
#include <unistd.h>

namespace cpu {
std::string symbolize(u32) { return "synthetic"; }
}  // namespace cpu

namespace {

constexpr u32 kCode = mem::ELF_BASE + 0x10000u;
constexpr u32 kLoad = kCode, kCallback = kCode + 0x20u;
constexpr u32 kBad = 0x40u;

struct Outcome {
    int status = 0;
    std::string text;
};

Outcome run(const std::string& dir, const std::function<void()>& body) {
    int fd[2];
    if (pipe(fd) != 0) throw std::runtime_error("pipe");
    std::fflush(nullptr);
    const pid_t pid = fork();
    if (pid < 0) throw std::runtime_error("fork");
    if (pid == 0) {
        dup2(fd[1], STDOUT_FILENO);
        close(fd[0]);
        close(fd[1]);
        crash::install(dir);  // as in main(): before the first guest call
        if (!mem::init()) std::_Exit(10);
        mem::commit(kCode, 0x1000u);
        if (!cpu::init()) std::_Exit(11);
        mem::w32(kLoad, 0xE5900000u);  // ldr r0, [r0]
        mem::w32(kLoad + 4, 0xE12FFF1Eu);  // bx lr
        // A recovered fault first, so that Dynarmic's handler is known to be installed and working.
        u32 result = 0;
        if (cpu::try_call(kLoad, {kBad}, result)) std::_Exit(12);
        if (!cpu::try_call(kLoad, {kCode}, result) || result != 0xE5900000u) std::_Exit(13);
        body();
        std::_Exit(0);
    }
    close(fd[1]);
    Outcome out;
    char buf[4096];
    for (ssize_t n; (n = read(fd[0], buf, sizeof buf)) > 0;) out.text.append(buf, size_t(n));
    close(fd[0]);
    waitpid(pid, &out.status, 0);
    return out;
}

void expect(const char* name, const Outcome& out, std::initializer_list<const char*> wanted) {
    std::string missing;
    for (const char* text : wanted)
        if (out.text.find(text) == std::string::npos) missing += std::string("\n  missing: ") + text;
    const bool ended = WIFEXITED(out.status) && WEXITSTATUS(out.status) == 3;
    if (ended && missing.empty()) return;
    throw std::runtime_error(std::string(name) + (ended ? "" : ": did not end through the crash handler") + missing +
                             "\n--- output:\n" + out.text);
}

void host_crash() {
    volatile int* volatile p = nullptr;
    *p = 1;
}

}  // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path() / ("ds_crash_test_" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    int result = 0;
    try {
        const std::string d = dir.string();
        expect("host crash", run(d, host_crash), {"CRASH: fatal signal", "no guest code running on this thread"});
        expect("host crash on another thread", run(d, [] { std::thread(host_crash).join(); }),
               {"CRASH: fatal signal", "no guest code running on this thread"});
        // The port crashing while the game calls it, here with a bad pointer from the game.
        expect("crash in a callback", run(d, [] {
                   const u32 stub = cpu::register_hle("bad_callback", [](cpu::Ctx& c) {
                       volatile u8* volatile p = mem::host(c.arg(0));
                       c.ret(*p);
                   });
                   cpu::call(stub, {kBad});
               }),
               {"CRASH: fatal signal", "guest code running on this thread: "});
        expect("bad read by the game", run(d, [] {
                   mem::w32(kCallback, 0xE5900004u);      // ldr r0, [r0, #4]
                   mem::w32(kCallback + 4, 0xE12FFF1Eu);  // bx lr
                   cpu::call(kCallback, {kBad});
               }),
               {"guest read32 fault at 00000044", "r0  00000040", "CRASH: abort() called"});
        std::cout << "crash signal tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << "crash signal test failed: " << e.what() << "\n";
        result = 1;
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    return result;
}
