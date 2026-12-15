/*******************************************************************************
 * Omnivault / Echelon (/INIT)
 * Tier 1: PID 1 Hierarchical Finite State Machine (HFSM), Device Lifecycle
 *         & OMNI-SPEECH Bus Bridge (signalfd + epoll + omni_spawn)
 *
 * - Filename:    omni_solaris.c
 * - Layer Tier:  Tier 1 (Kernel & Metal Floor)
 * - Language:    ANSI C89 (Zero Heap Allocation / malloc-free / zero stdio)
 * - Description: Explicit HFSM (SUPER_ACTIVE_CYCLE / SUPER_FALLBACK_LADDER /
 *                SUPER_SHUTDOWN) driven by omni_event_loop (signalfd + epoll),
 *                omni_spawn child hygiene, idempotent st_dev VFS mounting,
 *                non-blocking S1 quarantine backoff, S2 getty flap breaker,
 *                SA_ONSTACK synchronous fault trap, zero-heap SYS_getdents64
 *                coldplug, netlink hotplug, 16-byte CRC32 heartbeat,
 *                OMNI-SPEECH bridge routing, and omniash Stage 3 handoff.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

/* ============================================================================
 * [SECTION 1: TOP-OF-FILE ARCHITECTURAL GUARDRAILS — WHAT NOT TO DO IN PID 1]
 * ============================================================================
 *
 * WARNING TO FUTURE DEVELOPERS & CONTRIBUTORS:
 *   This file runs as Linux PID 1 (Solarus — the Tier 1 Metal Floor of Echelon).
 *   If PID 1 deadlocks, segfaults, leaks descriptors, or exits unexpectedly,
 *   the kernel panics or leaves the machine unbootable without external rescue.
 *
 *   Solarus is NOT a service manager, NOT a package updater, and NOT a general
 *   utility playground. Those belong in Upper Echelon (`omni_titan.cc`),
 *   user-space applets, or external package managers (`runepkg`).
 *
 *   STRICT ENGINEERING RULES (NON-NEGOTIABLE):
 *
 *   1. ZERO DYNAMIC HEAP ALLOCATION:
 *      - NEVER call `malloc()`, `calloc()`, `realloc()`, `free()`, `strdup()`,
 *        or any API that allocates on the heap.
 *      - All state, ring buffers, and IPC frames live in static BSS/stack
 *        storage with fixed compile-time bounds.
 *
 *   2. ZERO BUFFERED `stdio` (`FILE *`):
 *      - NEVER include `<stdio.h>` or call `printf()`, `fprintf()`, `fopen()`,
 *        or `fgets()` inside PID 1. `stdio` implicitly allocates heap buffers
 *        and holds internal locks that can deadlock across signals/forks.
 *      - Use raw POSIX `write()` / `read()` with fixed stack/BSS buffers only.
 *
 *   3. STRICT ANSI C89 COMPLIANCE:
 *      - Write pure ISO C89 (`-std=c89 -pedantic`). No C99/C11 VLAs, no mixed
 *        declarations and code, no C++ comments, and no compiler-only
 *        extensions unless guarded behind portable macros.
 *
 *   4. NEVER BLOCK THE `signalfd` + `epoll` EVENT PUMP:
 *      - NEVER perform blocking network I/O, synchronous DNS lookups, slow
 *        disk scans, or unbounded `waitpid()` calls in PID 1.
 *      - Always drain `SIGCHLD` storms via non-blocking `waitpid(-1, &st, WNOHANG)`
 *        loops so reparented orphans never accumulate as zombies.
 *
 *   5. NEVER PUT UPDATES, PACKAGE MANAGERS, OR HEAVY PARSERS IN PID 1:
 *      - Package downloads, archive extraction, TLS, and OS updates must NEVER
 *        be woven into `/INIT`. A failed write or hung network call in PID 1
 *        bricks boot and destroys fault isolation.
 *
 *   6. NEVER BYPASS THE HFSM OR ADD SCATTERED BOOLEAN FLAGS:
 *      - All lifecycle transitions flow through the Hierarchical Finite State
 *        Machine (`SUPER_ACTIVE_CYCLE`, `SUPER_FALLBACK_LADDER`,
 *        `SUPER_SHUTDOWN`) with explicit `EV_ENTER` / `EV_EXIT` hooks and
 *        parent event bubbling.
 *
 *   7. ENFORCE FD, MOUNT & SIGNAL HYGIENE:
 *      - Never stack VFS mounts (`devpts`, `proc`, `sysfs`, `tmpfs`); always
 *        verify `st_dev` against parent and never mutate host `/` mounts when
 *        running outside PID 1.
 *      - Never block synchronous fault signals (`SIGSEGV`, `SIGILL`, `SIGFPE`,
 *        `SIGBUS`) in `signalfd`; trap them via `SA_ONSTACK` `sigaction()`.
 *
 *   8. NEVER SILENTLY SWALLOW RECOVERY ESCALATIONS:
 *      - Transient faults recycle through `SUB_S0_NOMINAL` <->
 *        `SUB_S1_SOFT_QUARANTINE` with non-blocking cooldown backoff.
 *      - 5 Titan faults within `30000ms` trip the circuit breaker into
 *        `SUPER_FALLBACK_LADDER` (`S2` getty with flap breaker -> `S3`
 *        `omniash` rescue trap -> `S4` `MS_REMOUNT | MS_RDONLY` survival halt).
 * ============================================================================ */
/* stamp proof of gemini neon 4 patch for continuous mounting of embedded device mount points, ready for removal once proven */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <setjmp.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "omni_speech.h"
#include "omni_hfsm_bridge.h"
#include "omni_spawn.h"
#include "omni_event_loop.h"

/* C89 -> C++20 FFI entry point (defined in omni_titan.cc) */
extern int omni_titan_daemon(int ipc_fd, int recover_mode);

/* Timing & circuit-breaker constants (milliseconds) */
#define ECHELON_HB_MAGIC         0x45434842u /* "ECHB" */
#define T_BOOT_TIMEOUT_MS        5000L
#define T_DEADLOCK_MS            3000L
#define T_STABILITY_DECAY_MS     60000L
#define T_CRASH_WINDOW_MS        30000L
#define T_S1_BACKOFF_BASE_MS     1000L
#define T_S1_BACKOFF_MAX_MS      4000L
#define T_S2_FLAP_WINDOW_MS      15000L
#define T_SHUTDOWN_GRACE_MS      1500L
#define MAX_CRASH_HISTORY        5
#define MAX_GETTY_FLAPS          5
#define POLL_TICK_MS             1000
#define RESCUE_FD_SWEEP_MAX      64

/* Linux VFS magic numbers for statfs(2) verification */
#define VFS_PROC_MAGIC           0x9fa0L
#define VFS_SYSFS_MAGIC          0x62656572L
#define VFS_TMPFS_MAGIC          0x01021994L
#define VFS_RAMFS_MAGIC          0x858458f6L
#define VFS_DEVPTS_MAGIC         0x1cd1L

/* Coldplug traversal bounds */
#define COLDPLUG_MAX_DEPTH       16
#define COLDPLUG_BUF_SIZE        2048
#define COLDPLUG_PATH_MAX        4096
#define NL_RCVBUF_CEILING        262144
#define DT_DIR_LINUX             4
#define DIRENT64_NAME_OFFSET     19

/* Stage 3 omniash exit-code handoff protocol */
#define RESCUE_EXIT_RETRY_S1     0
#define RESCUE_EXIT_COLDPLUG     10
#define RESCUE_EXIT_STAY_S2      20
#define RESCUE_EXIT_REBOOT       30
#define RESCUE_EXIT_MISSING      127

/* epoll watch tags */
#define WATCH_TAG_TITAN_IPC      1u
#define WATCH_TAG_NETLINK        2u
#define WATCH_TAG_SPEECH_BUS     3u

struct coldplug_frame {
    int           fd;
    size_t        path_len;
    int           buf_pos;
    int           buf_len;
    unsigned char buf[COLDPLUG_BUF_SIZE];
};

/* Fixed 16-byte C89/C++20 FFI heartbeat frame */
struct echelon_heartbeat {
    unsigned int magic;
    unsigned int seq;
    unsigned int flags;
    unsigned int crc32;
};

typedef char echelon_hb_size_check[(sizeof(struct echelon_heartbeat) == 16) ? 1 : -1];

/* -------------------------------------------------------------------------- */
/* HFSM State & Event Definitions                                             */
/* -------------------------------------------------------------------------- */

enum hfsm_super {
    SUPER_NONE            = 0,
    SUPER_ACTIVE_CYCLE    = 1, /* Continuous 2-stage engine (S0 <-> S1) */
    SUPER_FALLBACK_LADDER = 2, /* Outer 4-stage safety net (S2 -> S3 -> S4) */
    SUPER_SHUTDOWN        = 3  /* Clean poweroff / reboot */
};

