/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 2: Text Search & Stream Editor / The Deep Space Beacon (Pure C++20)
 *
 * - Filename:    omni_quasar.cc
 * - Layer Tier:  Tier 2 (High-Level Heavy Lifters)
 * - Language:    C++20 (-fno-exceptions -fno-rtti)
 * - Description: Implements full POSIX <regex.h> clean-room 'grep'/'egrep'/
 *                'fgrep' (-E, -F, -i, -v, -n, -c, -l, -L, -q, -r, -o, -w, -x,
 *                -e, -f, -m, -h, -H) and 'sed' (-n, -e, -f, -E/-r, -i, s///gipN
 *                with backreferences \1..\9 & &, d, p, q, =, y///, a/i/c,
 *                line & regex address ranges + ! negation). Zero external libs.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <string>
#include <vector>
#include <fstream>
#include <iostream>
#include <regex.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>

#include "omni_bridge.h"

namespace {

const char *quasar_basename(const char *path) {
    if (!path) return "";
    const char *slash = std::strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

bool is_word_char(unsigned char c) {
    return std::isalnum(c) != 0 || c == '_';
}

/* ========================================================================= */
/* GREP / EGREP / FGREP (POSIX <regex.h> + fixed-string engine)              */
/* ========================================================================= */

struct GrepOpts {
    bool extended = false;       /* -E / egrep */
    bool fixed = false;          /* -F / fgrep */
    bool ignore_case = false;    /* -i */
    bool invert = false;         /* -v */
    bool line_number = false;    /* -n */
    bool count_only = false;     /* -c */
    bool files_with = false;     /* -l */
    bool files_without = false;  /* -L */
    bool quiet = false;          /* -q */
    bool recursive = false;      /* -r / -R */
    bool only_matching = false;  /* -o */
    bool whole_word = false;     /* -w */
    bool whole_line = false;     /* -x */
    bool force_filename = false; /* -H */
    bool no_filename = false;    /* -h */
    long max_count = -1;         /* -m NUM */
    std::vector<std::string> patterns;
};

struct CompiledPattern {
    std::string raw;
    regex_t     re;
    bool        is_regex = false;
};

bool fixed_find_match(const std::string &line, const std::string &pat,
                      bool icase, bool whole_word, bool whole_line,
                      size_t start_pos, size_t &m_start, size_t &m_len) {
    if (pat.empty()) {
        if (whole_line) {
            if (!line.empty()) return false;
            m_start = 0; m_len = 0;
            return true;
        }
        m_start = start_pos; m_len = 0;
        return start_pos <= line.size();
    }

    if (whole_line) {
        if (start_pos > 0 || line.size() != pat.size()) return false;
        for (size_t i = 0; i < pat.size(); ++i) {
            unsigned char a = static_cast<unsigned char>(line[i]);
            unsigned char b = static_cast<unsigned char>(pat[i]);
            if (icase) { a = static_cast<unsigned char>(std::tolower(a)); b = static_cast<unsigned char>(std::tolower(b)); }
            if (a != b) return false;
        }
        m_start = 0; m_len = pat.size();
        return true;
    }

    for (size_t pos = start_pos; pos + pat.size() <= line.size(); ++pos) {
        bool ok = true;
        for (size_t j = 0; j < pat.size(); ++j) {
            unsigned char a = static_cast<unsigned char>(line[pos + j]);
            unsigned char b = static_cast<unsigned char>(pat[j]);
            if (icase) { a = static_cast<unsigned char>(std::tolower(a)); b = static_cast<unsigned char>(std::tolower(b)); }
            if (a != b) { ok = false; break; }
        }
        if (ok) {
            if (whole_word) {
                bool left_ok = (pos == 0) || !is_word_char(static_cast<unsigned char>(line[pos - 1]));
                bool right_ok = (pos + pat.size() == line.size()) || !is_word_char(static_cast<unsigned char>(line[pos + pat.size()]));
                if (!left_ok || !right_ok) continue;
            }
            m_start = pos;
            m_len = pat.size();
            return true;
        }
    }
    return false;
}

bool regex_find_match(const std::string &line, const regex_t &re,
                      bool whole_word, bool whole_line,
                      size_t start_pos, size_t &m_start, size_t &m_len) {
    size_t pos = start_pos;
    while (pos <= line.size()) {
        regmatch_t pm;
        int eflags = (pos > 0) ? REG_NOTBOL : 0;
        if (regexec(&re, line.c_str() + pos, 1, &pm, eflags) != 0) {
            return false;
        }
        size_t s = pos + static_cast<size_t>(pm.rm_so);
        size_t l = static_cast<size_t>(pm.rm_eo - pm.rm_so);
        if (whole_line) {
            if (s == 0 && l == line.size()) {
                m_start = s; m_len = l;
                return true;
            }
            return false;
        }
        if (whole_word) {
            bool left_ok = (s == 0) || !is_word_char(static_cast<unsigned char>(line[s - 1]));
            bool right_ok = (s + l == line.size()) || !is_word_char(static_cast<unsigned char>(line[s + l]));
            if (!left_ok || !right_ok) {
                pos = (l > 0) ? (s + 1) : (pos + 1);
                continue;
            }
        }
        m_start = s;
        m_len = l;
        return true;
    }
    return false;
}

bool line_matches_any(const std::string &line, const std::vector<CompiledPattern> &pats,
                      const GrepOpts &opts) {
    for (const auto &p : pats) {
        size_t ms = 0, ml = 0;
        if (opts.fixed) {
            if (fixed_find_match(line, p.raw, opts.ignore_case, opts.whole_word, opts.whole_line, 0, ms, ml)) {
                return true;
            }
        } else {
            if (regex_find_match(line, p.re, opts.whole_word, opts.whole_line, 0, ms, ml)) {
                return true;
            }
        }
    }
    return false;
}

void grep_print_prefix(const std::string &label, bool show_name, unsigned long line_no, bool show_line) {
    if (show_name) {
        std::cout << label << ':';
    }
    if (show_line) {
        std::cout << line_no << ':';
    }
}

/* Returns: 1 if matched, 0 if no match */
int grep_stream(std::istream &in, const std::string &label, bool show_name,
                const std::vector<CompiledPattern> &pats, const GrepOpts &opts) {
    std::string line;
    unsigned long line_no = 0;
    long match_count = 0;

    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        line_no++;
        bool raw_match = line_matches_any(line, pats, opts);
        bool matched = opts.invert ? !raw_match : raw_match;

        if (!matched) continue;
        match_count++;

        if (opts.quiet) return 1;
        if (opts.files_with) {
            std::cout << label << "\n";
            return 1;
        }
        if (!opts.count_only && !opts.files_without) {
            if (opts.only_matching && !opts.invert) {
                for (const auto &p : pats) {
                    size_t pos = 0, ms = 0, ml = 0;
                    while (pos <= line.size()) {
                        bool ok = opts.fixed
                            ? fixed_find_match(line, p.raw, opts.ignore_case, opts.whole_word, opts.whole_line, pos, ms, ml)
                            : regex_find_match(line, p.re, opts.whole_word, opts.whole_line, pos, ms, ml);
                        if (!ok) break;
                        grep_print_prefix(label, show_name, line_no, opts.line_number);
                        std::cout << line.substr(ms, ml) << "\n";
                        pos = (ml > 0) ? (ms + ml) : (ms + 1);
                    }
                }
            } else {
                grep_print_prefix(label, show_name, line_no, opts.line_number);
                std::cout << line << "\n";
            }
        }

        if (opts.max_count >= 0 && match_count >= opts.max_count) {
            break;
        }
    }

    if (opts.count_only && !opts.quiet) {
        if (show_name) std::cout << label << ':';
        std::cout << match_count << "\n";
    } else if (opts.files_without && match_count == 0 && !opts.quiet) {
        std::cout << label << "\n";
    }

    return (match_count > 0) ? 1 : 0;
}

void grep_walk_path(const std::string &path, bool show_name,
                    const std::vector<CompiledPattern> &pats, const GrepOpts &opts,
                    bool &any_match, bool &any_error) {
    if (path == "-") {
        if (grep_stream(std::cin, "(standard input)", show_name, pats, opts)) {
            any_match = true;
        }
        return;
    }

    struct stat st;
    if (lstat(path.c_str(), &st) != 0) {
        if (!opts.quiet) {
            std::cerr << "omnivault grep: " << path << ": " << std::strerror(errno) << "\n";
        }
        any_error = true;
        return;
    }

    if (S_ISDIR(st.st_mode)) {
        if (!opts.recursive) {
            if (!opts.quiet) {
                std::cerr << "omnivault grep: " << path << ": Is a directory\n";
            }
            any_error = true;
            return;
        }
        DIR *d = opendir(path.c_str());
        if (!d) {
            if (!opts.quiet) {
                std::cerr << "omnivault grep: " << path << ": " << std::strerror(errno) << "\n";
            }
            any_error = true;
            return;
        }
        std::vector<std::string> children;
        struct dirent *de;
        while ((de = readdir(d)) != nullptr) {
            if (std::strcmp(de->d_name, ".") == 0 || std::strcmp(de->d_name, "..") == 0) continue;
            std::string child = path;
            if (!child.empty() && child.back() != '/') child.push_back('/');
            child += de->d_name;
            children.push_back(child);
        }
        closedir(d);
        for (const auto &c : children) {
            grep_walk_path(c, show_name, pats, opts, any_match, any_error);
            if (opts.quiet && any_match) return;
        }
        return;
    }

    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        if (!opts.quiet) {
            std::cerr << "omnivault grep: " << path << ": " << std::strerror(errno) << "\n";
        }
        any_error = true;
        return;
    }
    if (grep_stream(ifs, path, show_name, pats, opts)) {
        any_match = true;
    }
}

