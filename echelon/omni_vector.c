/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 1: POSIX Process Control & Signaling (Pure C89 / ISO C90)
 *
 * - Filename:    omni_vector.c
 * - Layer Tier:  Tier 1 (Kernel & Metal Floor)
 * - Language:    ANSI C89 (Zero External Dependencies)
 * - Description: Implements full POSIX 'kill' (-l, -L, -s SIG, -SIG, -NUM,
 *                multi-PID / process group signaling) and 'nice' (-n, -ADJ,
 *                --adjustment=, getpriority/setpriority/execvp).
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/resource.h>

typedef struct {
    int         num;
    const char *name;
} vector_sig_entry_t;

static const vector_sig_entry_t g_signals[] = {
    { SIGHUP,    "HUP"    },
    { SIGINT,    "INT"    },
    { SIGQUIT,   "QUIT"   },
    { SIGILL,    "ILL"    },
    { SIGTRAP,   "TRAP"   },
    { SIGABRT,   "ABRT"   },
    { SIGBUS,    "BUS"    },
    { SIGFPE,    "FPE"    },
    { SIGKILL,   "KILL"   },
    { SIGUSR1,   "USR1"   },
    { SIGSEGV,   "SEGV"   },
    { SIGUSR2,   "USR2"   },
    { SIGPIPE,   "PIPE"   },
    { SIGALRM,   "ALRM"   },
    { SIGTERM,   "TERM"   },
#ifdef SIGSTKFLT
    { SIGSTKFLT, "STKFLT" },
#endif
    { SIGCHLD,   "CHLD"   },
    { SIGCONT,   "CONT"   },
    { SIGSTOP,   "STOP"   },
    { SIGTSTP,   "TSTP"   },
    { SIGTTIN,   "TTIN"   },
    { SIGTTOU,   "TTOU"   },
    { SIGURG,    "URG"    },
    { SIGXCPU,   "XCPU"   },
    { SIGXFSZ,   "XFSZ"   },
    { SIGVTALRM, "VTALRM" },
    { SIGPROF,   "PROF"   },
    { SIGWINCH,  "WINCH"  },
    { SIGIO,     "IO"     },
#ifdef SIGPWR
    { SIGPWR,    "PWR"    },
#endif
    { SIGSYS,    "SYS"    }
};

static const size_t g_signal_count = sizeof(g_signals) / sizeof(g_signals[0]);

