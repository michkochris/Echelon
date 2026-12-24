/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 2/3: Interactive Pagers ('more', 'less'), Rescue 'vi', & epoll Engine
 *
 * - Filename:    omni_horizon.cc
 * - Layer Tier:  Tier 2/3 (C++20 -fno-exceptions -fno-rtti, zero external libs)
 * - Description: Preserves the horizon_session_* epoll C ABI and implements
 *                clean-room POSIX raw-termios 'more'/'less' pagers and a
 *                full rescue modal 'vi' editor (Normal/Insert/Command modes,
 *                hjkl/arrows, i/a/I/A/o/O/x/dd/yy/p/P/J/r/u, /search, :w/:q/
 *                :q!/:wq/:x/:%s///g, and scripted -c command execution).
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#include "omni_bridge.h"

#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <fstream>
#include <iostream>
#include <algorithm>
#include <span>

/* ========================================================================= */
/* Preserved Horizon epoll Session C ABI                                     */
/* ========================================================================= */

struct HorizonProtocolEngine {
    virtual ~HorizonProtocolEngine() = default;
    virtual horizon_status_t submit_stream(const horizon_req_t *req, horizon_header_fn header_cb, horizon_data_sink_fn data_sink_cb, void *user_data) = 0;
    virtual void on_readable() = 0;
    virtual void on_writable() = 0;
    virtual void on_timer(uint64_t now_ms) = 0;
    virtual void cancel() = 0;
};

class ScopedFd {
    int fd_;
public:
    explicit ScopedFd(int fd = -1) : fd_(fd) {}
    ~ScopedFd() { if (fd_ >= 0) close(fd_); }
    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;
    ScopedFd(ScopedFd&& o) noexcept : fd_(o.fd_) { o.fd_ = -1; }
    ScopedFd& operator=(ScopedFd&& o) noexcept {
        if (this != &o) {
            if (fd_ >= 0) close(fd_);
            fd_ = o.fd_;
            o.fd_ = -1;
        }
        return *this;
    }
    int get() const { return fd_; }
    int release() { int f = fd_; fd_ = -1; return f; }
};

struct horizon_session {
    ScopedFd epoll_fd;
    std::vector<std::unique_ptr<HorizonProtocolEngine>> engines;
    bool active_run = false;
};

/* ========================================================================= */
/* Terminal / Raw Mode Helpers (Zero ncurses, pure POSIX termios + ANSI)     */
/* ========================================================================= */

namespace {

const char *horizon_basename(const char *path) {
    if (!path) return "";
    const char *slash = std::strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

class RawTerminal {
    int fd_ = -1;
    bool active_ = false;
    bool alt_screen_ = false;
    struct termios orig_;
public:
    RawTerminal() = default;
    ~RawTerminal() { restore(); }
    RawTerminal(const RawTerminal &) = delete;
    RawTerminal &operator=(const RawTerminal &) = delete;

    bool enter(int tty_fd, bool use_alt_screen) {
        if (tty_fd < 0 || !isatty(tty_fd)) return false;
        if (tcgetattr(tty_fd, &orig_) != 0) return false;
        struct termios raw = orig_;
        raw.c_iflag &= static_cast<tcflag_t>(~(ICRNL | IXON));
        raw.c_lflag &= static_cast<tcflag_t>(~(ECHO | ICANON | IEXTEN));
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(tty_fd, TCSAFLUSH, &raw) != 0) return false;
        fd_ = tty_fd;
        active_ = true;
        if (use_alt_screen) {
            const char *seq = "\033[?1049h\033[2J\033[H";
            (void)write(STDOUT_FILENO, seq, std::strlen(seq));
            alt_screen_ = true;
        }
        return true;
    }

    void restore() {
        if (alt_screen_) {
            const char *seq = "\033[?25h\033[?1049l";
            (void)write(STDOUT_FILENO, seq, std::strlen(seq));
            alt_screen_ = false;
        }
        if (active_ && fd_ >= 0) {
            (void)tcsetattr(fd_, TCSAFLUSH, &orig_);
            active_ = false;
        }
    }
};

void get_term_size(int &rows, int &cols) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_col > 0) {
        rows = ws.ws_row;
        cols = ws.ws_col;
    } else {
        rows = 24;
        cols = 80;
    }
}

enum KeyCode : int {
    KEY_NONE = 0,
    KEY_UP = 1000,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_PGUP,
    KEY_PGDN,
    KEY_HOME,
    KEY_END,
    KEY_DEL
};

static int g_key_pb_buf[8];
static int g_key_pb_len = 0;

void pushback_key(int k) {
    if (g_key_pb_len < 8) {
        g_key_pb_buf[g_key_pb_len++] = k;
    }
}