enum hfsm_sub {
    SUB_NONE                = 0,
    SUB_S0_NOMINAL          = 1,
    SUB_S1_SOFT_QUARANTINE  = 2,
    SUB_S2_DEGRADED_FLOOR   = 3,
    SUB_S3_RESCUE_TRAP      = 4,
    SUB_S4_SURVIVAL_HALT    = 5
};

enum hfsm_event {
    EV_ENTER       = 0,
    EV_EXIT        = 1,
    EV_TICK        = 2,
    EV_HB_VALID    = 3,
    EV_TITAN_FAULT = 4,
    EV_GETTY_EXIT  = 5,
    EV_RESCUE_EXIT = 6,
    EV_FATAL_SIG   = 7,
    EV_SHUTDOWN    = 8
};

struct solaris_hfsm {
    enum hfsm_super super;
    enum hfsm_sub   sub;
    int             is_pid1;
    long            now_ms;
    long            last_hb_ms;
    long            state_enter_ms;
    int             respawn_pending;
    long            respawn_at_ms;
    int             hb_boot_acked;
    unsigned int    last_seq;
    long            s2_window_start_ms;
    int             s2_flap_count;
    const char     *fault_reason;
    int             fault_errno;
    int             shutdown_mode; /* 1 = poweroff, 2 = reboot */
    int             epoll_fd;
    int             sig_fd;
};

/* Static BSS state & buffers (Zero Heap Invariant [INV-02]) */
static struct solaris_hfsm   g_sm;
static unsigned char         g_alt_stack[16384];
static struct coldplug_frame g_cp_stack[COLDPLUG_MAX_DEPTH];
static char                  g_cp_path[COLDPLUG_PATH_MAX];
static char                  g_nl_buf[4096];
static char                  g_env_reason[128];
static char                  g_env_errno[64];
static omni_ctx_t            g_speech_ctx;

/* Synchronous fatal-fault recovery trap state (SA_ONSTACK) */
static sigjmp_buf             g_fatal_jmp;
static volatile sig_atomic_t  g_fatal_jmp_armed   = 0;
static volatile sig_atomic_t  g_fatal_signo       = 0;
static volatile sig_atomic_t  g_fatal_fault_count = 0;

/* Supervised process & kernel interface tracking */
static pid_t g_titan_pid   = -1;
static int   g_titan_ipc   = -1;
static pid_t g_getty_pid   = -1;
static pid_t g_rescue_pid  = -1;
static int   g_watchdog_fd = -1;
static int   g_netlink_fd  = -1;
static int   g_vfs_logged  = 0;

/* Monotonic crash ring buffer for 5-in-30s circuit breaker */
static long g_crash_ring[MAX_CRASH_HISTORY];
static int  g_crash_count = 0;
static int  g_crash_head  = 0;

/* Forward declarations for HFSM core */
static void hfsm_transition(struct solaris_hfsm *sm,
                            enum hfsm_super new_super,
                            enum hfsm_sub new_sub);
static void hfsm_dispatch(struct solaris_hfsm *sm, enum hfsm_event ev, int arg);
static void sync_bus_watch(struct solaris_hfsm *sm);

/* -------------------------------------------------------------------------- */
/* Zero-heap I/O, formatting, time, sleep, and CRC32 helpers                  */
/* -------------------------------------------------------------------------- */

static void write_str(int fd, const char *s) {
    size_t len;
    ssize_t unused;

    if (s == NULL) {
        return;
    }
    len = strlen(s);
    unused = write(fd, s, len);
    (void)unused;
}

static size_t bounded_strlen(const char *s, size_t max_len) {
    size_t n;
    n = 0u;
    while (n < max_len && s[n] != '\0') {
        n++;
    }
    return n;
}

static size_t int_to_str(int val, char *out, size_t out_size) {
    char tmp[16];
    int i;
    int neg;
    unsigned int uval;
    size_t len;

    if (out_size < 2u) {
        return 0u;
    }
    i = 15;
    tmp[i] = '\0';
    neg = 0;
    if (val < 0) {
        neg = 1;
        uval = (unsigned int)(-(val + 1)) + 1u;
    } else {
        uval = (unsigned int)val;
    }

    if (uval == 0u) {
        tmp[--i] = '0';
    } else {
        while (uval > 0u && i > 1) {
            tmp[--i] = (char)('0' + (uval % 10u));
            uval /= 10u;
        }
    }
    if (neg && i > 0) {
        tmp[--i] = '-';
    }

    len = strlen(&tmp[i]);
    if (len >= out_size) {
        len = out_size - 1u;
    }
    memcpy(out, &tmp[i], len);
    out[len] = '\0';
    return len;
}

static void write_int(int fd, int val) {
    char buf[16];
    int_to_str(val, buf, sizeof(buf));
    write_str(fd, buf);
}

static long monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0L;
    }
    return (long)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

static void sleep_ms_brief(long ms) {
    struct timespec req;
    if (ms <= 0L) {
        return;
    }
    req.tv_sec  = (time_t)(ms / 1000L);
    req.tv_nsec = (long)((ms % 1000L) * 1000000L);
    (void)nanosleep(&req, NULL);
}