int applet_grep(int argc, char **argv, const char *prog) {
    GrepOpts opts;
    if (std::strcmp(prog, "egrep") == 0) opts.extended = true;
    if (std::strcmp(prog, "fgrep") == 0) opts.fixed = true;

    std::vector<std::string> files;
    bool end_opts = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (!end_opts && arg == "--") {
            end_opts = true;
            continue;
        }
        if (!end_opts && arg == "--help") {
            std::cout << "Usage: " << prog << " [-EFGivnclLqroRwxHh] [-e PAT] [-f FILE] [-m NUM] [PATTERN] [FILE]...\n";
            return 0;
        }
        if (!end_opts && arg.size() > 1 && arg[0] == '-') {
            for (size_t j = 1; j < arg.size(); ++j) {
                char c = arg[j];
                if (c == 'E') { opts.extended = true; opts.fixed = false; }
                else if (c == 'F') { opts.fixed = true; opts.extended = false; }
                else if (c == 'G') { opts.extended = false; opts.fixed = false; }
                else if (c == 'i') opts.ignore_case = true;
                else if (c == 'v') opts.invert = true;
                else if (c == 'n') opts.line_number = true;
                else if (c == 'c') opts.count_only = true;
                else if (c == 'l') { opts.files_with = true; opts.files_without = false; }
                else if (c == 'L') { opts.files_without = true; opts.files_with = false; }
                else if (c == 'q') opts.quiet = true;
                else if (c == 'r' || c == 'R') opts.recursive = true;
                else if (c == 'o') opts.only_matching = true;
                else if (c == 'w') opts.whole_word = true;
                else if (c == 'x') opts.whole_line = true;
                else if (c == 'H') { opts.force_filename = true; opts.no_filename = false; }
                else if (c == 'h') { opts.no_filename = true; opts.force_filename = false; }
                else if (c == 'e') {
                    if (j + 1 < arg.size()) {
                        opts.patterns.push_back(arg.substr(j + 1));
                    } else if (i + 1 < argc) {
                        opts.patterns.emplace_back(argv[++i]);
                    } else {
                        std::cerr << "omnivault grep: option '-e' requires an argument\n";
                        return 2;
                    }
                    break;
                } else if (c == 'f') {
                    std::string pfile;
                    if (j + 1 < arg.size()) pfile = arg.substr(j + 1);
                    else if (i + 1 < argc) pfile = argv[++i];
                    else {
                        std::cerr << "omnivault grep: option '-f' requires an argument\n";
                        return 2;
                    }
                    std::ifstream pf(pfile);
                    if (!pf.is_open()) {
                        std::cerr << "omnivault grep: " << pfile << ": " << std::strerror(errno) << "\n";
                        return 2;
                    }
                    std::string pline;
                    while (std::getline(pf, pline)) {
                        if (!pline.empty() && pline.back() == '\r') pline.pop_back();
                        opts.patterns.push_back(pline);
                    }
                    break;
                } else if (c == 'm') {
                    std::string val;
                    if (j + 1 < arg.size()) val = arg.substr(j + 1);
                    else if (i + 1 < argc) val = argv[++i];
                    else {
                        std::cerr << "omnivault grep: option '-m' requires an argument\n";
                        return 2;
                    }
                    opts.max_count = std::strtol(val.c_str(), nullptr, 10);
                    break;
                } else {
                    std::cerr << "omnivault grep: invalid option -- '" << c << "'\n";
                    return 2;
                }
            }
        } else {
            if (opts.patterns.empty()) {
                opts.patterns.push_back(arg);
            } else {
                files.push_back(arg);
            }
        }
    }

    if (opts.patterns.empty()) {
        std::cerr << "Usage: " << prog << " [OPTIONS] PATTERN [FILE]...\n";
        return 2;
    }

    std::vector<CompiledPattern> compiled;
    compiled.resize(opts.patterns.size());
    int cflags = (opts.extended ? REG_EXTENDED : 0) | (opts.ignore_case ? REG_ICASE : 0);

    for (size_t i = 0; i < opts.patterns.size(); ++i) {
        compiled[i].raw = opts.patterns[i];
        if (!opts.fixed) {
            int rc = regcomp(&compiled[i].re, compiled[i].raw.c_str(), cflags);
            if (rc != 0) {
                char errbuf[256];
                regerror(rc, &compiled[i].re, errbuf, sizeof(errbuf));
                std::cerr << "omnivault grep: regex error: " << errbuf << "\n";
                for (size_t k = 0; k < i; ++k) {
                    if (compiled[k].is_regex) regfree(&compiled[k].re);
                }
                return 2;
            }
            compiled[i].is_regex = true;
        }
    }

    bool any_match = false;
    bool any_error = false;

    if (files.empty()) {
        if (opts.recursive) {
            files.emplace_back(".");
        } else {
            bool show_name = opts.force_filename && !opts.no_filename;
            if (grep_stream(std::cin, "(standard input)", show_name, compiled, opts)) {
                any_match = true;
            }
        }
    }

    if (!files.empty()) {
        bool show_name = (files.size() > 1 || opts.recursive || opts.force_filename) && !opts.no_filename;
        for (const auto &f : files) {
            grep_walk_path(f, show_name, compiled, opts, any_match, any_error);
            if (opts.quiet && any_match) break;
        }
    }

    for (auto &c : compiled) {
        if (c.is_regex) regfree(&c.re);
    }

    if (opts.quiet && any_match) return 0;
    if (any_error) return 2;
    return any_match ? 0 : 1;
}

