/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 2: Text Search & Stream Editor / The Deep Space Beacon (Pure C++20)
 *
 * - Filename:    omni_quasar.cc
 * - Layer Tier:  Tier 2 (High-Level Heavy Lifters)
 * - Language:    C++20 (-fno-exceptions -fno-rtti)
 * - Description: Implements high-performance text search ('grep') and stream
 *                editor ('sed') processing engines using zero-copy string views.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#include <iostream>
#include <string>
#include <string_view>
#include <fstream>
#include <cstring>
#include "omni_bridge.h"

static int applet_grep(int argc, char **argv) {
    if (argc < 2) {
        std::cerr << "Usage: grep <pattern> [file]\n";
        return 1;
    }

    std::string_view pattern(argv[1]);

    if (argc < 3) {
        /* Read from stdin */
        std::string line;
        while (std::getline(std::cin, line)) {
            if (std::string_view(line).find(pattern) != std::string_view::npos) {
                std::cout << line << "\n";
            }
        }
        return 0;
    }

    const char *filepath = argv[2];
    std::ifstream file(filepath);
    if (!file.is_open()) {
        std::cerr << "omnivault grep: " << filepath << ": No such file or directory\n";
        return 1;
    }

    std::string line;
    while (std::getline(file, line)) {
        if (std::string_view(line).find(pattern) != std::string_view::npos) {
            std::cout << line << "\n";
        }
    }
    return 0;
}

static int applet_sed(int argc, char **argv) {
    if (argc < 2) {
        std::cerr << "Usage: sed 's/old/new/' [file]\n";
        return 1;
    }

    std::string_view expr(argv[1]);
    /* Simple s/old/new/ parser */
    if (expr.empty() || expr[0] != 's' || expr.size() < 4) {
        std::cerr << "omnivault sed: only basic 's/old/new/' expressions supported currently\n";
        return 1;
    }

    char delim = expr[1];
    size_t second_delim = expr.find(delim, 2);
    size_t third_delim = expr.find(delim, second_delim + 1);

    if (second_delim == std::string_view::npos || third_delim == std::string_view::npos) {
        std::cerr << "omnivault sed: invalid expression format\n";
        return 1;
    }

    std::string_view old_str = expr.substr(2, second_delim - 2);
    std::string_view new_str = expr.substr(second_delim + 1, third_delim - (second_delim + 1));

    auto process_stream = [&](std::istream &in) {
        std::string line;
        while (std::getline(in, line)) {
            size_t pos = line.find(old_str);
            if (pos != std::string::npos) {
                line.replace(pos, old_str.size(), new_str);
            }
            std::cout << line << "\n";
        }
    };

    if (argc < 3) {
        process_stream(std::cin);
        return 0;
    }

    const char *filepath = argv[2];
    std::ifstream file(filepath);
    if (!file.is_open()) {
        std::cerr << "omnivault sed: " << filepath << ": No such file or directory\n";
        return 1;
    }
    process_stream(file);
    return 0;
}

extern "C" int omni_quasar_main(int argc, char **argv) {
    if (argc < 1) return 1;

    const char *slash = std::strrchr(argv[0], '/');
    const char *prog = slash ? slash + 1 : argv[0];

    if (std::strcmp(prog, "grep") == 0 || std::strcmp(prog, "egrep") == 0 || std::strcmp(prog, "fgrep") == 0) return applet_grep(argc, argv);
    if (std::strcmp(prog, "sed") == 0)  return applet_sed(argc, argv);

    if (argc > 1) {
        if (std::strcmp(argv[1], "grep") == 0 || std::strcmp(argv[1], "egrep") == 0 || std::strcmp(argv[1], "fgrep") == 0) return applet_grep(argc - 1, argv + 1);
        if (std::strcmp(argv[1], "sed") == 0)  return applet_sed(argc - 1, argv + 1);
    }

    return applet_grep(argc, argv);
}
