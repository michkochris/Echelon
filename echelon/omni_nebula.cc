/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 2: Omniash POSIX Shell & Command Center (Pure C++20)
 *
 * - Filename:    omni_nebula.cc
 * - Layer Tier:  Tier 2 (High-Level Heavy Lifters)
 * - Language:    C++20 (-fno-exceptions -fno-rtti, zero <iostream>)
 * - Description: POSIX-compatible shell with quote-aware expansion, -c flag,
 *                pipelines, redirection, internal applet dispatch, Stage 3
 *                Echelon rescue handoff, and raw termios TAB autocomplete.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <vector>
#include "omni_cli.h"

#include "omni_bridge.h"

extern "C" {
#include "omnivault.h"
}

namespace {

/* Stage 3 exit-code handoff protocol (matches omni_solaris.c) */
constexpr int kRescueExitRetryS1  = 0;
constexpr int kRescueExitColdplug = 10;
constexpr int kRescueExitStayS2   = 20;
constexpr int kRescueExitReboot   = 30;

int  g_last_status = 0;
bool g_rescue_mode = false;

struct Candidate {
    std::string   text;
    unsigned char kind;
};

struct CandidateCollector {
    std::vector<Candidate> items;
    static constexpr size_t kMaxItems = 64;

    bool contains(std::string_view sv) const {
        for (const auto &c : items) {
            if (c.text == sv) return true;
        }
        return false;
    }
};

int collect_candidate_cb(const char *cand, unsigned char kind, void *ctx) {
    auto *col = static_cast<CandidateCollector *>(ctx);
    if (!cand || cand[0] == '\0') return 0;
    if (col->items.size() >= CandidateCollector::kMaxItems) return 1;
    if (!col->contains(cand)) {
        col->items.push_back(Candidate{std::string(cand), kind});
    }
    return 0;
}

void write_all(int fd, std::string_view sv) {
    ssize_t unused = write(fd, sv.data(), sv.size());
    (void)unused;
}

int handle_echelon_builtin(const std::vector<std::string> &tokens) {
    if (tokens.size() < 2 || tokens[1] == "help") {
        dprintf(1,
                "Echelon PID 1 Rescue Control:\n"
                "  echelon status   - Show fault telemetry from Solarus\n"
                "  echelon retry    - Exit (0)  -> re-verify VFS & restart Titan\n"
                "  echelon coldplug - Exit (10) -> re-scan /sys/devices & restart Titan\n"
                "  echelon stage2   - Exit (20) -> stay in Stage 2 Degraded C89 Floor\n"
                "  echelon reboot   - Exit (30) -> sync & clean reboot\n");
        return 0;
    }

    const std::string &sub = tokens[1];
    if (sub == "status") {
        const char *reason = std::getenv("ECHELON_FAULT_REASON");
        const char *err    = std::getenv("ECHELON_FAULT_ERRNO");
        dprintf(1, "Echelon Mode   : %s\n", g_rescue_mode ? "STAGE 3 RESCUE TRAP" : "NORMAL");
        dprintf(1, "Fault Reason   : %s\n", reason ? reason : "none");
        dprintf(1, "Fault Errno    : %s\n", err ? err : "0");
        dprintf(1, "Shell PID/PPID : %d / %d\n", static_cast<int>(getpid()), static_cast<int>(getppid()));
        return 0;
    }
    if (sub == "retry") {
        dprintf(1, "[omniash] Handing back to Solarus (retry Stage 1)...\n");
        std::_Exit(kRescueExitRetryS1);
    }
    if (sub == "coldplug") {
        dprintf(1, "[omniash] Handing back to Solarus (coldplug re-enumeration)...\n");
        std::_Exit(kRescueExitColdplug);
    }
    if (sub == "stage2") {
        dprintf(1, "[omniash] Handing back to Solarus (Stage 2 Degraded Floor)...\n");
        std::_Exit(kRescueExitStayS2);
    }
    if (sub == "reboot") {
        dprintf(1, "[omniash] Handing back to Solarus (clean reboot)...\n");
        std::_Exit(kRescueExitReboot);
    }

    dprintf(2, "omniash: echelon: unknown subcommand '%s' (try 'echelon help')\n", sub.c_str());
    return 1;
}

/* Quote-aware tokenizer & variable expansion ('...' literal, "..." & unquoted expand) */
std::vector<std::string> tokenize_line(std::string_view line) {
    std::vector<std::string> tokens;
    std::string current;
    bool in_single = false;
    bool in_double = false;
    bool has_token = false;

    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];

        if (in_single) {
            if (c == '\'') {
                in_single = false;
            } else {
                current += c;
            }
            continue;
        }

        if (c == '\'' && !in_double) {
            in_single = true;
            has_token = true;
            continue;
        }
        if (c == '"') {
            in_double = !in_double;
            has_token = true;
            continue;
        }