/* ========================================================================= */
/* SED (POSIX <regex.h> stream editor)                                       */
/* ========================================================================= */

enum class SedAddrKind {
    NONE,
    LINE,
    LAST,
    REGEX
};

struct SedAddr {
    SedAddrKind kind = SedAddrKind::NONE;
    unsigned long line_num = 0;
    regex_t re;
    bool has_re = false;
};

struct SedCmd {
    SedAddr addr1;
    SedAddr addr2;
    bool has_range = false;
    bool in_range = false;
    bool negate = false;

    char op = 0; /* 's', 'd', 'p', 'q', '=', 'y', 'a', 'i', 'c' */

    /* s/// payload */
    regex_t s_re;
    bool    s_has_re = false;
    std::string s_repl;
    bool    s_global = false;
    bool    s_print = false;
    bool    s_icase = false;
    int     s_nth = 1;

    /* y/// payload */
    std::string y_src;
    std::string y_dst;

    /* a/i/c text */
    std::string text;
};

void sed_free_cmds(std::vector<SedCmd> &cmds) {
    for (auto &c : cmds) {
        if (c.addr1.has_re) regfree(&c.addr1.re);
        if (c.addr2.has_re) regfree(&c.addr2.re);
        if (c.s_has_re) regfree(&c.s_re);
    }
    cmds.clear();
}