bool read_byte_timeout(int fd, unsigned char &out, int timeout_ms) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    if (poll(&pfd, 1, timeout_ms) <= 0) return false;
    return read(fd, &out, 1) == 1;
}

int read_key(int fd) {
    if (g_key_pb_len > 0) {
        int k = g_key_pb_buf[0];
        for (int i = 1; i < g_key_pb_len; ++i) g_key_pb_buf[i - 1] = g_key_pb_buf[i];
        g_key_pb_len--;
        return k;
    }

    unsigned char c = 0;
    ssize_t n = read(fd, &c, 1);
    if (n <= 0) return KEY_NONE;
    if (c != 0x1B) return static_cast<int>(c);

    unsigned char b1 = 0;
    if (!read_byte_timeout(fd, b1, 35)) {
        return 0x1B;
    }
    if (b1 != '[') {
        pushback_key(static_cast<int>(b1));
        return 0x1B;
    }

    unsigned char b2 = 0;
    if (!read_byte_timeout(fd, b2, 35)) {
        pushback_key('[');
        return 0x1B;
    }

    if (b2 == 'A') return KEY_UP;
    if (b2 == 'B') return KEY_DOWN;
    if (b2 == 'C') return KEY_RIGHT;
    if (b2 == 'D') return KEY_LEFT;
    if (b2 == 'H') return KEY_HOME;
    if (b2 == 'F') return KEY_END;
    if (b2 >= '0' && b2 <= '9') {
        unsigned char tilde = 0;
        if (read_byte_timeout(fd, tilde, 35) && tilde == '~') {
            if (b2 == '1' || b2 == '7') return KEY_HOME;
            if (b2 == '3') return KEY_DEL;
            if (b2 == '4' || b2 == '8') return KEY_END;
            if (b2 == '5') return KEY_PGUP;
            if (b2 == '6') return KEY_PGDN;
        }
    }
    return 0x1B;
}