        if (c == '$' && i + 1 < line.size()) {
            char next = line[i + 1];
            if (next == '?') {
                char num[16];
                std::snprintf(num, sizeof(num), "%d", g_last_status);
                current += num;
                has_token = true;
                ++i;
                continue;
            }
            if (std::isalpha(static_cast<unsigned char>(next)) || next == '_') {
                size_t start = i + 1;
                size_t end = start;
                while (end < line.size() &&
                       (std::isalnum(static_cast<unsigned char>(line[end])) || line[end] == '_')) {
                    ++end;
                }
                std::string var_name(line.substr(start, end - start));
                const char *val = std::getenv(var_name.c_str());
                if (val) current += val;
                has_token = true;
                i = end - 1;
                continue;
            }
        }

        if (!in_double) {
            if (c == '|' || c == '>') {
                if (has_token) {
                    tokens.push_back(std::move(current));
                    current.clear();
                    has_token = false;
                }
                tokens.emplace_back(1, c);
                continue;
            }
            if (std::isspace(static_cast<unsigned char>(c))) {
                if (has_token) {
                    tokens.push_back(std::move(current));
                    current.clear();
                    has_token = false;
                }
                continue;
            }
        }

        current += c;
        has_token = true;
    }

    if (has_token) {
        tokens.push_back(std::move(current));
    }
    return tokens;
}

int execute_single_command(const std::vector<std::string> &tokens) {
    if (tokens.empty()) return 0;

    const std::string &cmd = tokens[0];

    if (cmd == "echelon") {
        return handle_echelon_builtin(tokens);
    }
    if (cmd == "exit") {
        int code = (tokens.size() > 1) ? std::atoi(tokens[1].c_str()) : g_last_status;
        std::_Exit(code);
    }
    if (cmd == "cd") {
        const char *target = (tokens.size() > 1) ? tokens[1].c_str() : std::getenv("HOME");
        if (!target) target = "/";
        if (chdir(target) != 0) {
            dprintf(2, "omniash: cd: %s: %s\n", target, std::strerror(errno));
            return 1;
        }
        return 0;
    }
    if (cmd == "export") {
        if (tokens.size() < 2) {
            dprintf(2, "omniash: export: usage: export NAME=VALUE\n");
            return 1;
        }
        size_t eq = tokens[1].find('=');
        if (eq == std::string::npos) {
            dprintf(2, "omniash: export: invalid assignment\n");
            return 1;
        }
        std::string name = tokens[1].substr(0, eq);
        std::string val  = tokens[1].substr(eq + 1);
        if (setenv(name.c_str(), val.c_str(), 1) != 0) {
            dprintf(2, "omniash: export: %s\n", std::strerror(errno));
            return 1;
        }
        return 0;
    }
    if (cmd == "env") {
        for (char **e = environ; *e != nullptr; ++e) {
            dprintf(1, "%s\n", *e);
        }
        return 0;
    }

    std::vector<char *> c_argv;
    c_argv.reserve(tokens.size() + 1);
    for (const auto &t : tokens) {
        c_argv.push_back(const_cast<char *>(t.c_str()));
    }
    c_argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        dprintf(2, "omniash: fork: %s\n", std::strerror(errno));
        return 1;
    }
    if (pid == 0) {
        int rc = omni_dispatch_call(cmd.c_str(), static_cast<int>(tokens.size()), c_argv.data());
        if (rc >= 0) {
            std::_Exit(rc);
        }
        execvp(cmd.c_str(), c_argv.data());
        dprintf(2, "omniash: %s: %s\n", cmd.c_str(), std::strerror(errno));
        std::_Exit(127);
    }

    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

int execute_command(const std::vector<std::string> &tokens) {
    if (tokens.empty()) return 0;

    auto pipe_it = std::find(tokens.begin(), tokens.end(), "|");
    if (pipe_it != tokens.end()) {
        std::vector<std::string> left(tokens.begin(), pipe_it);
        std::vector<std::string> right(pipe_it + 1, tokens.end());

        int fds[2];
        if (pipe(fds) < 0) {
            dprintf(2, "omniash: pipe: %s\n", std::strerror(errno));
            return 1;
        }

        pid_t p1 = fork();
        if (p1 == 0) {
            dup2(fds[1], STDOUT_FILENO);
            close(fds[0]);
            close(fds[1]);
            std::_Exit(execute_command(left));
        }

        pid_t p2 = fork();
        if (p2 == 0) {
            dup2(fds[0], STDIN_FILENO);
            close(fds[0]);
            close(fds[1]);
            std::_Exit(execute_command(right));
        }

        close(fds[0]);
        close(fds[1]);
        int st1 = 0, st2 = 0;
        waitpid(p1, &st1, 0);
        waitpid(p2, &st2, 0);
        return WIFEXITED(st2) ? WEXITSTATUS(st2) : 1;
    }

    auto red_it = std::find(tokens.begin(), tokens.end(), ">");
    if (red_it != tokens.end() && red_it + 1 != tokens.end()) {
        std::vector<std::string> cmd_tokens(tokens.begin(), red_it);
        const std::string &outfile = *(red_it + 1);

        int fd = open(outfile.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            dprintf(2, "omniash: %s: %s\n", outfile.c_str(), std::strerror(errno));
            return 1;
        }

        pid_t pid = fork();
        if (pid == 0) {
            dup2(fd, STDOUT_FILENO);
            close(fd);
            std::_Exit(execute_single_command(cmd_tokens));
        }

        close(fd);
        int status = 0;
        waitpid(pid, &status, 0);
        return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }

    return execute_single_command(tokens);
}