static const char *vector_basename(const char *path) {
    const char *slash;
    if (!path) {
        return "";
    }
    slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static int vector_ascii_ieq(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int vector_parse_long(const char *s, long *out) {
    char *end = NULL;
    long v;

    if (!s || *s == '\0') {
        return -1;
    }
    errno = 0;
    v = strtol(s, &end, 10);
    if (errno != 0 || !end || *end != '\0') {
        return -1;
    }
    *out = v;
    return 0;
}

static int vector_parse_signal(const char *spec, int *out_sig) {
    long num = 0;
    size_t i;

    if (!spec || spec[0] == '\0') {
        return -1;
    }
    if (isdigit((unsigned char)spec[0])) {
        if (vector_parse_long(spec, &num) == 0 && num >= 0 && num <= 64) {
            *out_sig = (int)num;
            return 0;
        }
        return -1;
    }
    if ((spec[0] == 'S' || spec[0] == 's') &&
        (spec[1] == 'I' || spec[1] == 'i') &&
        (spec[2] == 'G' || spec[2] == 'g')) {
        spec += 3;
    }
    if (vector_ascii_ieq(spec, "EXIT")) {
        *out_sig = 0;
        return 0;
    }
    if (vector_ascii_ieq(spec, "IOT")) {
        *out_sig = SIGABRT;
        return 0;
    }
    if (vector_ascii_ieq(spec, "CLD")) {
        *out_sig = SIGCHLD;
        return 0;
    }
    if (vector_ascii_ieq(spec, "POLL")) {
        *out_sig = SIGIO;
        return 0;
    }
    for (i = 0; i < g_signal_count; i++) {
        if (vector_ascii_ieq(spec, g_signals[i].name)) {
            *out_sig = g_signals[i].num;
            return 0;
        }
    }
    return -1;
}

static const char *vector_sig_name(int sig) {
    size_t i;
    if (sig == 0) {
        return "EXIT";
    }
    for (i = 0; i < g_signal_count; i++) {
        if (g_signals[i].num == sig) {
            return g_signals[i].name;
        }
    }
    return NULL;
}

static int applet_kill(int argc, char **argv) {
    int sig = SIGTERM;
    int i = 1;
    int rc = 0;

    if (argc < 2) {
        fprintf(stderr, "Usage: kill [-s sigspec | -signum | -sigspec] pid...\n");
        fprintf(stderr, "       kill -l [exitstatus | sigspec]\n");
        return 1;
    }

    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        printf("Usage: kill [-s sigspec | -signum | -sigspec] pid...\n");
        printf("       kill -l [exitstatus | sigspec]\n");
        return 0;
    }

    if (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "-L") == 0 ||
        strcmp(argv[1], "--list") == 0 || strcmp(argv[1], "--table") == 0) {
        if (argc == 2) {
            size_t k;
            for (k = 0; k < g_signal_count; k++) {
                printf("%2d) SIG%-7s", g_signals[k].num, g_signals[k].name);
                if ((k + 1U) % 5U == 0U || k + 1U == g_signal_count) {
                    printf("\n");
                }
            }
            return 0;
        }
        for (i = 2; i < argc; i++) {
            long val = 0;
            if (vector_parse_long(argv[i], &val) == 0) {
                int s = (val > 128) ? (int)(val - 128) : (int)val;
                const char *nm = vector_sig_name(s);
                if (!nm) {
                    fprintf(stderr, "omnivault kill: unknown signal: %s\n", argv[i]);
                    return 1;
                }
                printf("%s\n", nm);
            } else {
                int s = 0;
                if (vector_parse_signal(argv[i], &s) != 0) {
                    fprintf(stderr, "omnivault kill: unknown signal: %s\n", argv[i]);
                    return 1;
                }
                printf("%d\n", s);
            }
        }
        return 0;
    }

    if (strcmp(argv[i], "--") == 0) {
        i++;
    } else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--signal") == 0) {
        if (i + 1 >= argc || vector_parse_signal(argv[i + 1], &sig) != 0) {
            fprintf(stderr, "omnivault kill: invalid signal specification\n");
            return 1;
        }
        i += 2;
        if (i < argc && strcmp(argv[i], "--") == 0) {
            i++;
        }
    } else if (strncmp(argv[i], "--signal=", 9) == 0) {
        if (vector_parse_signal(argv[i] + 9, &sig) != 0) {
            fprintf(stderr, "omnivault kill: invalid signal: %s\n", argv[i] + 9);
            return 1;
        }
        i++;
        if (i < argc && strcmp(argv[i], "--") == 0) {
            i++;
        }
    } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
        if (vector_parse_signal(argv[i] + 1, &sig) != 0) {
            fprintf(stderr, "omnivault kill: invalid signal: %s\n", argv[i] + 1);
            return 1;
        }
        i++;
        if (i < argc && strcmp(argv[i], "--") == 0) {
            i++;
        }
    }

    if (i >= argc) {
        fprintf(stderr, "omnivault kill: missing pid operand\n");
        return 1;
    }

    for (; i < argc; i++) {
        long pid_val = 0;
        if (vector_parse_long(argv[i], &pid_val) != 0) {
            fprintf(stderr, "omnivault kill: invalid pid: '%s'\n", argv[i]);
            rc = 1;
            continue;
        }
        if (kill((pid_t)pid_val, sig) != 0) {
            fprintf(stderr, "omnivault kill: (%ld) - %s\n", pid_val, strerror(errno));
            rc = 1;
        }
    }
    return rc;
}

