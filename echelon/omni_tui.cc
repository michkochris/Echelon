/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 2: ANSI TUI System Rescue Dashboard & Playable Tic-Tac-Toe (Pure C++20)
 *
 * - Filename:    omni_tui.cc
 * - Layer Tier:  Tier 2 (High-Level Heavy Lifters)
 * - Language:    C++20 (-fno-exceptions -fno-rtti, zero external libs)
 * - Description: Implements 'tui' (live /proc system status & rescue console)
 *                and 'tictactoe' (interactive human vs minimax AI / 2-player
 *                ANSI game with safe non-TTY demo mode).
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <iostream>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>
#include <sys/utsname.h>

#include "omni_bridge.h"

namespace {

constexpr std::string_view kReset  = "\033[0m";
constexpr std::string_view kBold   = "\033[1m";
constexpr std::string_view kCyan   = "\033[1;36m";
constexpr std::string_view kGreen  = "\033[1;32m";
constexpr std::string_view kYellow = "\033[1;33m";
constexpr std::string_view kRed    = "\033[1;31m";

const char *tui_basename(const char *path) {
    if (!path) return "";
    const char *slash = std::strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

/* ========================================================================= */
/* TUI: Live /proc System Rescue Dashboard                                   */
/* ========================================================================= */

std::string read_first_line(const char *path) {
    std::ifstream ifs(path);
    std::string line;
    if (ifs.is_open() && std::getline(ifs, line)) return line;
    return "n/a";
}

void read_meminfo(unsigned long &total_kb, unsigned long &avail_kb) {
    total_kb = 0;
    avail_kb = 0;
    std::ifstream ifs("/proc/meminfo");
    std::string line;
    while (std::getline(ifs, line)) {
        unsigned long v = 0;
        if (std::sscanf(line.c_str(), "MemTotal: %lu kB", &v) == 1) total_kb = v;
        else if (std::sscanf(line.c_str(), "MemAvailable: %lu kB", &v) == 1) avail_kb = v;
    }
}

int applet_tui(int argc, char **argv) {
    bool once = !isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO);
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::printf("Usage: tui [--once]\nLive zero-dependency ANSI system rescue dashboard\n");
            return 0;
        }
        if (std::strcmp(argv[i], "--once") == 0 || std::strcmp(argv[i], "-1") == 0) {
            once = true;
        }
    }

    for (;;) {
        struct utsname uts;
        std::memset(&uts, 0, sizeof(uts));
        (void)uname(&uts);

        unsigned long mem_total = 0, mem_avail = 0;
        read_meminfo(mem_total, mem_avail);
        unsigned long mem_used = (mem_total >= mem_avail) ? (mem_total - mem_avail) : 0;

        double up_sec = 0.0;
        {
            std::string up_line = read_first_line("/proc/uptime");
            (void)std::sscanf(up_line.c_str(), "%lf", &up_sec);
        }
        std::string load_avg = read_first_line("/proc/loadavg");

        if (isatty(STDOUT_FILENO)) {
            std::cout << "\033[2J\033[H";
        }
        std::cout << kCyan << kBold
                  << "+--------------------------------------------------------------------+\n"
                  << "|  OMNIVAULT / UPPER ECHELON — SYSTEM RESCUE CONSOLE (Zero-Dep TUI)  |\n"
                  << "+--------------------------------------------------------------------+\n"
                  << kReset;
        std::cout << kGreen << "  Host / Kernel : " << kReset
                  << uts.nodename << " (" << uts.sysname << " " << uts.release << " " << uts.machine << ")\n";
        std::cout << kGreen << "  Uptime        : " << kReset
                  << static_cast<unsigned long>(up_sec) << " seconds\n";
        std::cout << kGreen << "  Load Average  : " << kReset << load_avg << "\n";
        std::cout << kGreen << "  Memory        : " << kReset
                  << (mem_used / 1024UL) << " MiB used / " << (mem_total / 1024UL)
                  << " MiB total (" << (mem_avail / 1024UL) << " MiB available)\n";

        std::ifstream ndev("/proc/net/dev");
        if (ndev.is_open()) {
            std::cout << kYellow << "\n  Network Interfaces (/proc/net/dev):\n" << kReset;
            std::string line;
            int ln = 0;
            while (std::getline(ndev, line)) {
                ln++;
                if (ln <= 2) continue;
                size_t colon = line.find(':');
                if (colon == std::string::npos) continue;
                std::string ifname = line.substr(0, colon);
                size_t first = ifname.find_first_not_of(" \t");
                if (first != std::string::npos) ifname = ifname.substr(first);
                unsigned long rx = 0, tx = 0, dummy = 0;
                if (std::sscanf(line.c_str() + colon + 1,
                                "%lu %lu %lu %lu %lu %lu %lu %lu %lu",
                                &rx, &dummy, &dummy, &dummy, &dummy, &dummy, &dummy, &dummy, &tx) == 9) {
                    std::printf("    %-12s  RX: %10lu B   TX: %10lu B\n", ifname.c_str(), rx, tx);
                }
            }
        }
        std::cout << kCyan
                  << "+--------------------------------------------------------------------+\n"
                  << kReset;

        if (once) break;
        std::cout << "  Press [r] to refresh or [q] to quit: " << std::flush;
        std::string cmd;
        if (!std::getline(std::cin, cmd)) break;
        if (!cmd.empty() && (cmd[0] == 'q' || cmd[0] == 'Q')) break;
    }
    return 0;
}

/* ========================================================================= */
/* TICTACTOE: Playable Human vs Unbeatable Minimax AI (or 2-Player Mode)     */
/* ========================================================================= */