bool sed_read_delimited(const std::string &s, size_t &pos, char delim, std::string &out) {
    out.clear();
    while (pos < s.size()) {
        if (s[pos] == '\\' && pos + 1 < s.size()) {
            if (s[pos + 1] == delim) {
                out.push_back(delim);
                pos += 2;
                continue;
            }
            out.push_back(s[pos]);
            out.push_back(s[pos + 1]);
            pos += 2;
            continue;
        }
        if (s[pos] == delim) {
            pos++;
            return true;
        }
        out.push_back(s[pos++]);
    }
    return false;
}

bool sed_parse_addr(const std::string &s, size_t &pos, bool extended, SedAddr &addr) {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) pos++;
    if (pos >= s.size()) return false;

    if (std::isdigit(static_cast<unsigned char>(s[pos]))) {
        unsigned long n = 0;
        while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
            n = n * 10UL + static_cast<unsigned long>(s[pos++] - '0');
        }
        addr.kind = SedAddrKind::LINE;
        addr.line_num = n;
        return true;
    }
    if (s[pos] == '$') {
        pos++;
        addr.kind = SedAddrKind::LAST;
        return true;
    }
    if (s[pos] == '/' || (s[pos] == '\\' && pos + 1 < s.size())) {
        char delim = '/';
        if (s[pos] == '\\') {
            delim = s[pos + 1];
            pos += 2;
        } else {
            pos++;
        }
        std::string pat;
        if (!sed_read_delimited(s, pos, delim, pat)) {
            std::cerr << "omnivault sed: unterminated address regex\n";
            return false;
        }
        int cflags = (extended ? REG_EXTENDED : 0) | REG_NOSUB;
        int rc = regcomp(&addr.re, pat.c_str(), cflags);
        if (rc != 0) {
            char errbuf[256];
            regerror(rc, &addr.re, errbuf, sizeof(errbuf));
            std::cerr << "omnivault sed: address regex error: " << errbuf << "\n";
            return false;
        }
        addr.kind = SedAddrKind::REGEX;
        addr.has_re = true;
        return true;
    }
    return false;
}

