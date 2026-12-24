/*******************************************************************************
 * Echelon Standalone (/INIT)
 * Independent Pure-Init Entry Point (Solarus PID 1 + Titan Supervisor + echctl)
 *
 * - Filename:    echelon_main.c
 * - Layer Tier:  Tier 0 (Standalone Metal Dispatcher — Pure ANSI C89)
 * - Language:    ANSI C89 (Zero Heap Allocation / Zero stdio)
 * - Description: Standalone multi-call dispatcher compiled with
 *                -DECHELON_STANDALONE. Zero package-manager or Omnivault bloat;
 *                routes PID 1 / init / poweroff / reboot to omni_solaris_main,
 *                echelond to omni_titan_daemon, and echctl / echelon subcommands
 *                to omni_titan_main using the Echelon gold ringed-planet theme.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#ifndef ECHELON_STANDALONE
#define ECHELON_STANDALONE 1
#endif

#include "omni_bridge.h"
#include "omni_echelon_branding.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

static void write_all_fd(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        off += (size_t)n;
    }
}

static const char *echelon_basename(const char *path) {
    const char *slash;
    if (!path) {
        return "echelon";
    }
    slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static int dispatch_standalone_daemon(int argc, char **argv, int start_idx) {
    int recover = 0;
    int i;
    for (i = start_idx; i < argc; i++) {
        if (strcmp(argv[i], "--recover") == 0) {
            recover = 1;
        }
    }
    return omni_titan_daemon(-1, recover);
}

static void print_echelon_version(void) {
    ech_ui_style_t st = ech_detect_style(STDOUT_FILENO);
    char buf[512];
    size_t pos = 0;

    pos = ech_fmt_title_line(buf, sizeof(buf), &st,
                             "Echelon /INIT v1.0 — Standalone Sovereign Init & Supervisor",
                             0);
    pos = ech_buf_append(buf, sizeof(buf), pos, "\n");
    if (st.use_color) {
        pos = ech_buf_append(buf, sizeof(buf), pos, ECH_DIM);
    }
    pos = ech_buf_append(buf, sizeof(buf), pos,
                         "  Tier 1: Solarus (C89 zero-heap PID 1)  |  Tier 2: Titan (C++20 zero-heap supervisor)\n");
    if (st.use_color) {
        pos = ech_buf_append(buf, sizeof(buf), pos, ECH_RST);
    }
    write_all_fd(STDOUT_FILENO, buf, pos);
}

static void print_echelon_help(void) {
    ech_ui_style_t st = ech_detect_style(STDOUT_FILENO);
    char buf[1536];
    size_t pos = 0;

    pos = ech_fmt_title_line(buf, sizeof(buf), &st,
                             "Echelon /INIT — Standalone Sovereign Init & Service Supervisor",
                             0);
    pos = ech_buf_append(buf, sizeof(buf), pos, "\n");
    pos = ech_buf_append(buf, sizeof(buf), pos,
                         "Usage:\n"
                         "  echelon <command> [args...]\n"
                         "  echctl  <list|status|start|stop|restart|reload|blame|tree|hud|pulse> [args...]\n"
                         "  echelond [--recover]\n"
                         "  init | halt | poweroff | reboot\n\n"
                         "Commands:\n"
                         "  list                 Show all supervised units and watchdog health\n"
                         "  status <unit>        Inspect unit state, PID, restarts, and limits\n");
    pos = ech_buf_append(buf, sizeof(buf), pos,
                         "  start|stop|restart   Control service lifecycle\n"
                         "  reload <unit>        Reload service configuration\n"
                         "  blame                Boot critical-path timing ranked slowest first\n"
                         "  tree                 Dependency DAG waves and cycle diagnostics\n"
                         "  hud [--shm <path>]   Live zero-/proc interactive TUI dashboard\n"
                         "  pulse [sec]          Timed soak verification (default 120s)\n"
                         "  daemon [--recover]   Run Titan supervisor daemon\n"
                         "  --version            Print Echelon standalone build identity\n");
    write_all_fd(STDOUT_FILENO, buf, pos);
}

int main(int argc, char **argv) {
    const char *prog = (argc > 0 && argv[0]) ? echelon_basename(argv[0]) : "echelon";

    /* PID 1 always boots straight into Solarus Metal Floor */
    if (getpid() == 1) {
        return omni_solaris_main(argc, argv);
    }

    /* Multi-call symlink routing */
    if (strcmp(prog, "init") == 0 ||
        strcmp(prog, "INIT") == 0 ||
        strcmp(prog, "linuxrc") == 0 ||
        strcmp(prog, "halt") == 0 ||
        strcmp(prog, "poweroff") == 0 ||
        strcmp(prog, "reboot") == 0) {
        return omni_solaris_main(argc, argv);
    }

    if (strcmp(prog, "echelond") == 0 || strcmp(prog, "omnid") == 0) {
        return dispatch_standalone_daemon(argc, argv, 1);
    }

    if (strcmp(prog, "echctl") == 0 || strcmp(prog, "service") == 0) {
        return omni_titan_main(argc, argv);
    }

    if (strcmp(prog, "mount") == 0 || strcmp(prog, "umount") == 0) {
        return omni_orbit_main(argc, argv);
    }

    /* Direct `echelon ...` invocation */
    if (argc < 2 ||
        strcmp(argv[1], "-h") == 0 ||
        strcmp(argv[1], "--help") == 0 ||
        strcmp(argv[1], "help") == 0) {
        print_echelon_help();
        return 0;
    }

    if (strcmp(argv[1], "-V") == 0 ||
        strcmp(argv[1], "--version") == 0 ||
        strcmp(argv[1], "version") == 0) {
        print_echelon_version();
        return 0;
    }

    if (strcmp(argv[1], "daemon") == 0 || strcmp(argv[1], "echelond") == 0) {
        return dispatch_standalone_daemon(argc, argv, 2);
    }

    if (strcmp(argv[1], "init") == 0 ||
        strcmp(argv[1], "halt") == 0 ||
        strcmp(argv[1], "poweroff") == 0 ||
        strcmp(argv[1], "reboot") == 0) {
        return omni_solaris_main(argc - 1, argv + 1);
    }

    return omni_titan_main(argc, argv);
}