static unsigned int crc32_compute(const unsigned char *data, size_t len) {
    unsigned int crc;
    size_t i;
    int b;

    crc = 0xFFFFFFFFu;
    for (i = 0u; i < len; i++) {
        crc ^= (unsigned int)data[i];
        for (b = 0; b < 8; b++) {
            if ((crc & 1u) != 0u) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

static void pet_watchdog(void) {
    char keepalive;
    ssize_t unused;

    if (g_watchdog_fd >= 0) {
        keepalive = '1';
        unused = write(g_watchdog_fd, &keepalive, 1u);
        (void)unused;
    }
}

static void open_watchdog(void) {
    if (g_watchdog_fd < 0) {
        g_watchdog_fd = open("/dev/watchdog", O_WRONLY | O_CLOEXEC);
    }
}

static void disarm_and_close_watchdog(void) {
    char magic_close;
    ssize_t unused;

    if (g_watchdog_fd >= 0) {
        magic_close = 'V';
        unused = write(g_watchdog_fd, &magic_close, 1u);
        (void)unused;
        close(g_watchdog_fd);
        g_watchdog_fd = -1;
    }
}

/* -------------------------------------------------------------------------- */
/* Synchronous Hardware Fault Handler (SA_ONSTACK — Never Blocked in signalfd)*/
/* -------------------------------------------------------------------------- */

static void solaris_fatal_sig_handler(int signo) {
    static const char msg_trap[] =
        "\n[Echelon /INIT] FATAL synchronous signal trapped on altstack! Escalating...\n";
    static const char msg_double[] =
        "\n[Echelon /INIT] DOUBLE FAULT in PID 1! Remounting / read-only and halting.\n";
    ssize_t unused;

    g_fatal_signo = (sig_atomic_t)signo;
    g_fatal_fault_count++;

    if (g_fatal_jmp_armed && g_fatal_fault_count <= 2) {
        unused = write(2, msg_trap, sizeof(msg_trap) - 1u);
        (void)unused;
        siglongjmp(g_fatal_jmp, 1);
    }

    unused = write(2, msg_double, sizeof(msg_double) - 1u);
    (void)unused;
    if (g_sm.is_pid1) {
        sync();
        mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL);
        for (;;) {
            pause();
        }
    }
    _exit(128 + (signo & 0x7f));
}

static void install_sync_fault_handlers(void) {
    struct sigaction sa;
    const int sync_sigs[4] = { SIGSEGV, SIGILL, SIGFPE, SIGBUS };
    size_t i;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = solaris_fatal_sig_handler;
    sa.sa_flags   = SA_ONSTACK | SA_NODEFER;
    sigemptyset(&sa.sa_mask);

    for (i = 0u; i < (sizeof(sync_sigs) / sizeof(sync_sigs[0])); i++) {
        sigaction(sync_sigs[i], &sa, NULL);
    }
}

/* -------------------------------------------------------------------------- */
/* Phase II: Idempotent VFS Priming & Verification (st_dev + statfs)          */
/* -------------------------------------------------------------------------- */

static void write_solaris_banner(void) {
    const char *c_hi  = "\033[1;36m";
    const char *c_dim = "\033[0;36m";
    const char *c_rst = "\033[0m";

    write_str(1, "  ");
    write_str(1, c_hi);
    write_str(1, "┌─────┐");
    write_str(1, c_rst);
    write_str(1, "   omnivault v1.0.0-NOS /INIT\n");

    write_str(1, " ");
    write_str(1, c_hi);
    write_str(1, "/");
    write_str(1, c_dim);
    write_str(1, "│");
    write_str(1, c_hi);
    write_str(1, "    /│");
    write_str(1, c_rst);
    write_str(1, "   Solarus (C89 PID 1) + Titan (C++20)\n");

    write_str(1, c_hi);
    write_str(1, "┌─────┐ │");
    write_str(1, c_rst);
    write_str(1, "   OMNI-SPEECH (AF_UNIX) // GPLv3\n");

    write_str(1, c_hi);
    write_str(1, "│     │/");
    write_str(1, c_rst);
    write_str(1, "    Clang/GCC LTO // Self-Healing HFSM\n");

    write_str(1, c_hi);
    write_str(1, "└─────┘");
    write_str(1, c_rst);
    write_str(1, "\n");
}

static void log_mount_progress(const char *target, int status) {
    const char *c_arrow = "\033[1;36m-->\033[0m";
    const char *c_bold  = "\033[1m";
    const char *c_rst   = "\033[0m";
    size_t len;
    size_t target_col;
    size_t i;

    target_col = 38u;

    write_str(1, "  ");
    write_str(1, c_arrow);
    write_str(1, " Mounting ");
    write_str(1, c_bold);
    write_str(1, target != NULL ? target : "");
    write_str(1, c_rst);
    write_str(1, " ");

    len = 15u + (target != NULL ? strlen(target) : 0u);
    if (len < target_col) {
        for (i = 0u; i < (target_col - len); i++) {
            write_str(1, ".");
        }
    }
    write_str(1, " ");

    if (status == 0) {
        write_str(1, "\033[1;32m[  OK  ]\033[0m\n");
    } else if (status == 1) {
        write_str(1, "\033[1;34m[MOUNTED]\033[0m\n");
    } else if (status == 2) {
        write_str(1, "\033[1;33m[SKIPPED]\033[0m\n");
    } else {
        write_str(1, "\033[1;31m[FAILED ]\033[0m\n");
    }
}

/* Zero-heap mountpoint check: compares st_dev of target against parent.
 * Prevents stacking newinstance devpts AND prevents false positives when /
 * itself is a tmpfs initramfs. */
static int solaris_is_mounted(const char *target, const char *parent) {
    struct stat st_tgt;
    struct stat st_par;

    if (stat(target, &st_tgt) != 0) {
        return 0;
    }
    if (stat(parent, &st_par) != 0) {
        return 0;
    }
    return (st_tgt.st_dev != st_par.st_dev) ? 1 : 0;
}

static int mount_if_needed(const char *src, const char *target,
                           const char *parent, const char *fstype,
                           unsigned long flags, const char *data,
                           long expected_magic, int is_pid1) {
    struct statfs sfs;
    int already_mounted;
    int status;
    int res;

    status = 0;
    res = 0;
    already_mounted = solaris_is_mounted(target, parent);

    if (already_mounted) {
        if (expected_magic == 0L) {
            status = 1;
        } else if (statfs(target, &sfs) == 0) {
            long ftype;
            ftype = (long)sfs.f_type;
            if (ftype == expected_magic ||
                (expected_magic == VFS_TMPFS_MAGIC && ftype == VFS_RAMFS_MAGIC)) {
                status = 1;
            }
        }
    }

    if (status == 0) {
        if (!is_pid1) {
            /* Never mutate live host mounts in non-PID 1 test mode */
            status = 2;
            res = 0;
        } else if (mount(src, target, fstype, flags, data) < 0) {
            if (errno == EBUSY) {
                status = 1;
                res = 0;
            } else {
                status = -1;
                res = -1;
                write_str(2, "[Echelon /INIT] Warning: mount failed for ");
                write_str(2, target);
                write_str(2, " (errno=");
                write_int(2, errno);
                write_str(2, ")\n");
            }
        } else {
            status = 0;
            res = 0;
        }
    }

    if (!g_vfs_logged) {
        log_mount_progress(target, status);
    }
    return res;
}

static int verify_and_mount_vfs(int is_pid1) {
    int failures;
    failures = 0;

    if (mount_if_needed("proc", "/proc", "/", "proc",
                        MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL,
                        VFS_PROC_MAGIC, is_pid1) < 0 && is_pid1) {
        failures++;
    }
    if (mount_if_needed("sysfs", "/sys", "/", "sysfs",
                        MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL,
                        VFS_SYSFS_MAGIC, is_pid1) < 0 && is_pid1) {
        failures++;
    }
    if (mount_if_needed("devtmpfs", "/dev", "/", "devtmpfs",
                        MS_NOSUID, "mode=0755",
                        VFS_TMPFS_MAGIC, is_pid1) < 0 && is_pid1) {
        failures++;
    }

    if (is_pid1) {
        mkdir("/dev/pts", 0755);
        mkdir("/dev/shm", 01777);
    }

    mount_if_needed("devpts", "/dev/pts", "/dev", "devpts",
                    MS_NOSUID | MS_NOEXEC, "gid=5,mode=0620",
                    VFS_DEVPTS_MAGIC, is_pid1);
    mount_if_needed("tmpfs", "/dev/shm", "/dev", "tmpfs",
                    MS_NOSUID | MS_NODEV, NULL,
                    VFS_TMPFS_MAGIC, is_pid1);

    if (mount_if_needed("tmpfs", "/run", "/", "tmpfs",
                        MS_NOSUID | MS_NODEV, "mode=0755",
                        VFS_TMPFS_MAGIC, is_pid1) < 0 && is_pid1) {
        failures++;
    }

    if (is_pid1) {
        if (!g_vfs_logged) {
            if (mkdir("/run/echelon", 0755) == 0) {
                log_mount_progress("/run/echelon", 0);
            } else if (errno == EEXIST) {
                log_mount_progress("/run/echelon", 1);
            } else {
                log_mount_progress("/run/echelon", -1);
            }
            g_vfs_logged = 1;
        } else {
            mkdir("/run/echelon", 0755);
        }
    } else if (!g_vfs_logged) {
        log_mount_progress("/run/echelon", 2);
        g_vfs_logged = 1;
    }

    return (failures == 0) ? 0 : -1;
}

static void repair_core_device_nodes(int is_pid1) {
    if (!is_pid1) {
        return;
    }
    chmod("/dev/null", 0666);
    chmod("/dev/zero", 0666);
    chmod("/dev/console", 0600);
    if (symlink("/proc/self/fd", "/dev/fd") < 0 && errno != EEXIST) {
        /* Non-fatal if /dev is read-only or symlink already present */
    }
}

/* -------------------------------------------------------------------------- */
/* Phase III: Zero-Heap Coldplug & NETLINK_KOBJECT_UEVENT Lifecycle           */
/* -------------------------------------------------------------------------- */

static void open_netlink_uevent(void) {
    struct sockaddr_nl nla;
    int rcvbuf;
    int flags;

    if (g_netlink_fd >= 0) {
        return;
    }

    g_netlink_fd = socket(PF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (g_netlink_fd < 0) {
        return;
    }

    rcvbuf = NL_RCVBUF_CEILING;
    setsockopt(g_netlink_fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    flags = fcntl(g_netlink_fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(g_netlink_fd, F_SETFL, flags | O_NONBLOCK);
    }

    memset(&nla, 0, sizeof(nla));
    nla.nl_family = AF_NETLINK;
    nla.nl_pid    = (unsigned int)getpid();
    nla.nl_groups = 1u;

    if (bind(g_netlink_fd, (struct sockaddr *)&nla, sizeof(nla)) < 0) {
        close(g_netlink_fd);
        g_netlink_fd = -1;
    }
}

static void drain_netlink_uevents(void) {
    ssize_t n;

    if (g_netlink_fd < 0) {
        return;
    }

    for (;;) {
        n = recv(g_netlink_fd, g_nl_buf, sizeof(g_nl_buf) - 1u, MSG_DONTWAIT);
        if (n <= 0) {
            break;
        }
        g_nl_buf[n] = '\0';
    }
}

static void trigger_uevent_file(const char *path) {
    int fd;
    ssize_t unused;

    fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        unused = write(fd, "add\n", 4u);
        (void)unused;
        close(fd);
    }
}

static void coldplug_enumerate_devices(int is_pid1) {
    int depth;
    int root_fd;

    if (!is_pid1) {
        return;
    }

    root_fd = open("/sys/devices", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (root_fd < 0) {
        return;
    }

    strcpy(g_cp_path, "/sys/devices");
    depth = 0;
    g_cp_stack[0].fd       = root_fd;
    g_cp_stack[0].path_len = strlen(g_cp_path);
    g_cp_stack[0].buf_pos  = 0;
    g_cp_stack[0].buf_len  = 0;

    while (depth >= 0) {
        struct coldplug_frame *fr;
        unsigned short reclen;
        unsigned char d_type;
        const char *name;
        size_t max_name;
        size_t name_len;
        size_t new_len;

        fr = &g_cp_stack[depth];

        if (fr->buf_pos >= fr->buf_len) {
            long nread;
            nread = syscall(SYS_getdents64, fr->fd, fr->buf, sizeof(fr->buf));
            if (nread <= 0L) {
                close(fr->fd);
                depth--;
                if (depth >= 0) {
                    g_cp_path[g_cp_stack[depth].path_len] = '\0';
                }
                continue;
            }
            fr->buf_pos = 0;
            fr->buf_len = (int)nread;
        }

        if (fr->buf_pos + DIRENT64_NAME_OFFSET >= fr->buf_len) {
            fr->buf_pos = fr->buf_len;
            continue;
        }

        /* Strict-aliasing-safe decode of linux_dirent64 header fields */
        memcpy(&reclen, fr->buf + fr->buf_pos + 16, sizeof(reclen));
        d_type = fr->buf[fr->buf_pos + 18];

        if (reclen < (unsigned short)(DIRENT64_NAME_OFFSET + 1) ||
            fr->buf_pos + (int)reclen > fr->buf_len) {
            fr->buf_pos = fr->buf_len;
            continue;
        }

        name = (const char *)(fr->buf + fr->buf_pos + DIRENT64_NAME_OFFSET);
        max_name = (size_t)reclen - (size_t)DIRENT64_NAME_OFFSET;
        fr->buf_pos += (int)reclen;

        name_len = bounded_strlen(name, max_name);
        if (name_len == 0u || name_len == max_name) {
            continue;
        }
        if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) {
            continue;
        }
        if (fr->path_len + 1u + name_len + 1u >= (size_t)COLDPLUG_PATH_MAX) {
            continue;
        }

        g_cp_path[fr->path_len] = '/';
        memcpy(g_cp_path + fr->path_len + 1u, name, name_len + 1u);
        new_len = fr->path_len + 1u + name_len;

        if (strcmp(name, "uevent") == 0) {
            trigger_uevent_file(g_cp_path);
        } else if (d_type == DT_DIR_LINUX && (depth + 1) < COLDPLUG_MAX_DEPTH) {
            int sub_fd;
            sub_fd = open(g_cp_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (sub_fd >= 0) {
                depth++;
                g_cp_stack[depth].fd       = sub_fd;
                g_cp_stack[depth].path_len = new_len;
                g_cp_stack[depth].buf_pos  = 0;
                g_cp_stack[depth].buf_len  = 0;
                continue;
            }
        }

        g_cp_path[fr->path_len] = '\0';
    }

    drain_netlink_uevents();
    repair_core_device_nodes(is_pid1);
}

/* -------------------------------------------------------------------------- */
/* OMNI-SPEECH Bus Client & Static HFSM Bridge Routing                        */
/* -------------------------------------------------------------------------- */

static void speech_try_connect_and_sub(struct solaris_hfsm *sm) {
    omni_mask64_t mask;

    if (g_speech_ctx.fd >= 0) {
        return;
    }
    if (omni_ipc_open(&g_speech_ctx, OMNI_ID_INIT) < 0) {
        return;
    }

    mask.lo = OMNI_EVT_SYS_BOOT_STAGE |
              OMNI_EVT_FS_MOUNTED |
              OMNI_EVT_DEV_HOTPLUG |
              OMNI_EVT_SVC_STATE_CHANGE |
              OMNI_EVT_THERMAL_POWER;
    mask.hi = 0u;
    if (omni_ipc_subscribe(&g_speech_ctx, mask) < 0) {
        omni_ipc_close(&g_speech_ctx);
        return;
    }

    if (sm != NULL && sm->epoll_fd >= 0) {
        omni_loop_watch_add(sm->epoll_fd, g_speech_ctx.fd,
                            EPOLLIN, WATCH_TAG_SPEECH_BUS);
    }
}

static void speech_disconnect_clean(struct solaris_hfsm *sm) {
    if (g_speech_ctx.fd >= 0) {
        if (sm != NULL && sm->epoll_fd >= 0) {
            omni_loop_watch_del(sm->epoll_fd, g_speech_ctx.fd);
        }
        omni_ipc_close(&g_speech_ctx);
    }
}

static void speech_emit_stage(struct solaris_hfsm *sm, const char *label) {
    unsigned char tlv[128];
    unsigned int off;
    unsigned int state_code;
    omni_mask64_t bit;

    if (g_speech_ctx.fd < 0) {
        return;
    }

    off = 0u;
    state_code = (((unsigned int)sm->super) << 8) | (unsigned int)sm->sub;
    if (omni_tlv_put_u32(tlv, &off, (unsigned int)sizeof(tlv),
                         OMNI_TLV_OPCODE, state_code) < 0) {
        return;
    }
    if (label != NULL) {
        if (omni_tlv_put_str(tlv, &off, (unsigned int)sizeof(tlv),
                             OMNI_TLV_STRING_UTF8, label) < 0) {
            return;
        }
    }

    bit.lo = OMNI_EVT_SYS_BOOT_STAGE;
    bit.hi = 0u;
    if (omni_ipc_emit(&g_speech_ctx, bit, tlv, off) < 0) {
        speech_disconnect_clean(sm);
    }
}

static int speech_extract_event_mask(const unsigned char *buf,
                                     unsigned int len,
                                     omni_mask64_t *out_mask) {
    unsigned int off;

    off = 0u;
    while (off + (unsigned int)sizeof(omni_tlv_hdr_t) <= len) {
        omni_tlv_hdr_t th;
        unsigned int next_off;

        memcpy(&th, buf + off, sizeof(th));
        next_off = OMNI_TLV_NEXT(buf, off, len);
        if (next_off > len || next_off <= off) {
            break;
        }
        if (th.type == OMNI_TLV_EVENT_MASK &&
            th.length == (unsigned int)sizeof(omni_mask64_t)) {
            memcpy(out_mask, buf + off + sizeof(th), sizeof(*out_mask));
            return 0;
        }
        off = next_off;
    }
    return -1;
}

static void speech_drain_and_route(struct solaris_hfsm *sm) {
    omni_msg_hdr_t hdr;
    unsigned char tlv[OMNI_SPEECH_MAX_PAYLOAD];

    while (g_speech_ctx.fd >= 0) {
        int rc;
        rc = omni_ipc_poll(&g_speech_ctx, &hdr, tlv,
                           (unsigned int)sizeof(tlv), 0);
        if (rc == -ETIMEDOUT || rc == -EAGAIN || rc == -EWOULDBLOCK || rc == -EINTR) {
            break;
        }
        if (rc < 0) {
            speech_disconnect_clean(sm);
            break;
        }

        if (hdr.msg_type == OMNI_MSG_EVENT) {
            omni_mask64_t evt_mask;
            const omni_hfsm_route_t *route;

            if (speech_extract_event_mask(tlv, hdr.payload_len, &evt_mask) == 0) {
                route = omni_bridge_lookup(evt_mask.lo);
                if (route != NULL) {
                    if ((route->action_flags & BRIDGE_ACT_REVERIFY_VFS) != 0u) {
                        verify_and_mount_vfs(sm->is_pid1);
                    }
                    if ((route->action_flags & BRIDGE_ACT_COLDPLUG) != 0u) {
                        coldplug_enumerate_devices(sm->is_pid1);
                    }
                    if ((route->action_flags & BRIDGE_ACT_DISPATCH) != 0u &&
                        route->hfsm_trigger != HFSM_TRIG_NONE) {
                        hfsm_dispatch(sm,
                                      (enum hfsm_event)route->hfsm_trigger,
                                      (int)hdr.src_id);
                    }
                }
            }
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Crash-loop circuit breaker (5 crashes within 30s) & S1 Backoff             */
/* -------------------------------------------------------------------------- */

static void crash_ring_clear(void) {
    int i;
    for (i = 0; i < MAX_CRASH_HISTORY; i++) {
        g_crash_ring[i] = 0L;
    }
    g_crash_count = 0;
    g_crash_head  = 0;
}

static int crash_ring_record_and_check(long now_ms) {
    int oldest_idx;
    long span_ms;

    g_crash_ring[g_crash_head] = now_ms;
    g_crash_head = (g_crash_head + 1) % MAX_CRASH_HISTORY;
    if (g_crash_count < MAX_CRASH_HISTORY) {
        g_crash_count++;
    }

    if (g_crash_count < MAX_CRASH_HISTORY) {
        return 0;
    }

    oldest_idx = g_crash_head;
    span_ms = now_ms - g_crash_ring[oldest_idx];
    return (span_ms <= T_CRASH_WINDOW_MS) ? 1 : 0;
}

static long compute_s1_backoff_ms(void) {
    long delay;
    int shift;

    if (g_crash_count <= 0) {
        return 0L;
    }
    shift = g_crash_count - 1;
    if (shift > 3) {
        shift = 3;
    }
    delay = T_S1_BACKOFF_BASE_MS << shift;
    if (delay > T_S1_BACKOFF_MAX_MS) {
        delay = T_S1_BACKOFF_MAX_MS;
    }
    return delay;
}

/* -------------------------------------------------------------------------- */
/* Process & hardware helpers (Non-blocking bounded reaping)                  */
/* -------------------------------------------------------------------------- */

static void bounded_reap_pid(pid_t *pid_slot, long max_wait_ms) {
    long waited;
    pid_t target;

    if (pid_slot == NULL || *pid_slot <= 0) {
        return;
    }

    target = *pid_slot;
    waited = 0L;
    while (waited <= max_wait_ms) {
        pid_t r;
        r = waitpid(target, NULL, WNOHANG);
        if (r == target || (r < 0 && errno == ECHILD)) {
            *pid_slot = -1;
            return;
        }
        sleep_ms_brief(5L);
        waited += 5L;
    }
    /* Still uninterruptible (e.g. D-state): detach slot so SIGCHLD reaps async */
    *pid_slot = -1;
}

static void kill_titan_group(struct solaris_hfsm *sm) {
    if (g_titan_ipc >= 0) {
        if (sm != NULL && sm->epoll_fd >= 0) {
            omni_loop_watch_del(sm->epoll_fd, g_titan_ipc);
        }
        close(g_titan_ipc);
        g_titan_ipc = -1;
    }
    if (g_titan_pid > 0) {
        kill(-g_titan_pid, SIGKILL);
        kill(g_titan_pid, SIGKILL);
        bounded_reap_pid(&g_titan_pid, 50L);
    }
}

static void stop_child_clean(pid_t *pid_slot) {
    if (pid_slot == NULL || *pid_slot <= 0) {
        return;
    }
    kill(-(*pid_slot), SIGTERM);
    kill(*pid_slot, SIGTERM);
    bounded_reap_pid(pid_slot, 100L);
    if (*pid_slot > 0) {
        kill(-(*pid_slot), SIGKILL);
        kill(*pid_slot, SIGKILL);
        bounded_reap_pid(pid_slot, 50L);
    }
}

static int spawn_upper_echelon(struct solaris_hfsm *sm, int recover_mode) {
    int sv[2];
    pid_t pid;
    int flags;

    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) {
        write_str(2, "[Echelon /INIT] Error: socketpair() for Titan IPC failed\n");
        return -1;
    }

    flags = fcntl(sv[0], F_GETFL, 0);
    if (flags >= 0) {
        fcntl(sv[0], F_SETFL, flags | O_NONBLOCK);
    }

    pid = fork();
    if (pid < 0) {
        close(sv[0]);
        close(sv[1]);
        write_str(2, "[Echelon /INIT] Error: fork() for Upper Echelon failed\n");
        return -1;
    }

    if (pid == 0) {
        sigset_t empty_mask;
        struct sigaction dfl_sa;

        close(sv[0]);
        if (g_watchdog_fd >= 0)   close(g_watchdog_fd);
        if (g_netlink_fd >= 0)    close(g_netlink_fd);
        if (g_speech_ctx.fd >= 0) close(g_speech_ctx.fd);
        if (sm != NULL) {
            omni_loop_fini(sm->epoll_fd, sm->sig_fd);
        }

        setpgid(0, 0);

        /* Restore default synchronous fault handlers inside Titan child */
        memset(&dfl_sa, 0, sizeof(dfl_sa));
        dfl_sa.sa_handler = SIG_DFL;
        sigemptyset(&dfl_sa.sa_mask);
        sigaction(SIGSEGV, &dfl_sa, NULL);
        sigaction(SIGILL,  &dfl_sa, NULL);
        sigaction(SIGFPE,  &dfl_sa, NULL);
        sigaction(SIGBUS,  &dfl_sa, NULL);
        signal(SIGPIPE, SIG_DFL);

        sigemptyset(&empty_mask);
        sigprocmask(SIG_SETMASK, &empty_mask, NULL);

        _exit(omni_titan_daemon(sv[1], recover_mode));
    }

    /* Race-free pgid setup in parent as well */
    (void)setpgid(pid, pid);
    close(sv[1]);
    g_titan_pid = pid;
    g_titan_ipc = sv[0];

    if (sm != NULL && sm->epoll_fd >= 0) {
        omni_loop_watch_add(sm->epoll_fd, g_titan_ipc,
                            EPOLLIN, WATCH_TAG_TITAN_IPC);
    }
    return 0;
}

static void bring_up_loopback(void) {
    int sock;
    struct ifreq ifr;
    struct sockaddr_in saddr;

    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        return;
    }

    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, "lo", IFNAMSIZ - 1);

    /* Strict-aliasing-safe population of ifr_addr */
    memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    memcpy(&ifr.ifr_addr, &saddr, sizeof(saddr));
    ioctl(sock, SIOCSIFADDR, &ifr);

    if (ioctl(sock, SIOCGIFFLAGS, &ifr) == 0) {
        ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
        ioctl(sock, SIOCSIFFLAGS, &ifr);
    }
    close(sock);
}

static pid_t spawn_degraded_getty(void) {
    omni_spawn_opts_t opts;
    omni_spawn_result_t res;
    char *argv_getty[4];
    char *envp[2];

    argv_getty[0] = "/sbin/getty";
    argv_getty[1] = "115200";
    argv_getty[2] = "tty1";
    argv_getty[3] = NULL;
    envp[0]       = "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
    envp[1]       = NULL;

    memset(&opts, 0, sizeof(opts));
    opts.exe_path       = argv_getty[0];
    opts.comm_name      = "echelon-getty";
    opts.argv           = argv_getty;
    opts.envp           = envp;
    opts.want_tier0_ipc = 0;
    opts.detach_session = 1;
    opts.pgid           = -1;

    if (omni_spawn_exec(&opts, &res) < 0) {
        return -1;
    }
    return res.pid;
}

static void reset_console_termios(int fd) {
    struct termios tio;
    if (tcgetattr(fd, &tio) == 0) {
        tio.c_iflag |= (ICRNL | IXON);
        tio.c_oflag |= (OPOST | ONLCR);
        tio.c_lflag |= (ISIG | ICANON | ECHO | ECHOE | ECHOK);
        tcsetattr(fd, TCSANOW, &tio);
    }
}

static pid_t spawn_rescue_shell(struct solaris_hfsm *sm,
                                const char *reason,
                                int err_code) {
    pid_t pid;
    int cfd;
    char *argv_ash[2];
    char *argv_sh[2];
    char *envp[4];
    size_t rlen;

    argv_ash[0] = "/bin/omniash";
    argv_ash[1] = NULL;
    argv_sh[0]  = "/bin/sh";
    argv_sh[1]  = NULL;

    strcpy(g_env_reason, "ECHELON_FAULT_REASON=");
    rlen = strlen(g_env_reason);
    if (reason != NULL) {
        strncpy(g_env_reason + rlen, reason, sizeof(g_env_reason) - rlen - 1u);
        g_env_reason[sizeof(g_env_reason) - 1u] = '\0';
    }

    strcpy(g_env_errno, "ECHELON_FAULT_ERRNO=");
    int_to_str(err_code, g_env_errno + strlen(g_env_errno),
               sizeof(g_env_errno) - strlen(g_env_errno));

    envp[0] = "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
    envp[1] = g_env_reason;
    envp[2] = g_env_errno;
    envp[3] = NULL;

    if (sm != NULL && sm->is_pid1) {
        cfd = open("/dev/console", O_RDWR | O_CLOEXEC);
        if (cfd >= 0) {
            reset_console_termios(cfd);
            close(cfd);
        }
    }

    write_str(2, "\n[Echelon /INIT] STAGE 3 RESCUE TRAP: ");
    write_str(2, reason != NULL ? reason : "unknown");
    write_str(2, " (errno=");
    write_int(2, err_code);
    write_str(2, ")\n");

    pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        sigset_t empty_mask;
        struct sigaction dfl_sa;
        int fd_idx;

        if (sm != NULL) {
            omni_loop_fini(sm->epoll_fd, sm->sig_fd);
        }
        for (fd_idx = 3; fd_idx < RESCUE_FD_SWEEP_MAX; fd_idx++) {
            close(fd_idx);
        }

        setsid();
        if (sm != NULL && sm->is_pid1) {
            int tty;
            tty = open("/dev/console", O_RDWR);
            if (tty >= 0) {
                ioctl(tty, TIOCSCTTY, 1);
                dup2(tty, 0);
                dup2(tty, 1);
                dup2(tty, 2);
                if (tty > 2) {
                    close(tty);
                }
            }
        }

        memset(&dfl_sa, 0, sizeof(dfl_sa));
        dfl_sa.sa_handler = SIG_DFL;
        sigemptyset(&dfl_sa.sa_mask);
        sigaction(SIGSEGV, &dfl_sa, NULL);
        sigaction(SIGILL,  &dfl_sa, NULL);
        sigaction(SIGFPE,  &dfl_sa, NULL);
        sigaction(SIGBUS,  &dfl_sa, NULL);
        signal(SIGPIPE, SIG_DFL);

        sigemptyset(&empty_mask);
        sigprocmask(SIG_SETMASK, &empty_mask, NULL);

        execve(argv_ash[0], argv_ash, envp);
        execve(argv_sh[0], argv_sh, envp);
        _exit(RESCUE_EXIT_MISSING);
    }

    (void)setpgid(pid, pid);
    return pid;
}

/* -------------------------------------------------------------------------- */
/* HFSM Substate & Superstate Handlers                                        */
/* Return 1 if event handled, 0 to bubble up to parent superstate / root.     */
/* -------------------------------------------------------------------------- */

static int handle_sub_s0_nominal(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    (void)arg;
    if (ev == EV_ENTER) {
        write_str(1, "[HFSM] -> SUPER_ACTIVE_CYCLE :: SUB_S0_NOMINAL\n");
        speech_emit_stage(sm, "SUB_S0_NOMINAL");
        sm->state_enter_ms  = sm->now_ms;
        sm->respawn_pending = 0;
        if (g_titan_pid <= 0) {
            sm->last_hb_ms    = sm->now_ms;
            sm->hb_boot_acked = 0;
            sm->last_seq      = 0u;
            if (spawn_upper_echelon(sm, 0) < 0) {
                sm->fault_reason = "Initial Titan fork failed";
                sm->fault_errno  = errno;
                hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S2_DEGRADED_FLOOR);
            }
        }
        return 1;
    }
    if (ev == EV_TICK) {
        if (g_crash_count > 0 && (sm->now_ms - sm->state_enter_ms) >= T_STABILITY_DECAY_MS) {
            crash_ring_clear();
        }
        return 0; /* Bubble EV_TICK to SUPER_ACTIVE_CYCLE */
    }
    return 0;
}

static int handle_sub_s1_soft_quarantine(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    (void)arg;
    if (ev == EV_ENTER) {
        long backoff_ms;

        write_str(2, "[HFSM] -> SUPER_ACTIVE_CYCLE :: SUB_S1_SOFT_QUARANTINE\n");
        speech_emit_stage(sm, "SUB_S1_SOFT_QUARANTINE");
        sm->state_enter_ms = sm->now_ms;
        kill_titan_group(sm);
        verify_and_mount_vfs(sm->is_pid1);
        repair_core_device_nodes(sm->is_pid1);
        if (sm->is_pid1) {
            unlink("/run/echelon/titan.sock");
        }

        sm->last_hb_ms    = sm->now_ms;
        sm->hb_boot_acked = 0;
        sm->last_seq      = 0u;

        backoff_ms = compute_s1_backoff_ms();
        if (backoff_ms > 0L) {
            write_str(2, "[Echelon /INIT] Quarantine cooldown (ms): ");
            write_int(2, (int)backoff_ms);
            write_str(2, "\n");
            sm->respawn_pending = 1;
            sm->respawn_at_ms   = sm->now_ms + backoff_ms;
        } else {
            sm->respawn_pending = 0;
            if (spawn_upper_echelon(sm, 1) < 0) {
                sm->fault_reason = "Stage 1 Titan respawn failed";
                sm->fault_errno  = errno;
                hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S2_DEGRADED_FLOOR);
            }
        }
        return 1;
    }
    if (ev == EV_TICK) {
        if (sm->respawn_pending) {
            if (sm->now_ms >= sm->respawn_at_ms) {
                sm->respawn_pending = 0;
                sm->last_hb_ms      = sm->now_ms;
                sm->hb_boot_acked   = 0;
                sm->last_seq        = 0u;
                if (spawn_upper_echelon(sm, 1) < 0) {
                    sm->fault_reason = "Stage 1 delayed Titan respawn failed";
                    sm->fault_errno  = errno;
                    hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S2_DEGRADED_FLOOR);
                }
            }
            return 1; /* Suppress deadlock timeout while cooling down */
        }
        if (sm->hb_boot_acked && (sm->now_ms - sm->state_enter_ms) >= T_STABILITY_DECAY_MS) {
            write_str(1, "[Echelon /INIT] Titan stabilized (60s). Promoting to S0 Nominal.\n");
            crash_ring_clear();
            hfsm_transition(sm, SUPER_ACTIVE_CYCLE, SUB_S0_NOMINAL);
            return 1;
        }
        return 0; /* Bubble EV_TICK to SUPER_ACTIVE_CYCLE */
    }
    return 0;
}