bool contains_match(const std::string &hay, const std::string &needle, bool icase) {
    if (needle.empty()) return false;
    if (!icase) return hay.find(needle) != std::string::npos;
    if (needle.size() > hay.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        bool ok = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (std::tolower(static_cast<unsigned char>(hay[i + j])) !=
                std::tolower(static_cast<unsigned char>(needle[j]))) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

bool load_lines_from_stream(std::istream &in, std::vector<std::string> &lines) {
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return true;
}

/* ========================================================================= */
/* MORE / LESS PAGER                                                         */
/* ========================================================================= */

int applet_pager(int argc, char **argv, bool is_less) {
    bool show_numbers = false;
    bool chop_long = false;
    bool icase = false;
    bool quit_if_one_screen = false;
    size_t start_line = 0;
    std::vector<std::string> files;
    bool end_opts = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (!end_opts && arg == "--") { end_opts = true; continue; }
        if (!end_opts && arg == "--help") {
            std::printf("Usage: %s [-NSiF] [+LINE] [FILE]...\n"
                        "Clean-room raw-termios pager (j/k/arrows, Space/b, g/G, /search, n/N, q)\n",
                        is_less ? "less" : "more");
            return 0;
        }
        if (!end_opts && arg.size() > 1 && arg[0] == '+') {
            long ln = std::strtol(arg.c_str() + 1, nullptr, 10);
            if (ln > 1) start_line = static_cast<size_t>(ln - 1);
            continue;
        }
        if (!end_opts && arg.size() > 1 && arg[0] == '-') {
            for (size_t j = 1; j < arg.size(); ++j) {
                char c = arg[j];
                if (c == 'N') show_numbers = true;
                else if (c == 'S') chop_long = true;
                else if (c == 'i') icase = true;
                else if (c == 'F') quit_if_one_screen = true;
                else if (c == 'R' || c == 'r' || c == 'q' || c == 'Q' || c == 'X' || c == 'E') {
                    /* accepted compatibility flags */
                } else {
                    std::fprintf(stderr, "omnivault %s: invalid option -- '%c'\n",
                                 is_less ? "less" : "more", c);
                    return 1;
                }
            }
        } else {
            files.push_back(arg);
        }
    }

    std::vector<std::string> lines;
    std::string display_name = "(stdin)";
    if (files.empty()) {
        load_lines_from_stream(std::cin, lines);
    } else {
        display_name = files[0];
        for (size_t fi = 0; fi < files.size(); ++fi) {
            if (files[fi] == "-") {
                load_lines_from_stream(std::cin, lines);
                continue;
            }
            std::ifstream ifs(files[fi]);
            if (!ifs.is_open()) {
                std::fprintf(stderr, "omnivault %s: %s: %s\n",
                             is_less ? "less" : "more", files[fi].c_str(), std::strerror(errno));
                return 1;
            }
            if (files.size() > 1) {
                lines.push_back("==> " + files[fi] + " <==");
            }
            load_lines_from_stream(ifs, lines);
        }
    }

    /* Non-TTY stdout: act like transparent passthrough (standard GNU less/more) */
    if (!isatty(STDOUT_FILENO)) {
        for (size_t i = start_line; i < lines.size(); ++i) {
            if (show_numbers) {
                std::printf("%6zu  %s\n", i + 1, lines[i].c_str());
            } else {
                std::printf("%s\n", lines[i].c_str());
            }
        }
        return 0;
    }

    int rows = 24, cols = 80;
    get_term_size(rows, cols);
    size_t page_rows = (rows > 1) ? static_cast<size_t>(rows - 1) : 1;

    if (quit_if_one_screen && lines.size() <= page_rows) {
        for (size_t i = 0; i < lines.size(); ++i) {
            if (show_numbers) std::printf("%6zu  %s\n", i + 1, lines[i].c_str());
            else std::printf("%s\n", lines[i].c_str());
        }
        return 0;
    }

    int tty_fd = isatty(STDIN_FILENO) ? STDIN_FILENO : open("/dev/tty", O_RDONLY);
    bool close_tty = (!isatty(STDIN_FILENO) && tty_fd >= 0);
    if (tty_fd < 0) {
        for (size_t i = start_line; i < lines.size(); ++i) {
            std::printf("%s\n", lines[i].c_str());
        }
        return 0;
    }

    RawTerminal term;
    term.enter(tty_fd, is_less);

    size_t top = (start_line < lines.size()) ? start_line : 0;
    std::string search_pat;
    std::string status_msg;

    auto render = [&]() {
        get_term_size(rows, cols);
        page_rows = (rows > 1) ? static_cast<size_t>(rows - 1) : 1;
        std::string frame = "\033[H\033[2J";
        for (size_t r = 0; r < page_rows; ++r) {
            size_t idx = top + r;
            if (idx < lines.size()) {
                std::string row_text;
                if (show_numbers) {
                    char nbuf[32];
                    std::snprintf(nbuf, sizeof(nbuf), "%6zu  ", idx + 1);
                    row_text = nbuf + lines[idx];
                } else {
                    row_text = lines[idx];
                }
                if (chop_long && row_text.size() > static_cast<size_t>(cols)) {
                    row_text.resize(static_cast<size_t>(cols));
                } else if (row_text.size() > static_cast<size_t>(cols)) {
                    row_text.resize(static_cast<size_t>(cols));
                }
                frame += row_text;
            } else {
                frame += "~";
            }
            frame += "\033[K\r\n";
        }

        size_t end_line = std::min(lines.size(), top + page_rows);
        int pct = lines.empty() ? 100 : static_cast<int>((end_line * 100) / lines.size());
        char sbar[256];
        if (!status_msg.empty()) {
            std::snprintf(sbar, sizeof(sbar), "\033[7m %s \033[0m", status_msg.c_str());
        } else {
            std::snprintf(sbar, sizeof(sbar),
                          "\033[7m %s  lines %zu-%zu/%zu (%d%%) [q:quit /:search h:help] \033[0m",
                          display_name.c_str(),
                          lines.empty() ? 0 : (top + 1),
                          end_line, lines.size(), pct);
        }
        frame += sbar;
        (void)write(STDOUT_FILENO, frame.data(), frame.size());
    };

    auto prompt_search = [&]() -> std::string {
        std::string pat;
        const char *p = "\r\033[K/";
        (void)write(STDOUT_FILENO, p, std::strlen(p));
        for (;;) {
            int k = read_key(tty_fd);
            if (k == '\r' || k == '\n') break;
            if (k == 0x1B) { pat.clear(); break; }
            if (k == 127 || k == 8) {
                if (!pat.empty()) {
                    pat.pop_back();
                    (void)write(STDOUT_FILENO, "\b \b", 3);
                }
            } else if (k >= 32 && k < 127) {
                char ch = static_cast<char>(k);
                pat.push_back(ch);
                (void)write(STDOUT_FILENO, &ch, 1);
            }
        }
        return pat;
    };

    for (;;) {
        render();
        status_msg.clear();
        int k = read_key(tty_fd);
        size_t max_top = (lines.size() > page_rows) ? (lines.size() - page_rows) : 0;

        if (k == 'q' || k == 'Q' || k == 3 || k == KEY_NONE) {
            break;
        } else if (k == 'j' || k == '\r' || k == '\n' || k == KEY_DOWN) {
            if (top < max_top) top++;
            else if (!is_less) break;
        } else if (k == 'k' || k == KEY_UP) {
            if (top > 0) top--;
        } else if (k == ' ' || k == 'f' || k == KEY_PGDN) {
            if (top + page_rows <= max_top) top += page_rows;
            else if (!is_less && top == max_top) break;
            else top = max_top;
        } else if (k == 'b' || k == KEY_PGUP) {
            top = (top > page_rows) ? (top - page_rows) : 0;
        } else if (k == 'd') {
            size_t half = std::max<size_t>(1, page_rows / 2);
            top = std::min(max_top, top + half);
        } else if (k == 'u') {
            size_t half = std::max<size_t>(1, page_rows / 2);
            top = (top > half) ? (top - half) : 0;
        } else if (k == 'g' || k == '<' || k == KEY_HOME) {
            top = 0;
        } else if (k == 'G' || k == '>' || k == KEY_END) {
            top = max_top;
        } else if (k == '/') {
            std::string q = prompt_search();
            if (!q.empty()) {
                search_pat = q;
                bool found = false;
                for (size_t i = top; i < lines.size(); ++i) {
                    if (contains_match(lines[i], search_pat, icase)) {
                        top = std::min(i, max_top);
                        found = true;
                        break;
                    }
                }
                if (!found) status_msg = "Pattern not found: " + search_pat;
            }
        } else if (k == 'n' && !search_pat.empty()) {
            bool found = false;
            for (size_t i = top + 1; i < lines.size(); ++i) {
                if (contains_match(lines[i], search_pat, icase)) {
                    top = std::min(i, max_top);
                    found = true;
                    break;
                }
            }
            if (!found) status_msg = "No next match: " + search_pat;
        } else if (k == 'N' && !search_pat.empty()) {
            bool found = false;
            for (size_t i = top; i > 0; --i) {
                if (contains_match(lines[i - 1], search_pat, icase)) {
                    top = i - 1;
                    found = true;
                    break;
                }
            }
            if (!found) status_msg = "No previous match: " + search_pat;
        } else if (k == 'h') {
            status_msg = "j/k:line  Space/b:page  d/u:half  g/G:top/end  /pat:search  n/N:next/prev  q:quit";
        }
    }

    term.restore();
    if (close_tty) close(tty_fd);
    return 0;
}

/* ========================================================================= */
/* RESCUE VI MODAL EDITOR                                                    */
/* ========================================================================= */

struct ViSnapshot {
    std::vector<std::string> lines;
    size_t row = 0;
    size_t col = 0;
};

struct ViEditor {
    std::string filename;
    std::vector<std::string> lines;
    std::vector<ViSnapshot> undo_stack;
    std::string yank_buf;
    std::string search_pat;
    std::string status_msg;
    size_t row = 0;
    size_t col = 0;
    size_t top_row = 0;
    bool insert_mode = false;
    bool modified = false;
    bool readonly = false;
    bool show_numbers = false;
    bool should_quit = false;

    void push_undo() {
        if (undo_stack.size() >= 64) undo_stack.erase(undo_stack.begin());
        undo_stack.push_back(ViSnapshot{lines, row, col});
    }

    void clamp_cursor() {
        if (lines.empty()) lines.emplace_back("");
        if (row >= lines.size()) row = lines.size() - 1;
        size_t max_col = insert_mode ? lines[row].size()
                                     : (lines[row].empty() ? 0 : lines[row].size() - 1);
        if (col > max_col) col = max_col;
    }

    bool load_file(const std::string &path) {
        filename = path;
        lines.clear();
        std::ifstream ifs(path);
        if (!ifs.is_open()) {
            lines.emplace_back("");
            status_msg = "\"" + path + "\" [New File]";
            return true;
        }
        load_lines_from_stream(ifs, lines);
        if (lines.empty()) lines.emplace_back("");
        status_msg = "\"" + path + "\" " + std::to_string(lines.size()) + "L";
        return true;
    }

    bool save_file(const std::string &target) {
        std::string dest = target.empty() ? filename : target;
        if (dest.empty()) {
            status_msg = "E32: No file name";
            return false;
        }
        if (readonly && dest == filename) {
            status_msg = "E45: 'readonly' option is set (use :w <file>)";
            return false;
        }
        std::string tmp = dest + ".omnivi.tmp";
        std::ofstream ofs(tmp, std::ios::trunc);
        if (!ofs.is_open()) {
            status_msg = "E212: Can't open file for writing: " + dest;
            return false;
        }
        for (const auto &ln : lines) {
            ofs << ln << "\n";
        }
        ofs.close();
        if (std::rename(tmp.c_str(), dest.c_str()) != 0) {
            (void)unlink(tmp.c_str());
            status_msg = "E212: Write failed: " + std::string(std::strerror(errno));
            return false;
        }
        filename = dest;
        modified = false;
        status_msg = "\"" + dest + "\" " + std::to_string(lines.size()) + "L written";
        return true;
    }

    bool exec_ex_command(const std::string &raw_cmd) {
        std::string cmd = raw_cmd;
        while (!cmd.empty() && (cmd.front() == ':' || cmd.front() == ' ')) cmd.erase(cmd.begin());
        while (!cmd.empty() && (cmd.back() == ' ' || cmd.back() == '\r' || cmd.back() == '\n')) cmd.pop_back();
        if (cmd.empty()) return true;

        if (cmd == "q") {
            if (modified) {
                status_msg = "E37: No write since last change (use :q! to override)";
                return false;
            }
            should_quit = true;
            return true;
        }
        if (cmd == "q!") {
            should_quit = true;
            return true;
        }
        if (cmd == "w") {
            return save_file("");
        }
        if (cmd.rfind("w ", 0) == 0) {
            return save_file(cmd.substr(2));
        }
        if (cmd == "wq" || cmd == "x" || cmd == "wq!") {
            if (save_file("")) {
                should_quit = true;
                return true;
            }
            return false;
        }
        if (cmd == "set number" || cmd == "set nu") {
            show_numbers = true;
            return true;
        }
        if (cmd == "set nonumber" || cmd == "set nonu") {
            show_numbers = false;
            return true;
        }
        /* :%s/old/new/[g] or :s/old/new/[g] */
        if (cmd.rfind("%s", 0) == 0 || cmd.rfind("s", 0) == 0) {
            bool all_lines = (cmd[0] == '%');
            size_t p = all_lines ? 2 : 1;
            if (p >= cmd.size()) { status_msg = "Invalid substitute command"; return false; }
            char delim = cmd[p++];
            size_t d2 = cmd.find(delim, p);
            if (d2 == std::string::npos) { status_msg = "Unterminated substitute"; return false; }
            size_t d3 = cmd.find(delim, d2 + 1);
            if (d3 == std::string::npos) { status_msg = "Unterminated substitute"; return false; }
            std::string old_s = cmd.substr(p, d2 - p);
            std::string new_s = cmd.substr(d2 + 1, d3 - (d2 + 1));
            bool global = (cmd.find('g', d3 + 1) != std::string::npos);
            if (old_s.empty()) return false;

            push_undo();
            size_t start_r = all_lines ? 0 : row;
            size_t end_r = all_lines ? lines.size() : (row + 1);
            size_t count = 0;
            for (size_t r = start_r; r < end_r && r < lines.size(); ++r) {
                size_t pos = 0;
                while ((pos = lines[r].find(old_s, pos)) != std::string::npos) {
                    lines[r].replace(pos, old_s.size(), new_s);
                    pos += new_s.size();
                    count++;
                    if (!global) break;
                }
            }
            if (count > 0) modified = true;
            status_msg = std::to_string(count) + " substitution(s)";
            clamp_cursor();
            return true;
        }
        /* Numeric line jump :<N> */
        bool all_digits = true;
        for (char ch : cmd) if (!std::isdigit(static_cast<unsigned char>(ch))) { all_digits = false; break; }
        if (all_digits) {
            size_t target = static_cast<size_t>(std::strtoul(cmd.c_str(), nullptr, 10));
            row = (target > 0) ? std::min(target - 1, lines.size() - 1) : 0;
            col = 0;
            clamp_cursor();
            return true;
        }

        status_msg = "E492: Not an editor command: " + cmd;
        return false;
    }
};

int applet_vi(int argc, char **argv) {
    ViEditor ed;
    std::vector<std::string> startup_cmds;
    size_t start_line = 0;
    std::string file_arg;
    bool end_opts = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (!end_opts && arg == "--") { end_opts = true; continue; }
        if (!end_opts && arg == "--help") {
            std::printf("Usage: vi [-R] [+LINE] [-c EX_CMD]... [FILE]\n"
                        "Clean-room rescue modal vi editor (Normal/Insert/Command modes)\n");
            return 0;
        }
        if (!end_opts && arg == "-R") {
            ed.readonly = true;
        } else if (!end_opts && arg == "-c") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "omnivault vi: option '-c' requires an argument\n");
                return 1;
            }
            startup_cmds.emplace_back(argv[++i]);
        } else if (!end_opts && arg.size() > 1 && arg[0] == '+') {
            long ln = std::strtol(arg.c_str() + 1, nullptr, 10);
            if (ln > 1) start_line = static_cast<size_t>(ln - 1);
        } else if (!end_opts && arg.size() > 1 && arg[0] == '-') {
            std::fprintf(stderr, "omnivault vi: unrecognized option '%s'\n", arg.c_str());
            return 1;
        } else if (file_arg.empty()) {
            file_arg = arg;
        }
    }

    if (!file_arg.empty()) {
        ed.load_file(file_arg);
    } else {
        ed.lines.emplace_back("");
        ed.status_msg = "[No Name]";
    }

    if (start_line > 0) {
        ed.row = std::min(start_line, ed.lines.size() - 1);
    }
    ed.clamp_cursor();

    for (const auto &sc : startup_cmds) {
        ed.exec_ex_command(sc);
        if (ed.should_quit) return 0;
    }

    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        if (!startup_cmds.empty()) return 0;
        std::fprintf(stderr, "omnivault vi: interactive mode requires a TTY (use -c '<ex_cmd>' for scripted edits)\n");
        return 1;
    }

    RawTerminal term;
    term.enter(STDIN_FILENO, true);

    auto render = [&]() {
        int rows = 24, cols = 80;
        get_term_size(rows, cols);
        size_t text_rows = (rows > 1) ? static_cast<size_t>(rows - 1) : 1;

        if (ed.row < ed.top_row) ed.top_row = ed.row;
        if (ed.row >= ed.top_row + text_rows) ed.top_row = ed.row - text_rows + 1;

        size_t gutter = ed.show_numbers ? 6 : 0;
        size_t text_cols = (static_cast<size_t>(cols) > gutter) ? (static_cast<size_t>(cols) - gutter) : 1;

        std::string frame = "\033[?25l\033[H";
        for (size_t r = 0; r < text_rows; ++r) {
            size_t idx = ed.top_row + r;
            if (idx < ed.lines.size()) {
                if (ed.show_numbers) {
                    char nb[32];
                    std::snprintf(nb, sizeof(nb), "%5zu ", idx + 1);
                    frame += nb;
                }
                const std::string &ln = ed.lines[idx];
                size_t take = std::min(ln.size(), text_cols);
                frame.append(ln, 0, take);
            } else {
                frame += "~";
            }
            frame += "\033[K\r\n";
        }

        char sbar[256];
        const char *mode_lbl = ed.insert_mode ? "-- INSERT --" : "-- NORMAL --";
        std::snprintf(sbar, sizeof(sbar), "\033[7m %s  %s%s  %zu,%zu  %s \033[0m\033[K",
                      mode_lbl,
                      ed.filename.empty() ? "[No Name]" : ed.filename.c_str(),
                      ed.modified ? " [+]" : "",
                      ed.row + 1, ed.col + 1,
                      ed.status_msg.c_str());
        frame += sbar;

        size_t cur_r = (ed.row - ed.top_row) + 1;
        size_t cur_c = std::min(ed.col, text_cols > 0 ? text_cols - 1 : 0) + gutter + 1;
        char cpos[32];
        std::snprintf(cpos, sizeof(cpos), "\033[%zu;%zuH\033[?25h", cur_r, cur_c);
        frame += cpos;

        (void)write(STDOUT_FILENO, frame.data(), frame.size());
    };

    auto prompt_bottom = [&](char prefix) -> std::string {
        int rows = 24, cols = 80;
        get_term_size(rows, cols);
        char move_seq[32];
        std::snprintf(move_seq, sizeof(move_seq), "\033[%d;1H\033[K%c", rows, prefix);
        (void)write(STDOUT_FILENO, move_seq, std::strlen(move_seq));

        std::string buf;
        for (;;) {
            int k = read_key(STDIN_FILENO);
            if (k == '\r' || k == '\n') break;
            if (k == 0x1B) { buf.clear(); break; }
            if (k == 127 || k == 8) {
                if (!buf.empty()) {
                    buf.pop_back();
                    (void)write(STDIN_FILENO, "\b \b", 3);
                }
            } else if (k >= 32 && k < 127) {
                char ch = static_cast<char>(k);
                buf.push_back(ch);
                (void)write(STDIN_FILENO, &ch, 1);
            }
        }
        return buf;
    };

    int pending_op = 0; /* 'd', 'y', 'g', 'r' */

    while (!ed.should_quit) {
        ed.clamp_cursor();
        render();
        int k = read_key(STDIN_FILENO);
        if (k == KEY_NONE) break;

        if (ed.insert_mode) {
            if (k == 0x1B) {
                ed.insert_mode = false;
                if (ed.col > 0) ed.col--;
            } else if (k == '\r' || k == '\n') {
                ed.push_undo();
                std::string tail = ed.lines[ed.row].substr(ed.col);
                ed.lines[ed.row].resize(ed.col);
                ed.lines.insert(ed.lines.begin() + static_cast<std::ptrdiff_t>(ed.row + 1), tail);
                ed.row++;
                ed.col = 0;
                ed.modified = true;
            } else if (k == 127 || k == 8) {
                if (ed.col > 0) {
                    ed.push_undo();
                    ed.lines[ed.row].erase(ed.col - 1, 1);
                    ed.col--;
                    ed.modified = true;
                } else if (ed.row > 0) {
                    ed.push_undo();
                    size_t prev_len = ed.lines[ed.row - 1].size();
                    ed.lines[ed.row - 1] += ed.lines[ed.row];
                    ed.lines.erase(ed.lines.begin() + static_cast<std::ptrdiff_t>(ed.row));
                    ed.row--;
                    ed.col = prev_len;
                    ed.modified = true;
                }
            } else if (k == KEY_LEFT) { if (ed.col > 0) ed.col--; }
            else if (k == KEY_RIGHT) { if (ed.col < ed.lines[ed.row].size()) ed.col++; }
            else if (k == KEY_UP) { if (ed.row > 0) ed.row--; }
            else if (k == KEY_DOWN) { if (ed.row + 1 < ed.lines.size()) ed.row++; }
            else if (k == '\t' || (k >= 32 && k < 127)) {
                ed.push_undo();
                ed.lines[ed.row].insert(ed.col, 1, static_cast<char>(k));
                ed.col++;
                ed.modified = true;
            }
            continue;
        }

        /* Normal mode */
        ed.status_msg.clear();
        if (pending_op == 'r') {
            pending_op = 0;
            if (k >= 32 && k < 127 && !ed.lines[ed.row].empty()) {
                ed.push_undo();
                ed.lines[ed.row][ed.col] = static_cast<char>(k);
                ed.modified = true;
            }
            continue;
        }
        if (pending_op == 'd') {
            pending_op = 0;
            if (k == 'd') {
                ed.push_undo();
                ed.yank_buf = ed.lines[ed.row];
                if (ed.lines.size() > 1) {
                    ed.lines.erase(ed.lines.begin() + static_cast<std::ptrdiff_t>(ed.row));
                } else {
                    ed.lines[0].clear();
                }
                ed.modified = true;
            }
            continue;
        }
        if (pending_op == 'y') {
            pending_op = 0;
            if (k == 'y') {
                ed.yank_buf = ed.lines[ed.row];
                ed.status_msg = "1 line yanked";
            }
            continue;
        }
        if (pending_op == 'g') {
            pending_op = 0;
            if (k == 'g') { ed.row = 0; ed.col = 0; }
            continue;
        }

        if (k == 'h' || k == KEY_LEFT) { if (ed.col > 0) ed.col--; }
        else if (k == 'l' || k == KEY_RIGHT) { if (ed.col + 1 < ed.lines[ed.row].size()) ed.col++; }
        else if (k == 'j' || k == KEY_DOWN) { if (ed.row + 1 < ed.lines.size()) ed.row++; }
        else if (k == 'k' || k == KEY_UP) { if (ed.row > 0) ed.row--; }
        else if (k == '0' || k == KEY_HOME) { ed.col = 0; }
        else if (k == '$' || k == KEY_END) { ed.col = ed.lines[ed.row].empty() ? 0 : ed.lines[ed.row].size() - 1; }
        else if (k == 'G') { ed.row = ed.lines.size() - 1; ed.col = 0; }
        else if (k == 'g') { pending_op = 'g'; }
        else if (k == 'i') { ed.insert_mode = true; }
        else if (k == 'a') { ed.insert_mode = true; if (ed.col < ed.lines[ed.row].size()) ed.col++; }
        else if (k == 'I') { ed.insert_mode = true; ed.col = 0; }
        else if (k == 'A') { ed.insert_mode = true; ed.col = ed.lines[ed.row].size(); }
        else if (k == 'o') {
            ed.push_undo();
            ed.lines.insert(ed.lines.begin() + static_cast<std::ptrdiff_t>(ed.row + 1), "");
            ed.row++; ed.col = 0; ed.insert_mode = true; ed.modified = true;
        } else if (k == 'O') {
            ed.push_undo();
            ed.lines.insert(ed.lines.begin() + static_cast<std::ptrdiff_t>(ed.row), "");
            ed.col = 0; ed.insert_mode = true; ed.modified = true;
        } else if (k == 'x' || k == KEY_DEL) {
            if (!ed.lines[ed.row].empty()) {
                ed.push_undo();
                ed.lines[ed.row].erase(ed.col, 1);
                ed.modified = true;
            }
        } else if (k == 'd') { pending_op = 'd'; }
        else if (k == 'y') { pending_op = 'y'; }
        else if (k == 'r') { pending_op = 'r'; }
        else if (k == 'p') {
            ed.push_undo();
            ed.lines.insert(ed.lines.begin() + static_cast<std::ptrdiff_t>(ed.row + 1), ed.yank_buf);
            ed.row++; ed.col = 0; ed.modified = true;
        } else if (k == 'P') {
            ed.push_undo();
            ed.lines.insert(ed.lines.begin() + static_cast<std::ptrdiff_t>(ed.row), ed.yank_buf);
            ed.col = 0; ed.modified = true;
        } else if (k == 'J') {
            if (ed.row + 1 < ed.lines.size()) {
                ed.push_undo();
                if (!ed.lines[ed.row].empty() && !ed.lines[ed.row + 1].empty()) ed.lines[ed.row].push_back(' ');
                ed.lines[ed.row] += ed.lines[ed.row + 1];
                ed.lines.erase(ed.lines.begin() + static_cast<std::ptrdiff_t>(ed.row + 1));
                ed.modified = true;
            }
        } else if (k == 'u') {
            if (!ed.undo_stack.empty()) {
                ViSnapshot snap = std::move(ed.undo_stack.back());
                ed.undo_stack.pop_back();
                ed.lines = std::move(snap.lines);
                ed.row = snap.row;
                ed.col = snap.col;
                ed.status_msg = "Undo";
            }
        } else if (k == ':') {
            std::string cmd = prompt_bottom(':');
            if (!cmd.empty()) ed.exec_ex_command(cmd);
        } else if (k == '/') {
            std::string pat = prompt_bottom('/');
            if (!pat.empty()) {
                ed.search_pat = pat;
                bool found = false;
                for (size_t i = ed.row; i < ed.lines.size(); ++i) {
                    size_t pos = ed.lines[i].find(pat);
                    if (pos != std::string::npos) {
                        ed.row = i; ed.col = pos; found = true; break;
                    }
                }
                if (!found) ed.status_msg = "Pattern not found: " + pat;
            }
        } else if (k == 'n' && !ed.search_pat.empty()) {
            for (size_t i = ed.row + 1; i < ed.lines.size(); ++i) {
                size_t pos = ed.lines[i].find(ed.search_pat);
                if (pos != std::string::npos) { ed.row = i; ed.col = pos; break; }
            }
        } else if (k == 'w') {
            const std::string &ln = ed.lines[ed.row];
            size_t c = ed.col;
            while (c < ln.size() && !std::isspace(static_cast<unsigned char>(ln[c]))) c++;
            while (c < ln.size() && std::isspace(static_cast<unsigned char>(ln[c]))) c++;
            ed.col = c;
        }
    }

    term.restore();
    return 0;
}

} /* namespace */