int execute_line(std::string_view line) {
    size_t start = line.find_first_not_of(" \t\r\n");
    if (start == std::string_view::npos || line[start] == '#') {
        return g_last_status;
    }
    auto tokens = tokenize_line(line.substr(start));
    if (!tokens.empty()) {
        g_last_status = execute_command(tokens);
    }
    return g_last_status;
}

/* Raw termios interactive line editor with inline ANSI TAB dropdown */
void render_prompt(const std::string &line) {
    char cwd[512];
    write_all(1, "\r\x1b[2K");
    if (g_rescue_mode) {
        if (getcwd(cwd, sizeof(cwd)) != nullptr) {
            dprintf(1, "\x1b[1;31m[RESCUE] omniash:\x1b[0m\x1b[1;34m%s\x1b[0m# %s", cwd, line.c_str());
        } else {
            dprintf(1, "\x1b[1;31m[RESCUE] omniash#\x1b[0m %s", line.c_str());
        }
        return;
    }
    if (getcwd(cwd, sizeof(cwd)) != nullptr) {
        dprintf(1, "\x1b[1;36momniash:\x1b[0m\x1b[1;34m%s\x1b[0m$ %s", cwd, line.c_str());
    } else {
        dprintf(1, "omniash$ %s", line.c_str());
    }
}

void render_dropdown(const std::vector<Candidate> &cands, size_t selected) {
    write_all(1, "\x1b[s\n\x1b[0J");
    size_t limit = std::min<size_t>(cands.size(), 12);
    for (size_t i = 0; i < limit; ++i) {
        if (i == selected) {
            dprintf(1, " \x1b[7m%s\x1b[0m ", cands[i].text.c_str());
        } else {
            dprintf(1, " %s ", cands[i].text.c_str());
        }
    }
    if (cands.size() > limit) {
        dprintf(1, " (+%zu more)", cands.size() - limit);
    }
    write_all(1, "\x1b[u");
}

void clear_dropdown() {
    write_all(1, "\x1b[s\n\x1b[0J\x1b[u");
}