bool sed_parse_script(const std::string &script, bool extended, std::vector<SedCmd> &cmds) {
    size_t pos = 0;
    while (pos < script.size()) {
        while (pos < script.size() && (script[pos] == ' ' || script[pos] == '\t' ||
                                       script[pos] == '\n' || script[pos] == '\r' ||
                                       script[pos] == ';')) {
            pos++;
        }
        if (pos >= script.size()) break;
        if (script[pos] == '#') {
            while (pos < script.size() && script[pos] != '\n') pos++;
            continue;
        }

        SedCmd cmd;
        if (sed_parse_addr(script, pos, extended, cmd.addr1)) {
            while (pos < script.size() && (script[pos] == ' ' || script[pos] == '\t')) pos++;
            if (pos < script.size() && script[pos] == ',') {
                pos++;
                if (!sed_parse_addr(script, pos, extended, cmd.addr2)) {
                    if (cmd.addr1.has_re) regfree(&cmd.addr1.re);
                    return false;
                }
                cmd.has_range = true;
            }
        }

        while (pos < script.size() && (script[pos] == ' ' || script[pos] == '\t')) pos++;
        if (pos < script.size() && script[pos] == '!') {
            cmd.negate = true;
            pos++;
            while (pos < script.size() && (script[pos] == ' ' || script[pos] == '\t')) pos++;
        }
        if (pos >= script.size()) {
            if (cmd.addr1.has_re) regfree(&cmd.addr1.re);
            if (cmd.addr2.has_re) regfree(&cmd.addr2.re);
            std::cerr << "omnivault sed: missing command\n";
            return false;
        }

        char op = script[pos++];
        cmd.op = op;

        if (op == 's') {
            if (pos >= script.size()) {
                std::cerr << "omnivault sed: unterminated 's' command\n";
                if (cmd.addr1.has_re) regfree(&cmd.addr1.re);
                if (cmd.addr2.has_re) regfree(&cmd.addr2.re);
                return false;
            }
            char delim = script[pos++];
            std::string pat, repl;
            if (!sed_read_delimited(script, pos, delim, pat) ||
                !sed_read_delimited(script, pos, delim, repl)) {
                std::cerr << "omnivault sed: unterminated 's' command\n";
                if (cmd.addr1.has_re) regfree(&cmd.addr1.re);
                if (cmd.addr2.has_re) regfree(&cmd.addr2.re);
                return false;
            }
            cmd.s_repl = repl;
            cmd.s_nth = 1;
            while (pos < script.size() && script[pos] != ';' && script[pos] != '\n' && script[pos] != '\r') {
                char f = script[pos++];
                if (f == 'g') cmd.s_global = true;
                else if (f == 'p') cmd.s_print = true;
                else if (f == 'i' || f == 'I') cmd.s_icase = true;
                else if (std::isdigit(static_cast<unsigned char>(f))) {
                    int num = f - '0';
                    while (pos < script.size() && std::isdigit(static_cast<unsigned char>(script[pos]))) {
                        num = num * 10 + (script[pos++] - '0');
                    }
                    cmd.s_nth = (num > 0) ? num : 1;
                } else if (f == ' ' || f == '\t') {
                    continue;
                } else {
                    std::cerr << "omnivault sed: unknown 's' flag '" << f << "'\n";
                    if (cmd.addr1.has_re) regfree(&cmd.addr1.re);
                    if (cmd.addr2.has_re) regfree(&cmd.addr2.re);
                    return false;
                }
            }
            int cflags = (extended ? REG_EXTENDED : 0) | (cmd.s_icase ? REG_ICASE : 0);
            int rc = regcomp(&cmd.s_re, pat.c_str(), cflags);
            if (rc != 0) {
                char errbuf[256];
                regerror(rc, &cmd.s_re, errbuf, sizeof(errbuf));
                std::cerr << "omnivault sed: regex error in 's': " << errbuf << "\n";
                if (cmd.addr1.has_re) regfree(&cmd.addr1.re);
                if (cmd.addr2.has_re) regfree(&cmd.addr2.re);
                return false;
            }
            cmd.s_has_re = true;
        } else if (op == 'y') {
            if (pos >= script.size()) {
                std::cerr << "omnivault sed: unterminated 'y' command\n";
                return false;
            }
            char delim = script[pos++];
            if (!sed_read_delimited(script, pos, delim, cmd.y_src) ||
                !sed_read_delimited(script, pos, delim, cmd.y_dst) ||
                cmd.y_src.size() != cmd.y_dst.size()) {
                std::cerr << "omnivault sed: invalid 'y' command (lengths must match)\n";
                return false;
            }
        } else if (op == 'a' || op == 'i' || op == 'c') {
            if (pos < script.size() && script[pos] == '\\') pos++;
            if (pos < script.size() && (script[pos] == '\n' || script[pos] == ' ' || script[pos] == '\t')) pos++;
            size_t start = pos;
            while (pos < script.size() && script[pos] != '\n') pos++;
            cmd.text = script.substr(start, pos - start);
            if (!cmd.text.empty() && cmd.text.back() == '\r') cmd.text.pop_back();
        } else if (op == 'd' || op == 'p' || op == 'q' || op == '=') {
            /* No arguments */
        } else {
            std::cerr << "omnivault sed: unknown command '" << op << "'\n";
            if (cmd.addr1.has_re) regfree(&cmd.addr1.re);
            if (cmd.addr2.has_re) regfree(&cmd.addr2.re);
            return false;
        }

        cmds.push_back(cmd);
    }
    return true;
}