extern "C" {

horizon_session_t *horizon_session_create(void) {
    int efd = epoll_create1(EPOLL_CLOEXEC);
    if (efd < 0) return nullptr;

    auto session = new (std::nothrow) horizon_session();
    if (!session) {
        close(efd);
        return nullptr;
    }
    session->epoll_fd = ScopedFd(efd);
    return session;
}

void horizon_session_destroy(horizon_session_t *session) {
    delete session;
}

horizon_status_t horizon_session_submit(
    horizon_session_t *session,
    const horizon_req_t *req,
    horizon_header_fn header_cb,
    horizon_data_sink_fn data_sink_cb,
    void *user_data
) {
    (void)header_cb;
    (void)data_sink_cb;
    (void)user_data;

    if (!session || !req) return HZN_ERR_INVALID_ARG;

    if (req->preferred_proto == HZN_PROTO_HTTP2 || req->preferred_proto == HZN_PROTO_HTTP3) {
        return HZN_ERR_UNSUPPORTED_PROTO;
    }

    return HZN_OK;
}

horizon_status_t horizon_session_run(horizon_session_t *session) {
    if (!session) return HZN_ERR_INVALID_ARG;
    session->active_run = true;

    const int max_events = 64;
    epoll_event events[64];

    while (session->active_run) {
        int n = epoll_wait(session->epoll_fd.get(), events, max_events, 100);
        if (n < 0) {
            if (errno == EINTR) continue;
            return HZN_ERR_SOCKET;
        }
        for (int i = 0; i < n; ++i) {
            /* Dispatch epoll events to engine vtables */
        }
    }
    return HZN_OK;
}

void horizon_session_cancel(horizon_session_t *session) {
    if (session) {
        session->active_run = false;
    }
}

int omni_horizon_main(int argc, char **argv) {
    if (argc < 1) return 1;
    const char *prog = horizon_basename(argv[0]);

    if (std::strcmp(prog, "less") == 0) return applet_pager(argc, argv, true);
    if (std::strcmp(prog, "more") == 0) return applet_pager(argc, argv, false);
    if (std::strcmp(prog, "vi") == 0)   return applet_vi(argc, argv);

    if (argc > 1) {
        if (std::strcmp(argv[1], "less") == 0) return applet_pager(argc - 1, argv + 1, true);
        if (std::strcmp(argv[1], "more") == 0) return applet_pager(argc - 1, argv + 1, false);
        if (std::strcmp(argv[1], "vi") == 0)   return applet_vi(argc - 1, argv + 1);
    }

    return applet_pager(argc, argv, true);
}

} /* extern "C" */