static int handle_super_active_cycle(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    if (ev == EV_EXIT) {
        sm->respawn_pending = 0;
        kill_titan_group(sm);
        return 1;
    }
    if (ev == EV_HB_VALID) {
        sm->last_hb_ms = sm->now_ms;
        return 1;
    }
    if (ev == EV_TICK) {
        long limit;
        if (sm->respawn_pending) {
            return 1;
        }
        if (sm->hb_boot_acked && g_speech_ctx.fd < 0) {
            speech_try_connect_and_sub(sm);
        }
        limit = sm->hb_boot_acked ? T_DEADLOCK_MS : T_BOOT_TIMEOUT_MS;
        if ((sm->now_ms - sm->last_hb_ms) >= limit) {
            write_str(2, "[Echelon /INIT] Upper Echelon heartbeat timeout!\n");
            hfsm_dispatch(sm, EV_TITAN_FAULT, ETIMEDOUT);
            return 1;
        }
        return 1;
    }
    if (ev == EV_TITAN_FAULT) {
        kill_titan_group(sm);
        if (crash_ring_record_and_check(sm->now_ms)) {
            write_str(2, "[Echelon /INIT] Circuit breaker tripped (5 crashes/30s).\n");
            sm->fault_reason = "Titan crash-loop circuit breaker";
            sm->fault_errno  = arg;
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S2_DEGRADED_FLOOR);
        } else {
            hfsm_transition(sm, SUPER_ACTIVE_CYCLE, SUB_S1_SOFT_QUARANTINE);
        }
        return 1;
    }
    return 0;
}