static int applet_nice(int argc, char **argv) {
    int adj = 10;
    int i = 1;
    int cur_prio;
    int target_prio;

    if (argc <= 1) {
        errno = 0;
        cur_prio = getpriority(PRIO_PROCESS, 0);
        if (cur_prio == -1 && errno != 0) {
            fprintf(stderr, "omnivault nice: getpriority failed: %s\n", strerror(errno));
            return 1;
        }
        printf("%d\n", cur_prio);
        return 0;
    }

    while (i < argc) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: nice [-n adjustment] [command [arg...]]\n");
            return 0;
        }
        if (strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "--adjustment") == 0) {
            long val = 0;
            if (i + 1 >= argc || vector_parse_long(argv[i + 1], &val) != 0) {
                fprintf(stderr, "omnivault nice: invalid adjustment\n");
                return 125;
            }
            adj = (int)val;
            i += 2;
            continue;
        }
        if (strncmp(argv[i], "-n", 2) == 0 && argv[i][2] != '\0') {
            long val = 0;
            if (vector_parse_long(argv[i] + 2, &val) != 0) {
                fprintf(stderr, "omnivault nice: invalid adjustment: %s\n", argv[i] + 2);
                return 125;
            }
            adj = (int)val;
            i++;
            continue;
        }
        if (strncmp(argv[i], "--adjustment=", 13) == 0) {
            long val = 0;
            if (vector_parse_long(argv[i] + 13, &val) != 0) {
                fprintf(stderr, "omnivault nice: invalid adjustment: %s\n", argv[i] + 13);
                return 125;
            }
            adj = (int)val;
            i++;
            continue;
        }
        if (argv[i][0] == '-' && (isdigit((unsigned char)argv[i][1]) ||
                                  argv[i][1] == '-' || argv[i][1] == '+')) {
            long val = 0;
            if (vector_parse_long(argv[i] + 1, &val) != 0) {
                fprintf(stderr, "omnivault nice: invalid adjustment: %s\n", argv[i]);
                return 125;
            }
            adj = (int)val;
            i++;
            continue;
        }
        break;
    }

    if (i >= argc) {
        errno = 0;
        cur_prio = getpriority(PRIO_PROCESS, 0);
        if (cur_prio == -1 && errno != 0) {
            fprintf(stderr, "omnivault nice: getpriority failed: %s\n", strerror(errno));
            return 125;
        }
        printf("%d\n", cur_prio);
        return 0;
    }

    errno = 0;
    cur_prio = getpriority(PRIO_PROCESS, 0);
    if (cur_prio == -1 && errno != 0) {
        cur_prio = 0;
    }
    target_prio = cur_prio + adj;
    if (target_prio < -20) target_prio = -20;
    if (target_prio > 19)  target_prio = 19;

    if (setpriority(PRIO_PROCESS, 0, target_prio) != 0) {
        fprintf(stderr, "omnivault nice: cannot set niceness: %s\n", strerror(errno));
        /* Per POSIX nice, warn on permission failure and still execute command */
    }

    execvp(argv[i], &argv[i]);
    fprintf(stderr, "omnivault nice: '%s': %s\n", argv[i], strerror(errno));
    return (errno == ENOENT) ? 127 : 126;
}

int omni_vector_main(int argc, char **argv) {
    const char *prog;

    if (argc < 1) {
        return 1;
    }
    prog = vector_basename(argv[0]);
    if (strcmp(prog, "nice") == 0) {
        return applet_nice(argc, argv);
    }
    if (strcmp(prog, "kill") == 0) {
        return applet_kill(argc, argv);
    }
    if (argc > 1) {
        if (strcmp(argv[1], "nice") == 0) {
            return applet_nice(argc - 1, argv + 1);
        }
        if (strcmp(argv[1], "kill") == 0) {
            return applet_kill(argc - 1, argv + 1);
        }
    }
    return applet_kill(argc, argv);
}