bool sed_addr_matches(const SedAddr &a, unsigned long line_no, bool is_last, const std::string &line) {
    switch (a.kind) {
        case SedAddrKind::NONE:  return true;
        case SedAddrKind::LINE:  return line_no == a.line_num;
        case SedAddrKind::LAST:  return is_last;
        case SedAddrKind::REGEX: return regexec(&a.re, line.c_str(), 0, nullptr, 0) == 0;
    }
    return false;
}

bool sed_cmd_applies(SedCmd &cmd, unsigned long line_no, bool is_last, const std::string &line) {
    bool active = false;
    if (!cmd.has_range) {
        active = sed_addr_matches(cmd.addr1, line_no, is_last, line);
    } else {
        if (!cmd.in_range) {
            if (sed_addr_matches(cmd.addr1, line_no, is_last, line)) {
                active = true;
                if (!(cmd.addr2.kind == SedAddrKind::LINE && cmd.addr2.line_num <= line_no)) {
                    cmd.in_range = true;
                }
            }
        } else {
            active = true;
            if (sed_addr_matches(cmd.addr2, line_no, is_last, line)) {
                cmd.in_range = false;
            }
        }
    }
    return cmd.negate ? !active : active;
}

void sed_append_replacement(std::string &out, const std::string &repl,
                            const std::string &src, const regmatch_t pm[10]) {
    for (size_t i = 0; i < repl.size(); ++i) {
        if (repl[i] == '&') {
            if (pm[0].rm_so >= 0 && pm[0].rm_eo >= pm[0].rm_so) {
                out.append(src, static_cast<size_t>(pm[0].rm_so),
                           static_cast<size_t>(pm[0].rm_eo - pm[0].rm_so));
            }
        } else if (repl[i] == '\\' && i + 1 < repl.size()) {
            char nxt = repl[++i];
            if (nxt >= '1' && nxt <= '9') {
                int idx = nxt - '0';
                if (pm[idx].rm_so >= 0 && pm[idx].rm_eo >= pm[idx].rm_so) {
                    out.append(src, static_cast<size_t>(pm[idx].rm_so),
                               static_cast<size_t>(pm[idx].rm_eo - pm[idx].rm_so));
                }
            } else if (nxt == 'n') {
                out.push_back('\n');
            } else if (nxt == 't') {
                out.push_back('\t');
            } else {
                out.push_back(nxt);
            }
        } else {
            out.push_back(repl[i]);
        }
    }
}

