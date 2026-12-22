#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace cli {
// The port's path APIs use UTF-8. Do not reinterpret Windows ANSI argv bytes as
// UTF-8 when an APK/destination contains non-ASCII characters.
struct Arguments {
    int count;
    char** values;
    std::vector<std::string> storage;
    std::vector<char*> pointers;
    Arguments(int argc, char** argv) : count(argc), values(argv) {
#ifdef _WIN32
        int n = 0;
        wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &n);
        if (!wide) return;
        for (int i = 0; i < n; i++) {
            int bytes = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string text(size_t(bytes), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.data(), bytes, nullptr, nullptr);
            if (!text.empty()) text.pop_back();
            storage.push_back(std::move(text));
        }
        LocalFree(wide);
        for (auto& s : storage) pointers.push_back(s.data());
        pointers.push_back(nullptr);
        count = n;
        values = pointers.data();
#endif
    }
};

// --apk, --ipa and --game-dir take their value as the next argument or after an equals sign (launchers can leave
// out an optional file together with its flag when both are one argument). Returns false if argv[i] is another
// argument; otherwise `i` is moved to the last argument used.
struct FileOption {
    std::string name, value;  // name without the value, e.g. "--apk"; an empty value means it is missing
};
inline bool file_option(int argc, char* const argv[], int& i, FileOption& out) {
    const std::string_view arg = argv[i];
    for (const std::string_view name : {std::string_view("--apk"), std::string_view("--ipa"), std::string_view("--game-dir")}) {
        if (!arg.starts_with(name)) continue;
        const std::string_view rest = arg.substr(name.size());
        if (rest.starts_with('=')) {
            out = {std::string(name), std::string(rest.substr(1))};
            return true;
        }
        if (!rest.empty()) continue;
        out = {std::string(name), ""};
        // (the next option is not a value: "--apk --game-dir X" has none)
        if (i + 1 < argc && !std::string_view(argv[i + 1]).starts_with("--")) out.value = argv[++i];
        return true;
    }
    return false;
}
}  // namespace cli
