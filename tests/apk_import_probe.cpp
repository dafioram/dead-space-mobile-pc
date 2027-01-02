#include "apk.h"
#include "drop_in_import.h"
#include "sha256.h"
#include "cli_arguments.h"
#include <fstream>
#include <filesystem>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    cli::Arguments arguments(argc, argv);
    argc = arguments.count;
    argv = arguments.values;
    if (auto result = apk::import_cli(argc, argv)) return *result;
    if (argc >= 3 && std::string(argv[1]) == "--drop-in") {  // --drop-in EXE_DIR/ [startup options]: the import step of a normal start
        drop_in::Request request{.base = argv[2], .gamedata = std::string(argv[2]) + "gamedata"};
        for (int i = 3; i + 1 < argc; i += 2) {
            const std::string option = argv[i], value = argv[i + 1];
            if (option == "--apk") request.apk = value;
            else if (option == "--ipa") request.ipa = value;
            else if (option == "--assets") request.assets_given = true;
            else if (option == "--game-dir") request.gamedata = value, request.game_dir_given = true;
            else return 2;
        }
        const auto result = drop_in::import_game_data(request);
        std::cout << "\nlast_error=" << apk::last_error() << std::endl;
        return int(result) * 10;  // 0 ok, 10 APK, 20 --ipa, 30 .ipa beside the executable
    }
    if (argc == 3 && std::string(argv[1]) == "--hash") {
        std::string p = argv[2];
        std::ifstream f(std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(p.data()), p.size())), std::ios::binary);
        if (!f) return 2;
        std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(f), {});
        std::cout << sha256::digest(bytes) << '\n';
        return 0;
    }
    if (argc == 4) {
        apk::ImportFaults faults;
        std::string kind = argv[3];
        if (kind == "write") faults.bytes_before_error = 5;
        else if (kind == "close") faults.close_error = true;
        else if (kind == "publish") faults.publish_error = true;
        else return 2;
        return apk::import(argv[1], argv[2], &faults) ? 0 : 1;
    }
    if (argc != 3) return 2;
    return apk::import(argv[1], argv[2]) ? 0 : 1;
}