static int handle_sub_s2_degraded_floor(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    if (ev == EV_ENTER) {
        write_str(2, "[HFSM] -> SUPER_FALLBACK_LADDER :: SUB_S2_DEGRADED_FLOOR\n");
        speech_emit_stage(sm, "SUB_S2_DEGRADED_FLOOR");
        sm->state_enter_ms     = sm->now_ms;
        sm->s2_window_start_ms = sm->now_ms;
        sm->s2_flap_count      = 0;
        if (sm->is_pid1) {
            bring_up_loopback();
        }
        g_getty_pid = spawn_degraded_getty();
        if (g_getty_pid < 0) {
            sm->fault_reason = "Stage 2 getty fork failed";
            sm->fault_errno  = errno;
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S3_RESCUE_TRAP);
        }
        return 1;
    }
    if (ev == EV_EXIT) {
        stop_child_clean(&g_getty_pid);
        return 1;
    }
    if (ev == EV_GETTY_EXIT) {
        if (arg == RESCUE_EXIT_MISSING) {
            sm->fault_reason = "Stage 2 getty binary missing";
            sm->fault_errno  = ENOENT;
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S3_RESCUE_TRAP);
            return 1;
        }
        if ((sm->now_ms - sm->s2_window_start_ms) > T_S2_FLAP_WINDOW_MS) {
            sm->s2_window_start_ms = sm->now_ms;
            sm->s2_flap_count      = 1;
        } else {
            sm->s2_flap_count++;
        }
        if (sm->s2_flap_count >= MAX_GETTY_FLAPS) {
            write_str(2, "[Echelon /INIT] Stage 2 getty flap breaker tripped.\n");
            sm->fault_reason = "Stage 2 getty crash-loop";
            sm->fault_errno  = arg;
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S3_RESCUE_TRAP);
            return 1;
        }
        g_getty_pid = spawn_degraded_getty();
        if (g_getty_pid < 0) {
            sm->fault_reason = "Stage 2 getty respawn failed";
            sm->fault_errno  = errno;
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S3_RESCUE_TRAP);
        }
        return 1;
    }
    return 0;
}