bool sed_apply_subst(const SedCmd &cmd, std::string &line) {
    std::string out;
    size_t pos = 0;
    int occurrence = 0;
    bool did_sub = false;
    bool prev_was_empty = false;

    while (pos <= line.size()) {
        regmatch_t pm[10];
        for (int k = 0; k < 10; ++k) { pm[k].rm_so = -1; pm[k].rm_eo = -1; }
        int eflags = (pos > 0) ? REG_NOTBOL : 0;
        if (regexec(&cmd.s_re, line.c_str() + pos, 10, pm, eflags) != 0) {
            break;
        }
        size_t rel_s = static_cast<size_t>(pm[0].rm_so);
        size_t rel_e = static_cast<size_t>(pm[0].rm_eo);
        size_t abs_s = pos + rel_s;
        size_t abs_e = pos + rel_e;

        if (prev_was_empty && rel_s == 0 && rel_e == 0) {
            if (pos < line.size()) {
                out.push_back(line[pos++]);
                prev_was_empty = false;
                continue;
            }
            break;
        }

        occurrence++;
        bool should_replace = cmd.s_global ? (occurrence >= cmd.s_nth) : (occurrence == cmd.s_nth);

        if (should_replace) {
            out.append(line, pos, rel_s);
            regmatch_t abs_pm[10];
            for (int k = 0; k < 10; ++k) {
                if (pm[k].rm_so >= 0 && pm[k].rm_eo >= 0) {
                    abs_pm[k].rm_so = static_cast<regoff_t>(pos) + pm[k].rm_so;
                    abs_pm[k].rm_eo = static_cast<regoff_t>(pos) + pm[k].rm_eo;
                } else {
                    abs_pm[k].rm_so = -1;
                    abs_pm[k].rm_eo = -1;
                }
            }
            sed_append_replacement(out, cmd.s_repl, line, abs_pm);
            did_sub = true;
            pos = abs_e;
            prev_was_empty = (abs_s == abs_e);
            if (!cmd.s_global) break;
            if (prev_was_empty && pos == line.size()) break;
        } else {
            size_t advance = (abs_e > pos) ? abs_e : (pos + 1);
            if (advance > line.size()) advance = line.size();
            out.append(line, pos, advance - pos);
            pos = advance;
            prev_was_empty = false;
        }
    }

    if (did_sub) {
        if (pos <= line.size()) out.append(line, pos, line.size() - pos);
        line.swap(out);
    }
    return did_sub;
}

void sed_run_stream(std::istream &in, std::ostream &out, std::vector<SedCmd> &cmds,
                    bool quiet, unsigned long &line_no, bool &quit_now) {
    std::string cur, next;
    bool have_cur = static_cast<bool>(std::getline(in, cur));
    while (have_cur && !quit_now) {
        bool have_next = static_cast<bool>(std::getline(in, next));
        bool is_last = !have_next;
        line_no++;

        bool deleted = false;
        std::vector<std::string> append_queue;

        for (auto &cmd : cmds) {
            if (!sed_cmd_applies(cmd, line_no, is_last, cur)) continue;

            if (cmd.op == 's') {
                if (sed_apply_subst(cmd, cur) && cmd.s_print) {
                    out << cur << "\n";
                }
            } else if (cmd.op == 'd') {
                deleted = true;
                break;
            } else if (cmd.op == 'p') {
                out << cur << "\n";
            } else if (cmd.op == 'q') {
                if (!quiet) out << cur << "\n";
                for (const auto &a : append_queue) out << a << "\n";
                quit_now = true;
                deleted = true;
                break;
            } else if (cmd.op == '=') {
                out << line_no << "\n";
            } else if (cmd.op == 'y') {
                for (char &ch : cur) {
                    size_t idx = cmd.y_src.find(ch);
                    if (idx != std::string::npos) ch = cmd.y_dst[idx];
                }
            } else if (cmd.op == 'i') {
                out << cmd.text << "\n";
            } else if (cmd.op == 'a') {
                append_queue.push_back(cmd.text);
            } else if (cmd.op == 'c') {
                out << cmd.text << "\n";
                deleted = true;
                break;
            }
        }

        if (!deleted && !quiet) {
            out << cur << "\n";
        }
        if (!quit_now) {
            for (const auto &a : append_queue) {
                out << a << "\n";
            }
        }

        if (have_next) {
            cur.swap(next);
        }
        have_cur = have_next;
    }
}

