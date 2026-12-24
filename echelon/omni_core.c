/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Prime-Hash Multi-Call Binary Dispatcher & Dual-Mode Entry Point
 *
 * - Filename:    omni_core.c
 * - Layer Tier:  Tier 0 (Metal Dispatcher - Pure C89)
 * - Language:    ANSI C89
 * - Description: Implements argv[0] routing, PID 1 detection, .rodata registry,
 *                and interleaved command chain dispatcher.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#include "omnivault.h"
#include "omni_cli.h"
#include "omni_bridge.h"
#include "utility_nullmatter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

static const char* get_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static int dispatch_nullmatter(int argc, char **argv) {
    const char *prog = get_basename(argv[0]);
    return utility_nullmatter_dispatch(NULL, prog, argc, argv);
}

static int dispatch_echelond(int argc, char **argv) {
    int recover = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--recover") == 0) {
            recover = 1;
        }
    }
    return omni_titan_daemon(-1, recover);
}

/* =========================================================================
 * Compiled-in Applet Option Specifications
 * ========================================================================= */

static const omni_opt_t ar_opts[] = {
    { "d", OMNI_ARG_NONE },
    { "p", OMNI_ARG_NONE },
    { "q", OMNI_ARG_NONE },
    { "r", OMNI_ARG_NONE },
    { "t", OMNI_ARG_NONE },
    { "x", OMNI_ARG_NONE },
    { "-d", OMNI_ARG_NONE },
    { "-p", OMNI_ARG_NONE },
    { "-q", OMNI_ARG_NONE },
    { "-r", OMNI_ARG_NONE },
    { "-t", OMNI_ARG_NONE },
    { "-x", OMNI_ARG_NONE }
};