static int handle_sub_s3_rescue_trap(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    if (ev == EV_ENTER) {
        write_str(2, "[HFSM] -> SUPER_FALLBACK_LADDER :: SUB_S3_RESCUE_TRAP\n");
        speech_emit_stage(sm, "SUB_S3_RESCUE_TRAP");
        sm->state_enter_ms = sm->now_ms;
        g_rescue_pid = spawn_rescue_shell(sm, sm->fault_reason, sm->fault_errno);
        if (g_rescue_pid < 0) {
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S4_SURVIVAL_HALT);
        }
        return 1;
    }
    if (ev == EV_EXIT) {
        stop_child_clean(&g_rescue_pid);
        return 1;
    }
    if (ev == EV_RESCUE_EXIT) {
        if (arg == RESCUE_EXIT_MISSING) {
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S4_SURVIVAL_HALT);
        } else if (arg == RESCUE_EXIT_REBOOT) {
            sm->shutdown_mode = 2;
            hfsm_transition(sm, SUPER_SHUTDOWN, SUB_NONE);
        } else if (arg == RESCUE_EXIT_STAY_S2) {
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S2_DEGRADED_FLOOR);
        } else {
            if (arg == RESCUE_EXIT_COLDPLUG) {
                write_str(1, "[Echelon /INIT] omniash requested coldplug re-enumeration.\n");
                coldplug_enumerate_devices(sm->is_pid1);
            }
            crash_ring_clear();
            hfsm_transition(sm, SUPER_ACTIVE_CYCLE, SUB_S1_SOFT_QUARANTINE);
        }
        return 1;
    }
    return 0;
}