int applet_sed(int argc, char **argv) {
    bool quiet = false;
    bool extended = false;
    bool in_place = false;
    std::string backup_suffix;
    std::vector<std::string> scripts;
    std::vector<std::string> files;
    bool end_opts = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (!end_opts && arg == "--") {
            end_opts = true;
            continue;
        }
        if (!end_opts && arg == "--help") {
            std::cout << "Usage: sed [-nEr] [-i[SUFFIX]] [-e SCRIPT] [-f SFILE] [SCRIPT] [FILE]...\n";
            return 0;
        }
        if (!end_opts && arg.size() > 1 && arg[0] == '-') {
            if (arg.rfind("-i", 0) == 0) {
                in_place = true;
                backup_suffix = arg.substr(2);
                continue;
            }
            for (size_t j = 1; j < arg.size(); ++j) {
                char c = arg[j];
                if (c == 'n') quiet = true;
                else if (c == 'E' || c == 'r') extended = true;
                else if (c == 'e') {
                    if (j + 1 < arg.size()) scripts.push_back(arg.substr(j + 1));
                    else if (i + 1 < argc) scripts.emplace_back(argv[++i]);
                    else {
                        std::cerr << "omnivault sed: option '-e' requires an argument\n";
                        return 1;
                    }
                    break;
                } else if (c == 'f') {
                    std::string sfile;
                    if (j + 1 < arg.size()) sfile = arg.substr(j + 1);
                    else if (i + 1 < argc) sfile = argv[++i];
                    else {
                        std::cerr << "omnivault sed: option '-f' requires an argument\n";
                        return 1;
                    }
                    std::ifstream sf(sfile);
                    if (!sf.is_open()) {
                        std::cerr << "omnivault sed: cannot read '" << sfile << "': " << std::strerror(errno) << "\n";
                        return 1;
                    }
                    std::string content((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
                    scripts.push_back(content);
                    break;
                } else {
                    std::cerr << "omnivault sed: invalid option -- '" << c << "'\n";
                    return 1;
                }
            }
        } else {
            if (scripts.empty()) {
                scripts.push_back(arg);
            } else {
                files.push_back(arg);
            }
        }
    }

    if (scripts.empty()) {
        std::cerr << "Usage: sed [-nEr] [-i[SUFFIX]] [-e SCRIPT] [SCRIPT] [FILE]...\n";
        return 1;
    }

    std::vector<SedCmd> cmds;
    for (const auto &sc : scripts) {
        if (!sed_parse_script(sc, extended, cmds)) {
            sed_free_cmds(cmds);
            return 1;
        }
    }

    int status = 0;
    if (files.empty()) {
        unsigned long line_no = 0;
        bool quit_now = false;
        sed_run_stream(std::cin, std::cout, cmds, quiet, line_no, quit_now);
    } else if (in_place) {
        for (const auto &fpath : files) {
            std::ifstream ifs(fpath);
            if (!ifs.is_open()) {
                std::cerr << "omnivault sed: " << fpath << ": " << std::strerror(errno) << "\n";
                status = 1;
                continue;
            }
            std::string tmp_path = fpath + ".omnised.tmp";
            std::ofstream ofs(tmp_path);
            if (!ofs.is_open()) {
                std::cerr << "omnivault sed: cannot create temp file '" << tmp_path << "'\n";
                status = 1;
                continue;
            }
            for (auto &c : cmds) c.in_range = false;
            unsigned long line_no = 0;
            bool quit_now = false;
            sed_run_stream(ifs, ofs, cmds, quiet, line_no, quit_now);
            ifs.close();
            ofs.close();

            if (!backup_suffix.empty()) {
                std::string bak = fpath + backup_suffix;
                (void)std::rename(fpath.c_str(), bak.c_str());
            }
            if (std::rename(tmp_path.c_str(), fpath.c_str()) != 0) {
                std::cerr << "omnivault sed: failed to replace '" << fpath << "': " << std::strerror(errno) << "\n";
                (void)unlink(tmp_path.c_str());
                status = 1;
            }
        }
    } else {
        unsigned long line_no = 0;
        bool quit_now = false;
        for (const auto &fpath : files) {
            if (quit_now) break;
            if (fpath == "-") {
                sed_run_stream(std::cin, std::cout, cmds, quiet, line_no, quit_now);
                continue;
            }
            std::ifstream ifs(fpath);
            if (!ifs.is_open()) {
                std::cerr << "omnivault sed: " << fpath << ": " << std::strerror(errno) << "\n";
                status = 1;
                continue;
            }
            sed_run_stream(ifs, std::cout, cmds, quiet, line_no, quit_now);
        }
    }

    sed_free_cmds(cmds);
    return status;
}

} /* namespace */

extern "C" int omni_quasar_main(int argc, char **argv) {
    if (argc < 1) return 1;

    const char *prog = quasar_basename(argv[0]);

    if (std::strcmp(prog, "grep") == 0 || std::strcmp(prog, "egrep") == 0 || std::strcmp(prog, "fgrep") == 0) {
        return applet_grep(argc, argv, prog);
    }
    if (std::strcmp(prog, "sed") == 0) {
        return applet_sed(argc, argv);
    }

    if (argc > 1) {
        if (std::strcmp(argv[1], "grep") == 0 || std::strcmp(argv[1], "egrep") == 0 || std::strcmp(argv[1], "fgrep") == 0) {
            return applet_grep(argc - 1, argv + 1, argv[1]);
        }
        if (std::strcmp(argv[1], "sed") == 0) {
            return applet_sed(argc - 1, argv + 1);
        }
    }

    return applet_grep(argc, argv, "grep");
}