bool read_interactive_line(std::string &out_line) {
    termios orig{};
    if (tcgetattr(STDIN_FILENO, &orig) < 0) return false;

    termios raw = orig;
    raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
    raw.c_cc[VMIN]  = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);

    out_line.clear();
    CandidateCollector menu;
    size_t menu_idx = 0;
    bool menu_open = false;

    render_prompt(out_line);

    char c = 0;
    bool got_line = false;
    while (read(STDIN_FILENO, &c, 1) == 1) {
        if (c == '\r' || c == '\n') {
            if (menu_open && !menu.items.empty()) {
                size_t word_start = out_line.find_last_of(" \t");
                word_start = (word_start == std::string::npos) ? 0 : word_start + 1;
                out_line.replace(word_start, out_line.size() - word_start, menu.items[menu_idx].text);
                clear_dropdown();
                menu_open = false;
                render_prompt(out_line);
                continue;
            }
            clear_dropdown();
            write_all(1, "\n");
            got_line = true;
            break;
        }
        if (c == 4) { /* Ctrl-D */
            if (out_line.empty()) {
                clear_dropdown();
                write_all(1, "\n");
                break;
            }
            continue;
        }
        if (c == 3) { /* Ctrl-C */
            clear_dropdown();
            out_line.clear();
            write_all(1, "^C\n");
            got_line = true;
            break;
        }
        if (c == 127 || c == '\b') { /* Backspace */
            if (!out_line.empty()) out_line.pop_back();
            if (menu_open) {
                clear_dropdown();
                menu_open = false;
            }
            render_prompt(out_line);
            continue;
        }
        if (c == '\t') { /* TAB: Dual-pipeline binary autocomplete */
            if (menu_open && !menu.items.empty()) {
                menu_idx = (menu_idx + 1) % menu.items.size();
                render_dropdown(menu.items, menu_idx);
                continue;
            }

            size_t word_start = out_line.find_last_of(" \t");
            bool is_first_token = (word_start == std::string::npos);
            size_t start_pos = is_first_token ? 0 : word_start + 1;
            std::string prefix = out_line.substr(start_pos);

            menu.items.clear();
            menu_idx = 0;

            if (is_first_token && prefix.find('/') == std::string::npos) {
                omni_index_complete(prefix.c_str(), collect_candidate_cb, &menu);
                omni_cli_query_bins(prefix.c_str(), collect_candidate_cb, &menu);
            } else {
                omni_cli_query_line(out_line.c_str(), collect_candidate_cb, &menu);
            }

            if (menu.items.size() == 1) {
                out_line.replace(start_pos, out_line.size() - start_pos, menu.items[0].text);
                if (!out_line.empty() &&
                    out_line.back() != '/' &&
                    out_line.back() != '=' &&
                    out_line.back() != ':') {
                    out_line += ' ';
                }
                render_prompt(out_line);
            } else if (menu.items.size() > 1) {
                menu_open = true;
                render_dropdown(menu.items, menu_idx);
            }
            continue;
        }
        if (c == '\x1b') { /* Consume basic escape sequences */
            char seq[2];
            if (read(STDIN_FILENO, &seq[0], 1) == 1 && seq[0] == '[') {
                if (read(STDIN_FILENO, &seq[1], 1) == 1 && menu_open && !menu.items.empty()) {
                    if (seq[1] == 'C' || seq[1] == 'B') {
                        menu_idx = (menu_idx + 1) % menu.items.size();
                        render_dropdown(menu.items, menu_idx);
                    } else if (seq[1] == 'D' || seq[1] == 'A') {
                        menu_idx = (menu_idx + menu.items.size() - 1) % menu.items.size();
                        render_dropdown(menu.items, menu_idx);
                    }
                }
            }
            continue;
        }
        if (static_cast<unsigned char>(c) >= 32) {
            if (menu_open) {
                clear_dropdown();
                menu_open = false;
            }
            out_line += c;
            render_prompt(out_line);
        }
    }

    tcsetattr(STDIN_FILENO, TCSANOW, &orig);
    return got_line;
}

int run_script_file(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        dprintf(2, "omniash: cannot open %s: %s\n", path, std::strerror(errno));
        return 1;
    }

    std::string content;
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        content.append(buf, static_cast<size_t>(n));
    }
    close(fd);

    std::string_view rem(content);
    while (!rem.empty()) {
        size_t nl = rem.find('\n');
        std::string_view line = (nl == std::string_view::npos) ? rem : rem.substr(0, nl);
        rem.remove_prefix((nl == std::string_view::npos) ? rem.size() : nl + 1);
        execute_line(line);
    }
    return g_last_status;
}

} /* namespace */

extern "C" int omni_nebula_main(int argc, char **argv) {
    const char *fault_reason = std::getenv("ECHELON_FAULT_REASON");
    const char *fault_errno  = std::getenv("ECHELON_FAULT_ERRNO");
    g_rescue_mode = (fault_reason != nullptr && fault_reason[0] != '\0');

    /* -c "<command>" mode (required for POSIX /bin/sh, make, system()) */
    if (argc >= 3 && std::string_view(argv[1]) == "-c") {
        return execute_line(argv[2]);
    }

    /* Batch script file mode */
    if (argc > 1) {
        return run_script_file(argv[1]);
    }

    /* Non-TTY stdin pipe mode */
    if (!isatty(STDIN_FILENO)) {
        std::string content;
        char buf[4096];
        ssize_t n;
        while ((n = read(STDIN_FILENO, buf, sizeof(buf))) > 0) {
            content.append(buf, static_cast<size_t>(n));
        }
        std::string_view rem(content);
        while (!rem.empty()) {
            size_t nl = rem.find('\n');
            std::string_view line = (nl == std::string_view::npos) ? rem : rem.substr(0, nl);
            rem.remove_prefix((nl == std::string_view::npos) ? rem.size() : nl + 1);
            execute_line(line);
        }
        return g_last_status;
    }

    /* Interactive TTY mode */
    if (g_rescue_mode) {
        dprintf(1, "\x1b[1;31m=== ECHELON /INIT STAGE 3 RESCUE CONSOLE (omniash) ===\x1b[0m\n");
        dprintf(1, "Fault  : %s (errno=%s)\n", fault_reason, fault_errno ? fault_errno : "0");
        dprintf(1, "Type 'echelon help' to steer PID 1 (retry | coldplug | stage2 | reboot).\n");
    } else {
        dprintf(1, "Omniash — POSIX / Bash-Compatible Shell (Dual Binary Autocomplete Active)\n");
    }

    std::string line;
    while (read_interactive_line(line)) {
        if (!line.empty()) {
            execute_line(line);
        }
    }
    return g_last_status;
}