static int handle_sub_s4_survival_halt(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    (void)arg;
    if (ev == EV_ENTER) {
        write_str(2, "[HFSM] -> SUPER_FALLBACK_LADDER :: SUB_S4_SURVIVAL_HALT\n");
        write_str(2, "[Echelon /INIT] Root remounted read-only. Send SIGINT to reboot or SIGTERM to poweroff.\n");
        speech_emit_stage(sm, "SUB_S4_SURVIVAL_HALT");
        sync();
        if (sm->is_pid1) {
            mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL);
        }
        return 1;
    }
    return 0;
}

static int handle_super_fallback_ladder(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    (void)arg;
    if (ev == EV_ENTER) {
        kill_titan_group(sm);
        return 1;
    }
    if (ev == EV_TICK) {
        return 1; /* Keep polling/petting watchdog in fallback ladder */
    }
    return 0;
}

static int dispatch_sub(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    switch (sm->sub) {
        case SUB_S0_NOMINAL:         return handle_sub_s0_nominal(sm, ev, arg);
        case SUB_S1_SOFT_QUARANTINE: return handle_sub_s1_soft_quarantine(sm, ev, arg);
        case SUB_S2_DEGRADED_FLOOR:  return handle_sub_s2_degraded_floor(sm, ev, arg);
        case SUB_S3_RESCUE_TRAP:     return handle_sub_s3_rescue_trap(sm, ev, arg);
        case SUB_S4_SURVIVAL_HALT:   return handle_sub_s4_survival_halt(sm, ev, arg);
        default:                     return 0;
    }
}

static int dispatch_super(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    switch (sm->super) {
        case SUPER_ACTIVE_CYCLE:    return handle_super_active_cycle(sm, ev, arg);
        case SUPER_FALLBACK_LADDER: return handle_super_fallback_ladder(sm, ev, arg);
        default:                    return 0;
    }
}

static void hfsm_transition(struct solaris_hfsm *sm,
                            enum hfsm_super new_super,
                            enum hfsm_sub new_sub) {
    int super_changed;

    super_changed = (sm->super != new_super);

    if (sm->sub != SUB_NONE) {
        dispatch_sub(sm, EV_EXIT, 0);
    }
    if (super_changed && sm->super != SUPER_NONE) {
        dispatch_super(sm, EV_EXIT, 0);
    }

    sm->super = new_super;
    sm->sub   = new_sub;

    if (super_changed && sm->super != SUPER_NONE) {
        dispatch_super(sm, EV_ENTER, 0);
    }
    if (sm->sub != SUB_NONE) {
        dispatch_sub(sm, EV_ENTER, 0);
    }
    sync_bus_watch(sm);
}

static void hfsm_dispatch(struct solaris_hfsm *sm, enum hfsm_event ev, int arg) {
    if (dispatch_sub(sm, ev, arg)) {
        return;
    }
    if (dispatch_super(sm, ev, arg)) {
        return;
    }
    if (ev == EV_SHUTDOWN) {
        sm->shutdown_mode = (arg == 2) ? 2 : 1;
        hfsm_transition(sm, SUPER_SHUTDOWN, SUB_NONE);
    } else if (ev == EV_FATAL_SIG) {
        sm->fault_reason = "PID 1 fatal signal trapped";
        sm->fault_errno  = arg;
        hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S3_RESCUE_TRAP);
    }
}

/* -------------------------------------------------------------------------- */
/* omni_event_loop Callbacks                                                  */
/* -------------------------------------------------------------------------- */

static void sync_bus_watch(struct solaris_hfsm *sm) {
    if (sm == NULL || sm->epoll_fd < 0 || g_titan_ipc < 0) {
        return;
    }
    if (sm->super == SUPER_ACTIVE_CYCLE) {
        omni_loop_watch_add(sm->epoll_fd, g_titan_ipc,
                            EPOLLIN, WATCH_TAG_TITAN_IPC);
    } else {
        omni_loop_watch_del(sm->epoll_fd, g_titan_ipc);
    }
}

static int loop_on_signal(void *ctx, unsigned int signo, int sig_code, int sig_errno) {
    struct solaris_hfsm *sm;
    (void)sig_code;
    (void)sig_errno;

    sm = (struct solaris_hfsm *)ctx;
    if (sm == NULL) {
        return 0;
    }
    sm->now_ms = monotonic_ms();

    if (signo == (unsigned int)SIGTERM || signo == (unsigned int)SIGUSR1) {
        hfsm_dispatch(sm, EV_SHUTDOWN, 1);
        return (sm->super == SUPER_SHUTDOWN) ? 1 : 0;
    }
    if (signo == (unsigned int)SIGINT) {
        hfsm_dispatch(sm, EV_SHUTDOWN, 2);
        return (sm->super == SUPER_SHUTDOWN) ? 1 : 0;
    }
    if (signo == (unsigned int)SIGHUP) {
        write_str(1, "[Echelon /INIT] SIGHUP received: re-verifying VFS & devices.\n");
        verify_and_mount_vfs(sm->is_pid1);
        repair_core_device_nodes(sm->is_pid1);
        coldplug_enumerate_devices(sm->is_pid1);
        return 0;
    }
    if (signo == (unsigned int)SIGUSR2) {
        hfsm_dispatch(sm, EV_TITAN_FAULT, 0);
        return 0;
    }
    return 0;
}

static int loop_on_child_exit(void *ctx, pid_t pid, int wait_status) {
    struct solaris_hfsm *sm;
    int code;

    sm = (struct solaris_hfsm *)ctx;
    if (sm == NULL) {
        return 0;
    }
    sm->now_ms = monotonic_ms();

    code = WIFEXITED(wait_status) ? WEXITSTATUS(wait_status) : 1;
    if (pid == g_titan_pid) {
        g_titan_pid = -1;
        hfsm_dispatch(sm, EV_TITAN_FAULT, code);
    } else if (pid == g_getty_pid) {
        g_getty_pid = -1;
        hfsm_dispatch(sm, EV_GETTY_EXIT, code);
    } else if (pid == g_rescue_pid) {
        g_rescue_pid = -1;
        hfsm_dispatch(sm, EV_RESCUE_EXIT, code);
        if (sm->super == SUPER_SHUTDOWN) {
            return 1;
        }
    }
    return 0;
}

static void handle_titan_ipc_ready(struct solaris_hfsm *sm, unsigned int revents) {
    struct echelon_heartbeat hb;
    size_t fd_cap;
    int n;

    if (g_titan_ipc < 0) {
        return;
    }

    if ((revents & (EPOLLHUP | EPOLLERR)) != 0u) {
        hfsm_dispatch(sm, EV_TITAN_FAULT, EPIPE);
        return;
    }

    fd_cap = 0u;
    n = omni_recv_seqpacket_guarded(g_titan_ipc, &hb, sizeof(hb),
                                    0, 0, NULL, &fd_cap);
    if (n == (int)sizeof(hb)) {
        unsigned int expected_crc;
        unsigned int seq_delta;

        expected_crc = crc32_compute((const unsigned char *)&hb, 12u);
        seq_delta = hb.seq - sm->last_seq;

        if (hb.magic == ECHELON_HB_MAGIC &&
            hb.crc32 == expected_crc &&
            seq_delta > 0u && seq_delta < 0x80000000u) {
            sm->last_seq = hb.seq;
            if ((hb.flags & 1u) != 0u) {
                sm->hb_boot_acked = 1;
            }
            hfsm_dispatch(sm, EV_HB_VALID, (int)hb.flags);
        } else {
            write_str(2, "[Echelon /INIT] Heartbeat CRC/magic/seq corruption!\n");
            hfsm_dispatch(sm, EV_TITAN_FAULT, EBADMSG);
        }
    } else if (n == 0 || (n < 0 && n != -EAGAIN && n != -EWOULDBLOCK && n != -EINTR)) {
        hfsm_dispatch(sm, EV_TITAN_FAULT, EPIPE);
    }
}