char ttt_winner(const char b[9]) {
    static const int lines[8][3] = {
        {0,1,2},{3,4,5},{6,7,8},
        {0,3,6},{1,4,7},{2,5,8},
        {0,4,8},{2,4,6}
    };
    for (int i = 0; i < 8; ++i) {
        char c = b[lines[i][0]];
        if ((c == 'X' || c == 'O') && c == b[lines[i][1]] && c == b[lines[i][2]]) {
            return c;
        }
    }
    return 0;
}

bool ttt_full(const char b[9]) {
    for (int i = 0; i < 9; ++i) {
        if (b[i] != 'X' && b[i] != 'O') return false;
    }
    return true;
}

int ttt_minimax(char b[9], bool is_ai) {
    char w = ttt_winner(b);
    if (w == 'O') return 10;
    if (w == 'X') return -10;
    if (ttt_full(b)) return 0;

    int best = is_ai ? -100 : 100;
    for (int i = 0; i < 9; ++i) {
        if (b[i] == 'X' || b[i] == 'O') continue;
        char saved = b[i];
        b[i] = is_ai ? 'O' : 'X';
        int score = ttt_minimax(b, !is_ai);
        b[i] = saved;
        if (is_ai) { if (score > best) best = score; }
        else       { if (score < best) best = score; }
    }
    return best;
}

int ttt_best_ai_move(char b[9]) {
    int best_score = -100;
    int best_move = -1;
    for (int i = 0; i < 9; ++i) {
        if (b[i] == 'X' || b[i] == 'O') continue;
        char saved = b[i];
        b[i] = 'O';
        int score = ttt_minimax(b, false);
        b[i] = saved;
        if (score > best_score) {
            best_score = score;
            best_move = i;
        }
    }
    return best_move;
}

void ttt_render(const char b[9]) {
    auto cell = [&](char c) {
        if (c == 'X') std::cout << kGreen << 'X' << kReset;
        else if (c == 'O') std::cout << kRed << 'O' << kReset;
        else std::cout << kCyan << c << kReset;
    };
    std::cout << "\n";
    for (int r = 0; r < 3; ++r) {
        std::cout << "    ";
        cell(b[r * 3 + 0]); std::cout << " | ";
        cell(b[r * 3 + 1]); std::cout << " | ";
        cell(b[r * 3 + 2]); std::cout << "\n";
        if (r < 2) std::cout << "   ---|---|---\n";
    }
    std::cout << "\n";
}

int applet_tictactoe(int argc, char **argv) {
    bool two_player = false;
    bool demo_mode = !isatty(STDIN_FILENO);
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::printf("Usage: tictactoe [-2] [--demo]\nInteractive ANSI Tic-Tac-Toe (Human vs Minimax AI, or -2 for 2-player)\n");
            return 0;
        }
        if (std::strcmp(argv[i], "-2") == 0) two_player = true;
        else if (std::strcmp(argv[i], "--demo") == 0) demo_mode = true;
    }

    char board[9] = {'1','2','3','4','5','6','7','8','9'};
    std::cout << kYellow << "[Omnivault Tic-Tac-Toe] "
              << (demo_mode ? "Automated Minimax Demo" : (two_player ? "2-Player Mode" : "Human (X) vs Minimax AI (O)"))
              << "\n" << kReset;

    char turn = 'X';
    for (;;) {
        ttt_render(board);
        char w = ttt_winner(board);
        if (w) {
            std::cout << kGreen << "Winner: " << w << "!\n" << kReset;
            return 0;
        }
        if (ttt_full(board)) {
            std::cout << kYellow << "Game over: Draw!\n" << kReset;
            return 0;
        }

        if (demo_mode) {
            int mv = -1;
            if (turn == 'O') {
                mv = ttt_best_ai_move(board);
            } else {
                for (int i = 0; i < 9; ++i) {
                    if (board[i] != 'X' && board[i] != 'O') { mv = i; break; }
                }
            }
            if (mv < 0) break;
            board[mv] = turn;
            turn = (turn == 'X') ? 'O' : 'X';
            continue;
        }

        if (!two_player && turn == 'O') {
            int mv = ttt_best_ai_move(board);
            if (mv >= 0) {
                board[mv] = 'O';
                std::cout << "AI plays cell " << (mv + 1) << "\n";
            }
            turn = 'X';
            continue;
        }

        std::cout << "Player " << turn << " move (1-9, q to quit): " << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) return 0;
        if (!line.empty() && (line[0] == 'q' || line[0] == 'Q')) return 0;
        int cell = std::atoi(line.c_str()) - 1;
        if (cell < 0 || cell >= 9 || board[cell] == 'X' || board[cell] == 'O') {
            std::cout << kRed << "Invalid move, pick an open square 1-9.\n" << kReset;
            continue;
        }
        board[cell] = turn;
        turn = (turn == 'X') ? 'O' : 'X';
    }
    return 0;
}

} /* namespace */

extern "C" int omni_tui_main(int argc, char **argv) {
    if (argc < 1) return 1;
    const char *prog = tui_basename(argv[0]);
    if (std::strcmp(prog, "tictactoe") == 0) return applet_tictactoe(argc, argv);
    if (std::strcmp(prog, "tui") == 0)       return applet_tui(argc, argv);

    if (argc > 1) {
        if (std::strcmp(argv[1], "tictactoe") == 0) return applet_tictactoe(argc - 1, argv + 1);
        if (std::strcmp(argv[1], "tui") == 0)       return applet_tui(argc - 1, argv + 1);
    }
    return applet_tui(argc, argv);
}