static const omni_opt_t cat_opts[] = {
    { "-A", OMNI_ARG_NONE },
    { "-n", OMNI_ARG_NONE },
    { "-u", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t chmod_opts[] = {
    { "-R", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t chown_opts[] = {
    { "-R", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t cp_opts[] = {
    { "-a", OMNI_ARG_NONE },
    { "-f", OMNI_ARG_NONE },
    { "-i", OMNI_ARG_NONE },
    { "-p", OMNI_ARG_NONE },
    { "-r", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t grep_opts[] = {
    { "-E", OMNI_ARG_NONE },
    { "-F", OMNI_ARG_NONE },
    { "-c", OMNI_ARG_NONE },
    { "-i", OMNI_ARG_NONE },
    { "-l", OMNI_ARG_NONE },
    { "-n", OMNI_ARG_NONE },
    { "-q", OMNI_ARG_NONE },
    { "-r", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t gzip_opts[] = {
    { "-1", OMNI_ARG_NONE },
    { "-9", OMNI_ARG_NONE },
    { "-c", OMNI_ARG_NONE },
    { "-d", OMNI_ARG_NONE },
    { "-f", OMNI_ARG_NONE },
    { "-k", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t halt_opts[] = {
    { "-f", OMNI_ARG_NONE },
    { "-n", OMNI_ARG_NONE },
    { "-w", OMNI_ARG_NONE }
};

static const omni_opt_t kill_opts[] = {
    { "-15", OMNI_ARG_NONE },
    { "-9", OMNI_ARG_NONE },
    { "-l", OMNI_ARG_NONE },
    { "-s", OMNI_ARG_NONE }
};

static const omni_opt_t ls_opts[] = {
    { "-1", OMNI_ARG_NONE },
    { "-A", OMNI_ARG_NONE },
    { "-F", OMNI_ARG_NONE },
    { "-L", OMNI_ARG_NONE },
    { "-R", OMNI_ARG_NONE },
    { "-a", OMNI_ARG_NONE },
    { "-h", OMNI_ARG_NONE },
    { "-l", OMNI_ARG_NONE },
    { "-r", OMNI_ARG_NONE },
    { "-t", OMNI_ARG_NONE }
};

static const omni_opt_t mkdir_opts[] = {
    { "-m", OMNI_ARG_NONE },
    { "-p", OMNI_ARG_NONE }
};

static const omni_opt_t mount_opts[] = {
    { "--bind", OMNI_ARG_NONE },
    { "--rbind", OMNI_ARG_NONE },
    { "-a", OMNI_ARG_NONE },
    { "-o", OMNI_ARG_NONE },
    { "-r", OMNI_ARG_NONE },
    { "-t", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE },
    { "-w", OMNI_ARG_NONE }
};

static const omni_opt_t mv_opts[] = {
    { "-f", OMNI_ARG_NONE },
    { "-i", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t reboot_opts[] = {
    { "-f", OMNI_ARG_NONE },
    { "-n", OMNI_ARG_NONE }
};

static const omni_opt_t rm_opts[] = {
    { "-f", OMNI_ARG_NONE },
    { "-i", OMNI_ARG_NONE },
    { "-r", OMNI_ARG_NONE },
    { "-rf", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t sed_opts[] = {
    { "-E", OMNI_ARG_NONE },
    { "-e", OMNI_ARG_NONE },
    { "-f", OMNI_ARG_PATH },
    { "-i", OMNI_ARG_NONE },
    { "-n", OMNI_ARG_NONE },
    { "-r", OMNI_ARG_NONE }
};

static const omni_opt_t wget_opts[] = {
    { "--http2", OMNI_ARG_NONE },
    { "--spider", OMNI_ARG_NONE },
    { "-O", OMNI_ARG_PATH },
    { "-P", OMNI_ARG_DIR  },
    { "-S", OMNI_ARG_NONE },
    { "-c", OMNI_ARG_NONE },
    { "-q", OMNI_ARG_NONE }
};

static const omni_opt_t ping_opts[] = {
    { "-W", OMNI_ARG_NONE },
    { "-c", OMNI_ARG_NONE },
    { "-i", OMNI_ARG_NONE },
    { "-p", OMNI_ARG_NONE },
    { "-q", OMNI_ARG_NONE },
    { "-s", OMNI_ARG_NONE }
};

static const omni_opt_t httpd_opts[] = {
    { "--once", OMNI_ARG_NONE },
    { "-f", OMNI_ARG_NONE },
    { "-h", OMNI_ARG_DIR  },
    { "-p", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t modprobe_opts[] = {
    { "-S", OMNI_ARG_NONE },
    { "-d", OMNI_ARG_DIR  },
    { "-f", OMNI_ARG_NONE },
    { "-n", OMNI_ARG_NONE },
    { "-q", OMNI_ARG_NONE },
    { "-r", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t service_opts[] = {
    { "blame", OMNI_ARG_NONE },
    { "hud", OMNI_ARG_NONE },
    { "list", OMNI_ARG_NONE },
    { "pulse", OMNI_ARG_NONE },
    { "reload", OMNI_ARG_NONE },
    { "restart", OMNI_ARG_NONE },
    { "start", OMNI_ARG_NONE },
    { "status", OMNI_ARG_NONE },
    { "stop", OMNI_ARG_NONE },
    { "tree", OMNI_ARG_NONE }
};

static const omni_opt_t tar_opts[] = {
    { "c", OMNI_ARG_NONE },
    { "t", OMNI_ARG_NONE },
    { "x", OMNI_ARG_NONE },
    { "-C", OMNI_ARG_DIR  },
    { "-J", OMNI_ARG_NONE },
    { "-c", OMNI_ARG_NONE },
    { "-f", OMNI_ARG_PATH },
    { "-t", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE },
    { "-x", OMNI_ARG_NONE },
    { "-z", OMNI_ARG_NONE }
};

static const omni_opt_t touch_opts[] = {
    { "-a", OMNI_ARG_NONE },
    { "-c", OMNI_ARG_NONE },
    { "-m", OMNI_ARG_NONE },
    { "-t", OMNI_ARG_NONE }
};

static const omni_opt_t umount_opts[] = {
    { "-a", OMNI_ARG_NONE },
    { "-f", OMNI_ARG_NONE },
    { "-l", OMNI_ARG_NONE },
    { "-r", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE }
};

static const omni_opt_t xz_opts[] = {
    { "-0", OMNI_ARG_NONE },
    { "-1", OMNI_ARG_NONE },
    { "-9", OMNI_ARG_NONE },
    { "-c", OMNI_ARG_NONE },
    { "-d", OMNI_ARG_NONE },
    { "-f", OMNI_ARG_NONE },
    { "-k", OMNI_ARG_NONE },
    { "-q", OMNI_ARG_NONE },
    { "-t", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE },
    { "-z", OMNI_ARG_NONE },
    { "--compress", OMNI_ARG_NONE },
    { "--decompress", OMNI_ARG_NONE },
    { "--force", OMNI_ARG_NONE },
    { "--keep", OMNI_ARG_NONE },
    { "--list", OMNI_ARG_NONE },
    { "--test", OMNI_ARG_NONE },
    { "--verbose", OMNI_ARG_NONE }
};

static const omni_opt_t zstd_opts[] = {
    { "-c", OMNI_ARG_NONE },
    { "-d", OMNI_ARG_NONE },
    { "-f", OMNI_ARG_NONE },
    { "-k", OMNI_ARG_NONE },
    { "-q", OMNI_ARG_NONE },
    { "-v", OMNI_ARG_NONE },
    { "-z", OMNI_ARG_NONE }
};

/* =========================================================================
 * .rodata Applet Registry (MUST remain strictly alphabetical)
 * ========================================================================= */

const omni_applet_t omni_applets[] = {
    { "ar",         dispatch_nullmatter, ar_opts,       12, OMNI_ARG_PATH },
    { "cat",        omni_matrix_main,    cat_opts,      4,  OMNI_ARG_PATH },
    { "chmod",      dispatch_nullmatter, chmod_opts,    2,  OMNI_ARG_PATH },
    { "chown",      dispatch_nullmatter, chown_opts,    2,  OMNI_ARG_PATH },
    { "cp",         omni_matrix_main,    cp_opts,       6,  OMNI_ARG_PATH },
    { "dd",         omni_matrix_main,    NULL,          0,  OMNI_ARG_PATH },
    { "echctl",     omni_titan_main,     service_opts,  10, OMNI_ARG_SERVICE },
    { "echelond",   dispatch_echelond,   NULL,          0,  OMNI_ARG_NONE },
    { "egrep",      omni_quasar_main,    grep_opts,     9,  OMNI_ARG_PATH },
    { "fgrep",      omni_quasar_main,    grep_opts,     9,  OMNI_ARG_PATH },
    { "grep",       omni_quasar_main,    grep_opts,     9,  OMNI_ARG_PATH },
    { "gunzip",     dispatch_nullmatter, gzip_opts,     7,  OMNI_ARG_PATH },
    { "gzip",       dispatch_nullmatter, gzip_opts,     7,  OMNI_ARG_PATH },
    { "halt",       omni_solaris_main,   halt_opts,     3,  OMNI_ARG_NONE },
    { "httpd",      omni_ion_main,       httpd_opts,    5,  OMNI_ARG_NONE },
    { "init",       omni_solaris_main,   NULL,          0,  OMNI_ARG_NONE },
    { "insmod",     omni_vanguard_main,  NULL,          0,  OMNI_ARG_PATH },
    { "kill",       omni_vector_main,    kill_opts,     4,  OMNI_ARG_NONE },
    { "less",       omni_horizon_main,   NULL,          0,  OMNI_ARG_PATH },
    { "linuxrc",    omni_solaris_main,   NULL,          0,  OMNI_ARG_NONE },
    { "ln",         dispatch_nullmatter, NULL,          0,  OMNI_ARG_PATH },
    { "ls",         omni_matrix_main,    ls_opts,       10, OMNI_ARG_PATH },
    { "md5sum",     dispatch_nullmatter, NULL,          0,  OMNI_ARG_PATH },
    { "mkdir",      omni_matrix_main,    mkdir_opts,    2,  OMNI_ARG_DIR  },
    { "modprobe",   omni_vanguard_main,  modprobe_opts, 7,  OMNI_ARG_NONE },
    { "more",       omni_horizon_main,   NULL,          0,  OMNI_ARG_PATH },
    { "mount",      omni_orbit_main,     mount_opts,    8,  OMNI_ARG_PATH },
    { "mv",         omni_matrix_main,    mv_opts,       3,  OMNI_ARG_PATH },
    { "nice",       omni_vector_main,    NULL,          0,  OMNI_ARG_NONE },
    { "omniash",    omni_nebula_main,    NULL,          0,  OMNI_ARG_PATH },
    { "ping",       omni_ion_main,       ping_opts,     6,  OMNI_ARG_NONE },
    { "poweroff",   omni_solaris_main,   halt_opts,     3,  OMNI_ARG_NONE },
    { "readlink",   dispatch_nullmatter, NULL,          0,  OMNI_ARG_PATH },
    { "reboot",     omni_solaris_main,   reboot_opts,   2,  OMNI_ARG_NONE },
    { "rm",         omni_matrix_main,    rm_opts,       5,  OMNI_ARG_PATH },
    { "rmmod",      omni_vanguard_main,  NULL,          0,  OMNI_ARG_NONE },
    { "sanitize",   omni_matrix_main,    NULL,          0,  OMNI_ARG_PATH },
    { "sed",        omni_quasar_main,    sed_opts,      6,  OMNI_ARG_PATH },
    { "service",    omni_titan_main,     service_opts,  10, OMNI_ARG_SERVICE },
    { "sh",         omni_nebula_main,    NULL,          0,  OMNI_ARG_PATH },
    { "sha256sum",  dispatch_nullmatter, NULL,          0,  OMNI_ARG_PATH },
    { "tar",        dispatch_nullmatter, tar_opts,      11, OMNI_ARG_PATH },
    { "tictactoe",  omni_tui_main,       NULL,          0,  OMNI_ARG_NONE },
    { "touch",      omni_matrix_main,    touch_opts,    4,  OMNI_ARG_PATH },
    { "tui",        omni_tui_main,       NULL,          0,  OMNI_ARG_NONE },
    { "umount",     omni_orbit_main,     umount_opts,   5,  OMNI_ARG_PATH },
    { "unxz",       dispatch_nullmatter, xz_opts,       18, OMNI_ARG_PATH },
    { "unzstd",     dispatch_nullmatter, zstd_opts,     7,  OMNI_ARG_PATH },
    { "vi",         omni_horizon_main,   NULL,          0,  OMNI_ARG_PATH },
    { "wget",       omni_ion_main,       wget_opts,     7,  OMNI_ARG_NONE },
    { "xz",         dispatch_nullmatter, xz_opts,       18, OMNI_ARG_PATH },
    { "xzcat",      dispatch_nullmatter, xz_opts,       18, OMNI_ARG_PATH },
    { "zcat",       dispatch_nullmatter, gzip_opts,     7,  OMNI_ARG_PATH },
    { "zstd",       dispatch_nullmatter, zstd_opts,     7,  OMNI_ARG_PATH },
    { "zstdcat",    dispatch_nullmatter, zstd_opts,     7,  OMNI_ARG_PATH }
};

const size_t omni_applet_count = sizeof(omni_applets) / sizeof(omni_applets[0]);

static void print_help(void) {
    omni_print_version();
    printf("\nUsage: omnivault [applet [args]...] [:: applet2...] [++ applet3...]\n");
    printf("   or: <applet_name> [args...]\n\n");
    printf("Autocomplete & Chaining Hints:\n");
    printf("  eval \"$(omnivault --completion-script)\"\n");
    printf("  <applet> {tab}     Suggest subcommands & options (e.g. ar {tab}, service {tab})\n");
    printf("  <applet> -{tab}    Suggest flag options (e.g. xz -{tab}, ls -{tab})\n");
    printf("  <cmd1> :: {tab}    Suggest chained applets & options\n\n");
    printf("Sovereign Clean-Room GPLv3 Applets (55 Registered Utilities):\n");
    printf("  [System & PID 1 Init]\n");
    printf("    init, omnid, echelond, echctl, service, halt, poweroff, reboot, linuxrc\n\n");
    printf("  [Package Management Suite]\n");
    printf("    arch-utils, deb-pkg, rpm-pkg, arch-pkg, runepkg, util_dvf, pacfiend, crackpkg\n\n");
    printf("  [Process, Storage & Kernel Modules]\n");
    printf("    mount, umount, insmod, rmmod, modprobe, kill, nice\n\n");
    printf("  [Filesystem & Data Manipulators]\n");
    printf("    cat, cp, dd, ls, mkdir, mv, readlink, rm, sanitize, touch\n");
    printf("    chmod, chown, ln\n\n");
    printf("  [Pattern Matching & Stream Editing]\n");
    printf("    egrep, fgrep, grep, sed\n\n");
    printf("  [Text Viewers, PTY Editor & Dashboards]\n");
    printf("    less, more, vi, tui, tictactoe\n\n");
    printf("  [Layer 0 Network Stack]\n");
    printf("    httpd, ping, wget\n\n");
    printf("  [Clean-Room Codecs, Archives & Digests]\n");
    printf("    ar, gunzip, gzip, md5sum, sha256sum, tar, unxz, unzstd, xz, xzcat,\n");
    printf("    zcat, zstd, zstdcat\n\n");
    printf("  [Rescue Shells]\n");
    printf("    omniash, sh\n\n");
}

OMNI_API int omni_library_init(void) {
    return 0;
}

OMNI_API const char* omni_get_version(void) {
    return "Omnivault 1.0.0-NOS multi-call binary (Upper Echelon /INIT)";
}

static int omni_is_utf8_supported(void) {
    const char *term = getenv("TERM");
    const char *lang = getenv("LC_ALL");

    if (term && (strcmp(term, "dumb") == 0 || strcmp(term, "raw") == 0)) {
        return 0;
    }

    if (!lang || !*lang) lang = getenv("LC_CTYPE");
    if (!lang || !*lang) lang = getenv("LANG");

    if (lang) {
        if (strstr(lang, "UTF-8") || strstr(lang, "utf-8") ||
            strstr(lang, "UTF8")  || strstr(lang, "utf8")) {
            return 1;
        }
        if (strcmp(lang, "C") == 0 || strcmp(lang, "POSIX") == 0) {
            return 0;
        }
    }

    if (term && (strstr(term, "xterm") || strstr(term, "linux") ||
                 strstr(term, "screen") || strstr(term, "tmux") ||
                 strstr(term, "rxvt")  || strstr(term, "alacritty") ||
                 strstr(term, "kitty") || strstr(term, "256color"))) {
        return 1;
    }

    return 0;
}

static int omni_is_color_supported(void) {
    const char *term;
    if (!isatty(STDOUT_FILENO)) {
        return 0;
    }
    if (getenv("NO_COLOR") != NULL) {
        return 0;
    }
    term = getenv("TERM");
    if (term && strcmp(term, "dumb") == 0) {
        return 0;
    }
    return 1;
}

OMNI_API void omni_print_version(void) {
    int color = omni_is_color_supported();
    int utf8  = omni_is_utf8_supported();

    const char *c_hi  = color ? "\033[1;36m" : "";
    const char *c_dim = color ? "\033[0;36m" : "";
    const char *c_act = color ? "\033[1;32m" : "";
    const char *c_rst = color ? "\033[0m"    : "";
    char clang_tag[64];
    char gcc_tag[64];

    clang_tag[0] = '\0';
    gcc_tag[0]   = '\0';

#if defined(__clang__)
    sprintf(clang_tag, "  %s[active: Clang %d.%d.%d]%s",
            c_act, __clang_major__, __clang_minor__, __clang_patchlevel__, c_rst);
#elif defined(__GNUC__)
    sprintf(gcc_tag, "  %s[active: GCC %d.%d.%d]%s",
            c_act, __GNUC__, __GNUC_MINOR__, __GNUC_PATCHLEVEL__, c_rst);
#endif

    if (utf8) {
        printf(
            "  %s┌─────┐%s   omnivault v1.0.0-NOS (multi-call binary)\n"
            " %s/%s│%s    /│%s   Solarus (C89 PID 1) + Titan (C++20)\n"
            "%s┌─────┐ │%s   OMNI-SPEECH (AF_UNIX) // GPLv3\n"
            "%s│     │/%s    Clang LTO / PGO / BOLT%s\n"
            "%s└─────┘%s     GCC LTO / IPA-PTA / PGO%s\n",
            c_hi, c_rst,
            c_hi, c_dim, c_hi, c_rst,
            c_hi, c_rst,
            c_hi, c_rst, clang_tag,
            c_hi, c_rst, gcc_tag
        );
    } else {
        printf(
            "  %s+-----+%s   omnivault v1.0.0-NOS (multi-call binary)\n"
            " %s/%s|%s    /|%s   Solarus (C89 PID 1) + Titan (C++20)\n"
            "%s+-----+ +%s   OMNI-SPEECH (AF_UNIX) // GPLv3\n"
            "%s|     |/%s    Clang LTO / PGO / BOLT%s\n"
            "%s+-----+%s     GCC LTO / IPA-PTA / PGO%s\n",
            c_hi, c_rst,
            c_hi, c_dim, c_hi, c_rst,
            c_hi, c_rst,
            c_hi, c_rst, clang_tag,
            c_hi, c_rst, gcc_tag
        );
    }
}

OMNI_API int omni_dispatch_call(const char *applet_name, int argc, char **argv) {
    const omni_applet_t *app;

    if (!applet_name || applet_name[0] == '\0') {
        print_help();
        return 0;
    }

    if (strcmp(applet_name, "omnivault") == 0 || strcmp(applet_name, "omni") == 0) {
        if (argc <= 1) {
            print_help();
            return 0;
        }
        if (strcmp(argv[1], "__complete") == 0) {
            return omni_complete(argc, argv);
        }
        if (strcmp(argv[1], "--completion-script") == 0 || strcmp(argv[1], "completion-script") == 0) {
            omni_print_completion_script(applet_name, stdout);
            return 0;
        }
        if (strcmp(argv[1], "--complete-line") == 0 || strcmp(argv[1], "complete-line") == 0) {
            const char *cline = (argc > 2) ? argv[2] : getenv("COMP_LINE");
            const char *cpoint_s = getenv("COMP_POINT");
            size_t cpoint = cline ? strlen(cline) : 0U;
            if (cpoint_s && cpoint_s[0] != '\0') {
                cpoint = (size_t)strtoul(cpoint_s, NULL, 10);
            }
            return omni_complete_line(cline, cpoint, stdout);
        }
        if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0 || strcmp(argv[1], "--list") == 0) {
            print_help();
            return 0;
        }
        if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "version") == 0) {
            omni_print_version();
            return 0;
        }
        return omni_dispatch_call(argv[1], argc - 1, argv + 1);
    }

    if (strcmp(applet_name, "--help") == 0 || strcmp(applet_name, "-h") == 0 || strcmp(applet_name, "help") == 0) {
        print_help();
        return 0;
    }
    if (strcmp(applet_name, "--version") == 0 || strcmp(applet_name, "-v") == 0 || strcmp(applet_name, "version") == 0) {
        omni_print_version();
        return 0;
    }

    app = omni_find_applet(applet_name);
    if (app && app->main_fn) {
        return app->main_fn(argc, argv);
    }

    if (utility_nullmatter_is_applet(applet_name)) {
        return utility_nullmatter_dispatch(NULL, applet_name, argc, argv);
    }

    return -1;
}

int main(int argc, char **argv) {
    const char *progname;
    omni_chain_t chain;

    if (argc < 1) {
        return 1;
    }

    progname = get_basename(argv[0]);

    if (getpid() == 1 || strcmp(progname, "INIT") == 0 || strcmp(progname, "init") == 0) {
        return omni_solaris_main(argc, argv);
    }

    if (strcmp(progname, "omnivault") == 0 || strcmp(progname, "omni") == 0) {
        if (argc > 1 && strcmp(argv[1], "__complete") == 0) {
            return omni_complete(argc, argv);
        }
        if (argc > 1 && (strcmp(argv[1], "--completion-script") == 0 || strcmp(argv[1], "completion-script") == 0)) {
            omni_print_completion_script(progname, stdout);
            return 0;
        }
        if (argc > 1 && (strcmp(argv[1], "--complete-line") == 0 || strcmp(argv[1], "complete-line") == 0)) {
            const char *cline = (argc > 2) ? argv[2] : getenv("COMP_LINE");
            const char *cpoint_s = getenv("COMP_POINT");
            size_t cpoint = cline ? strlen(cline) : 0U;
            if (cpoint_s && cpoint_s[0] != '\0') {
                cpoint = (size_t)strtoul(cpoint_s, NULL, 10);
            }
            return omni_complete_line(cline, cpoint, stdout);
        }
        if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0)) {
            print_help();
            return 0;
        }
        if (argc > 1 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "version") == 0)) {
            omni_print_version();
            return 0;
        }
        if (argc > 1) {
            if (omni_parse_chain(argc, argv, &chain, 1) == 0) {
                return omni_exec_chain(argv, &chain);
            } else {
                return 127;
            }
        }
        print_help();
        return 0;
    }

    return omni_dispatch_call(progname, argc, argv);
}