static int loop_on_fd_ready(void *ctx, int fd, unsigned int revents, uint32_t tag) {
    struct solaris_hfsm *sm;
    (void)fd;

    sm = (struct solaris_hfsm *)ctx;
    if (sm == NULL) {
        return 0;
    }
    sm->now_ms = monotonic_ms();

    if (tag == WATCH_TAG_TITAN_IPC) {
        handle_titan_ipc_ready(sm, revents);
    } else if (tag == WATCH_TAG_NETLINK) {
        if ((revents & EPOLLIN) != 0u) {
            drain_netlink_uevents();
        }
    } else if (tag == WATCH_TAG_SPEECH_BUS) {
        if ((revents & (EPOLLIN | EPOLLHUP | EPOLLERR)) != 0u) {
            speech_drain_and_route(sm);
        }
    }
    return 0;
}

static int loop_on_tick(void *ctx) {
    struct solaris_hfsm *sm;

    sm = (struct solaris_hfsm *)ctx;
    if (sm == NULL) {
        return 0;
    }
    sm->now_ms = monotonic_ms();
    pet_watchdog();
    omni_reap_children(-1, NULL);
    hfsm_dispatch(sm, EV_TICK, 0);
    return (sm->super == SUPER_SHUTDOWN) ? 1 : 0;
}

/* -------------------------------------------------------------------------- */
/* Main PID 1 Entry Point                                                     */
/* -------------------------------------------------------------------------- */

int omni_solaris_main(int argc, char **argv) {
    stack_t ss;
    omni_loop_hooks_t hooks;
    /* Only async signals belong in signalfd; sync faults use SA_ONSTACK */
    const int watched_sigs[6] = {
        SIGCHLD, SIGTERM, SIGINT, SIGHUP, SIGUSR1, SIGUSR2
    };

    (void)argc;
    (void)argv;

    memset(&g_sm, 0, sizeof(g_sm));
    memset(&g_speech_ctx, 0, sizeof(g_speech_ctx));
    g_speech_ctx.fd     = -1;
    g_sm.epoll_fd       = -1;
    g_sm.sig_fd         = -1;
    g_sm.is_pid1        = (getpid() == 1);
    g_vfs_logged        = 0;
    g_fatal_jmp_armed   = 0;
    g_fatal_signo       = 0;
    g_fatal_fault_count = 0;

    umask(0022);
    signal(SIGPIPE, SIG_IGN);

    write_solaris_banner();
    write_str(1, "[Echelon /INIT] Pure C89 Metal Floor HFSM online.\n");

    ss.ss_sp    = g_alt_stack;
    ss.ss_size  = sizeof(g_alt_stack);
    ss.ss_flags = 0;
    sigaltstack(&ss, NULL);
    install_sync_fault_handlers();

    if (omni_loop_init(&g_sm.epoll_fd, &g_sm.sig_fd,
                       watched_sigs,
                       sizeof(watched_sigs) / sizeof(watched_sigs[0])) < 0) {
        write_str(2, "[Echelon /INIT] Fatal: omni_loop_init() failed\n");
        if (g_sm.is_pid1) {
            spawn_rescue_shell(&g_sm, "omni_loop_init() failed", errno);
            for (;;) {
                pause();
            }
        }
        return 1;
    }

    /* Phase II & III: Idempotent VFS + Device Lifecycle */
    g_sm.now_ms = monotonic_ms();
    if (verify_and_mount_vfs(g_sm.is_pid1) < 0 && g_sm.is_pid1) {
        g_sm.fault_reason = "Phase II VFS mount failure";
        g_sm.fault_errno  = errno;
        hfsm_transition(&g_sm, SUPER_FALLBACK_LADDER, SUB_S3_RESCUE_TRAP);
    } else {
        if (g_sm.is_pid1) {
            open_netlink_uevent();
            coldplug_enumerate_devices(g_sm.is_pid1);
            open_watchdog();
            if (g_netlink_fd >= 0) {
                omni_loop_watch_add(g_sm.epoll_fd, g_netlink_fd,
                                    EPOLLIN, WATCH_TAG_NETLINK);
            }
        } else {
            write_str(1, "[Echelon /INIT] Running in non-PID 1 test mode (host mounts protected).\n");
        }
        hfsm_transition(&g_sm, SUPER_ACTIVE_CYCLE, SUB_S0_NOMINAL);
    }

    memset(&hooks, 0, sizeof(hooks));
    hooks.ctx           = &g_sm;
    hooks.on_signal     = loop_on_signal;
    hooks.on_child_exit = loop_on_child_exit;
    hooks.on_fd_ready   = loop_on_fd_ready;
    hooks.on_tick       = loop_on_tick;

    /* Arm synchronous fault recovery and drive the main event pump */
    g_fatal_jmp_armed = 1;
    if (sigsetjmp(g_fatal_jmp, 1) != 0) {
        g_sm.now_ms = monotonic_ms();
        if (g_fatal_fault_count >= 2) {
            hfsm_transition(&g_sm, SUPER_FALLBACK_LADDER, SUB_S4_SURVIVAL_HALT);
        } else {
            hfsm_dispatch(&g_sm, EV_FATAL_SIG, (int)g_fatal_signo);
        }
    }

    while (g_sm.super != SUPER_SHUTDOWN) {
        int loop_rc;
        loop_rc = omni_loop_run(g_sm.epoll_fd, g_sm.sig_fd, POLL_TICK_MS, &hooks);
        if (g_sm.super == SUPER_SHUTDOWN) {
            break;
        }
        if (loop_rc < 0) {
            if (!g_sm.is_pid1) {
                break;
            }
            /* PID 1 must never exit on a transient epoll error */
            pet_watchdog();
            sleep_ms_brief(250L);
        } else if (!g_sm.is_pid1) {
            break;
        }
    }
    g_fatal_jmp_armed = 0;

    /* Clean shutdown sequence */
    write_str(1, "[Echelon /INIT] Shutdown requested. Stopping services...\n");

    speech_disconnect_clean(&g_sm);
    stop_child_clean(&g_getty_pid);
    stop_child_clean(&g_rescue_pid);

    if (g_titan_pid > 0) {
        long waited;
        kill(-g_titan_pid, SIGTERM);
        kill(g_titan_pid, SIGTERM);
        waited = 0L;
        while (waited < T_SHUTDOWN_GRACE_MS && g_titan_pid > 0) {
            pid_t r;
            r = waitpid(g_titan_pid, NULL, WNOHANG);
            if (r == g_titan_pid || (r < 0 && errno == ECHILD)) {
                g_titan_pid = -1;
                break;
            }
            pet_watchdog();
            sleep_ms_brief(50L);
            waited += 50L;
        }
        if (g_titan_pid > 0) {
            kill(-g_titan_pid, SIGKILL);
            kill(g_titan_pid, SIGKILL);
            bounded_reap_pid(&g_titan_pid, 50L);
        }
    }

    if (g_titan_ipc >= 0) {
        omni_loop_watch_del(g_sm.epoll_fd, g_titan_ipc);
        close(g_titan_ipc);
        g_titan_ipc = -1;
    }
    if (g_netlink_fd >= 0) {
        omni_loop_watch_del(g_sm.epoll_fd, g_netlink_fd);
        close(g_netlink_fd);
        g_netlink_fd = -1;
    }

    if (g_sm.is_pid1) {
        unlink("/run/echelon/titan.sock");
        unlink("/run/omnivault/speech.sock");
    }

    omni_loop_fini(g_sm.epoll_fd, g_sm.sig_fd);
    g_sm.epoll_fd = -1;
    g_sm.sig_fd   = -1;

    if (g_sm.is_pid1) {
        kill(-1, SIGTERM);
        pet_watchdog();
        sleep_ms_brief(1500L);
        kill(-1, SIGKILL);
        sync();
        disarm_and_close_watchdog();

        if (g_sm.shutdown_mode == 2) {
            reboot(RB_AUTOBOOT);
        } else {
            reboot(RB_POWER_OFF);
        }

        for (;;) {
            pause();
        }
    }

    disarm_and_close_watchdog();
    return 0;
}
