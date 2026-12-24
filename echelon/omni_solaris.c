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
 *                omni_spawn child hygiene, zero-heap SYS_getdents64 coldplug,
 *                netlink hotplug, 16-byte CRC32 heartbeat, OMNI-SPEECH bridge
 *                routing, and omniash Stage 3 handoff.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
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
 *        declarations and code, no C++ comments (`//`), and no compiler-only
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
 *      - Do NOT add ad-hoc `if (is_booted && !in_rescue)` spaghetti flags.
 *      - All lifecycle transitions must flow through the Hierarchical Finite
 *        State Machine (`SUPER_ACTIVE_CYCLE`, `SUPER_FALLBACK_LADDER`,
 *        `SUPER_SHUTDOWN`) with explicit `EV_ENTER` / `EV_EXIT` hooks and
 *        parent event bubbling.
 *
 *   7. ENFORCE FD & SIGNAL HYGIENE ACROSS `execve()`:
 *      - Any child process launched from PID 1 MUST go through `omni_spawn_exec()`
 *        so leaked descriptors are closed (`close_range` / `/proc/self/fd`),
 *        `SIGPIPE` is restored to `SIG_DFL`, and blocked signal masks are
 *        cleared before `execve()`.
 *
 *   8. NEVER SILENTLY SWALLOW RECOVERY ESCALATIONS:
 *      - Transient faults recycle through `SUB_S0_NOMINAL` <-> `SUB_S1_SOFT_QUARANTINE`.
 *      - 5 faults within `30000ms` MUST trip the circuit breaker into
 *        `SUPER_FALLBACK_LADDER` (`S2` getty -> `S3` `omniash` rescue trap ->
 *        `S4` `MS_REMOUNT | MS_RDONLY` survival halt) so the operator always
 *        retains a deterministic recovery path.
 * ============================================================================ */

/* ============================================================================
 * [SECTION 2: HISTORICAL LINEAGE & ARCHITECTURAL SIGNIFICANCE]
 * ============================================================================
 *
 * HISTORICAL CONTEXT & LINEAGE — WHY SOLARUS & ECHELON EXIST:
 *
 *   1. Bell Labs & The Unix Philosophy (1969–1970s):
 *      Ken Thompson, Dennis Ritchie, and the Bell Labs team built Unix around
 *      small, composable primitives, plain file descriptors, and clean process
 *      hierarchies. When commercial Unix locked source code behind proprietary
 *      licenses, it proved that core system foundations must remain open,
 *      inspectable, and owned by the people running the machine.
 *
 *   2. Richard Stallman, GNU, & Clean-Room Userlands (1983–1991):
 *      In 1983, Richard Stallman launched the GNU Project to build a complete,
 *      free-software Unix-compatible system from scratch. David MacKenzie and
 *      early GNU contributors created clean-room reimplementations of core
 *      utilities (`fileutils`, `shellutils`, `textutils` — later merged into
 *      GNU Coreutils) and `bash`. When Linus Torvalds released the Linux kernel
 *      in 1991, that clean-room userland brought the kernel to life and later
 *      enabled builders (from Cross Linux From Scratch to custom distributions)
 *      to assemble entire operating systems from source.
 *      Omnivault carries that clean-room GPLv3 tradition forward—without tiny
 *      embedded feature compromises—uniting full-featured utilities, `omniash`,
 *      and `libomnivault.so` under a Clang/LLVM LTO, PGO, and BOLT pipeline.
 *
 *   3. Sun Microsystems, Solaris SMF, OpenSolaris, & Ian Murdock (1990s–2010):
 *      Traditional SysV `init` ran sequential shell scripts with little awareness
 *      of crashed daemons, wedged supervisors, or cascading failures. In Solaris,
 *      Sun introduced SMF (Service Management Facility), shifting Unix init from
 *      blind script execution to structured, dependency-aware, self-healing
 *      supervision that detects faults and restarts or isolates failed services.
 *      In 2005, Sun open-sourced Solaris as OpenSolaris, and in 2007 Debian
 *      founder Ian Murdock joined Sun to lead Project Indiana—bridging
 *      self-healing Solaris systems engineering with a familiar GNU/Linux
 *      userland and developer experience.
 *
 *   4. Why "Solarus" & The Two-Tier Echelon Split:
 *      Named in homage to that self-healing lineage—while engineered from a
 *      clean-room Linux From Scratch foundation—Echelon splits responsibility
 *      into two strict tiers:
 *        - Tier 1 (`omni_solaris.c` / Solarus / `/INIT`): Pure ANSI C89,
 *          zero-heap PID 1 metal floor. Owns VFS mounts (`/proc`, `/sys`,
 *          `/dev`, `/dev/pts`, `/dev/shm`, `/run`), coldplug device discovery,
 *          `signalfd` + `epoll` event pumping, HFSM state transitions, and the
 *          2-stage / 4-stage self-healing recovery ladder.
 *        - Tier 2 (`omni_titan.cc` / Titan / Upper Echelon): C++20 service
 *          supervisor (`-fno-exceptions -fno-rtti`) connected over the zero-heap
 *          `OMNI-SPEECH` `SOCK_SEQPACKET` binary IPC bus. Owns service dependency
 *          graphs, daemon orchestration, and runtime coordination—isolated so
 *          even a total supervisor crash can be quarantined and restarted by
 *          Solarus without ever risking PID 1.
 *
 *   "The word omni isn't just a prefix anymore—it's the entire reality of the
 *    architecture." — Christopher Michko
 * ============================================================================ */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/resource.h>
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
#include "omni_echelon_shm.h"
#include "omni_echelon_branding.h"

/* C89 -> C++20 FFI entry point (defined in omni_titan.cc) */
extern int omni_titan_daemon(int ipc_fd, int recover_mode);

/* Timing & circuit-breaker constants (milliseconds) */
#define ECHELON_HB_MAGIC       0x45434842u /* "ECHB" */
#define T_BOOT_TIMEOUT_MS      5000L
#define T_DEADLOCK_MS          3000L
#define T_STABILITY_DECAY_MS   60000L
#define T_CRASH_WINDOW_MS      30000L
#define MAX_CRASH_HISTORY      5
#define POLL_TICK_MS           1000

/* Linux VFS magic numbers for statfs(2) verification */
#define VFS_PROC_MAGIC         0x9fa0L
#define VFS_SYSFS_MAGIC        0x62656572L
#define VFS_TMPFS_MAGIC        0x01021994L
#define VFS_CGROUP2_MAGIC      0x63677270L

/* PID 1 FD-store capacity (READY + LISTEN + WATCHDOG) & RLIMIT_NOFILE target */
#define SOLARIS_FD_STORE_CAP   (ECHELON_MAX_SERVICES * 3)
#define SOLARIS_NOFILE_TARGET  8192UL
#define SOLARIS_NOFILE_FALLBK  4096UL
#define SHUTDOWN_DRAIN_MAX_MS  5000L
#define SHUTDOWN_KILL_DRAIN_MS 750L
#define SHUTDOWN_POLL_TICK_MS  50

/* Coldplug traversal bounds */
#define COLDPLUG_MAX_DEPTH     16
#define COLDPLUG_BUF_SIZE      2048
#define COLDPLUG_PATH_MAX      4096
#define NL_RCVBUF_CEILING      262144
#define DT_DIR_LINUX           4

/* Stage 3 omniash exit-code handoff protocol */
#define RESCUE_EXIT_RETRY_S1   0
#define RESCUE_EXIT_COLDPLUG   10
#define RESCUE_EXIT_STAY_S2    20
#define RESCUE_EXIT_REBOOT     30
#define RESCUE_EXIT_MISSING    127

/* epoll watch tags */
#define WATCH_TAG_TITAN_IPC    1u
#define WATCH_TAG_NETLINK      2u
#define WATCH_TAG_SPEECH_BUS   3u

/* C89-strict ABI layout for SYS_getdents64 */
struct linux_dirent64_c89 {
    unsigned char  d_ino[8];
    unsigned char  d_off[8];
    unsigned short d_reclen;
    unsigned char  d_type;
    char           d_name[1];
};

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
    int             hb_boot_acked;
    unsigned int    last_seq;
    const char     *fault_reason;
    int             fault_errno;
    int             shutdown_mode; /* 1 = poweroff, 2 = reboot */
    int             epoll_fd;
    int             sig_fd;
};

/* Static BSS buffers (Zero Heap Invariant [INV-02]) */
static unsigned char         g_alt_stack[16384];
static struct coldplug_frame g_cp_stack[COLDPLUG_MAX_DEPTH];
static char                  g_cp_path[COLDPLUG_PATH_MAX];
static char                  g_nl_buf[4096];
static char                  g_env_reason[128];
static char                  g_env_errno[64];
static omni_ctx_t            g_speech_ctx;

/* Supervised process & kernel interface tracking */
static pid_t g_titan_pid   = -1;
static int   g_titan_ipc   = -1;
static pid_t g_getty_pid   = -1;
static pid_t g_rescue_pid  = -1;
static int   g_watchdog_fd = -1;
static int   g_netlink_fd  = -1;

/* Static BSS SCM_RIGHTS FD-store (survives Titan SIGKILL across S1 recovery) */
struct solaris_fd_slot {
    uint32_t service_hash;
    uint32_t fd_kind;
    int      fd;
    int      in_use;
};

static struct solaris_fd_slot g_fd_store[SOLARIS_FD_STORE_CAP];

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
/* Zero-heap I/O, formatting, time, and CRC32 helpers                         */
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

static size_t int_to_str(int val, char *out, size_t out_size) {
    char tmp[16];
    int i;
    int neg;
    unsigned int uval;
    size_t len;

    if (out_size < 2) {
        return 0;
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
        len = out_size - 1;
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

static unsigned int crc32_compute(const unsigned char *data, size_t len) {
    unsigned int crc;
    size_t i;
    int b;

    crc = 0xFFFFFFFFu;
    for (i = 0; i < len; i++) {
        crc ^= (unsigned int)data[i];
        for (b = 0; b < 8; b++) {
            if (crc & 1u) {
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
        unused = write(g_watchdog_fd, &keepalive, 1);
        (void)unused;
    }
}

static void open_watchdog(void) {
    if (g_watchdog_fd < 0) {
        g_watchdog_fd = open("/dev/watchdog", O_WRONLY | O_CLOEXEC);
    }
}

/* -------------------------------------------------------------------------- */
/* Phase II: VFS Priming & Verification                                       */
/* -------------------------------------------------------------------------- */

static void write_solaris_banner(void) {
    ech_ui_style_t st;
    st = ech_detect_style(1);

    if (st.standalone) {
        char title[192];
        const char *c_gold = st.use_color ? ECH_GOLD   : "";
        const char *c_org  = st.use_color ? ECH_ORANGE : "";
        const char *c_dim  = st.use_color ? ECH_DIM    : "";
        const char *c_rst  = st.use_color ? ECH_RST    : "";

        ech_fmt_title_line(title, sizeof(title), &st,
                           "ECHELON /INIT — Solarus (C89 PID 1) + Titan (C++20)", 0);
        write_str(1, title);
        write_str(1, "\n");
        write_str(1, c_org);
        write_str(1, "  ------------------------------------------------------------\n");
        write_str(1, c_rst);
        write_str(1, c_gold);
        write_str(1, "  Metal Floor : ");
        write_str(1, c_rst);
        write_str(1, "Pure ANSI C89 (zero-heap HFSM, signalfd + epoll)\n");
        write_str(1, c_gold);
        write_str(1, "  Supervisor  : ");
        write_str(1, c_rst);
        write_str(1, "Titan C++20 DAG / A-B state.shm v2 / cgroup v2\n");
        write_str(1, c_dim);
        write_str(1, "  IPC Bus     : OMNI-SPEECH (AF_UNIX) // GPLv3\n");
        write_str(1, c_rst);
    } else {
        const char *c_hi  = st.use_color ? ECH_CYAN_BOLD : "";
        const char *c_dim = st.use_color ? ECH_CYAN_DIM  : "";
        const char *c_rst = st.use_color ? ECH_RST       : "";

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
        write_str(1, "    Clang LTO / PGO / BOLT\n");

        write_str(1, c_hi);
        write_str(1, "└─────┘");
        write_str(1, c_rst);
        write_str(1, "     GCC LTO / IPA-PTA / PGO\n");
    }
}

static void log_mount_progress(const char *target, int status) {
    ech_ui_style_t st;
    const char *c_arrow;
    const char *c_bold;
    const char *c_ok;
    const char *c_mnt;
    const char *c_fail;
    const char *c_rst;
    size_t len;
    size_t target_col;
    size_t i;

    st         = ech_detect_style(1);
    target_col = 38;
    c_bold     = st.use_color ? ECH_BOLD : "";
    c_rst      = st.use_color ? ECH_RST  : "";
    if (st.standalone) {
        c_arrow = st.use_color ? ECH_ORANGE      : "";
        c_ok    = st.use_color ? ECH_GOLD        : "";
        c_mnt   = st.use_color ? ECH_ORANGE      : "";
        c_fail  = st.use_color ? ECH_YELLOW_BOLD : "";
    } else {
        c_arrow = st.use_color ? ECH_CYAN_BOLD   : "";
        c_ok    = st.use_color ? ECH_GREEN_BOLD  : "";
        c_mnt   = st.use_color ? ECH_BLUE_BOLD   : "";
        c_fail  = st.use_color ? ECH_RED_BOLD    : "";
    }

    write_str(1, "  ");
    write_str(1, c_arrow);
    write_str(1, "-->");
    write_str(1, c_rst);
    write_str(1, " Mounting ");
    write_str(1, c_bold);
    write_str(1, target ? target : "");
    write_str(1, c_rst);
    write_str(1, " ");

    len = 15 + (target ? strlen(target) : 0);
    if (len < target_col) {
        for (i = 0; i < (target_col - len); i++) {
            write_str(1, ".");
        }
    }
    write_str(1, " ");

    if (status == 0) {
        write_str(1, c_ok);
        write_str(1, "[  OK  ]");
        write_str(1, c_rst);
        write_str(1, "\n");
    } else if (status == 1) {
        write_str(1, c_mnt);
        write_str(1, "[MOUNTED]");
        write_str(1, c_rst);
        write_str(1, "\n");
    } else {
        write_str(1, c_fail);
        write_str(1, "[ ! ] FAILED");
        write_str(1, c_rst);
        write_str(1, "\n");
    }
}

static int g_vfs_logged = 0;

static int mount_if_needed(const char *src, const char *target,
                           const char *fstype, unsigned long flags,
                           const char *data, long expected_magic) {
    struct statfs sfs;
    int status;
    int res;

    status = 0;
    res = 0;

    if (expected_magic != 0L && statfs(target, &sfs) == 0) {
        if ((long)sfs.f_type == expected_magic) {
            status = 1;
            res = 0;
        }
    }

    if (status == 0) {
        if (mount(src, target, fstype, flags, data) < 0) {
            if (errno != EBUSY) {
                status = -1;
                res = -1;
                write_str(2, "[Echelon /INIT] Warning: mount failed for ");
                write_str(2, target);
                write_str(2, "\n");
            } else {
                status = 1;
                res = 0;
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

    if (mount_if_needed("proc", "/proc", "proc",
                        MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL,
                        VFS_PROC_MAGIC) < 0 && is_pid1) {
        failures++;
    }
    if (mount_if_needed("sysfs", "/sys", "sysfs",
                        MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL,
                        VFS_SYSFS_MAGIC) < 0 && is_pid1) {
        failures++;
    }
    if (mount_if_needed("devtmpfs", "/dev", "devtmpfs",
                        MS_NOSUID, "mode=0755",
                        VFS_TMPFS_MAGIC) < 0 && is_pid1) {
        failures++;
    }

    mkdir("/dev/pts", 0755);
    mkdir("/dev/shm", 01777);
    mount_if_needed("devpts", "/dev/pts", "devpts", 0, "gid=5,mode=0620", 0L);
    mount_if_needed("tmpfs", "/dev/shm", "tmpfs", MS_NOSUID | MS_NODEV, NULL, VFS_TMPFS_MAGIC);

    /* Mount unified cgroup2 hierarchy (graceful if kernel lacks cgroup2 or unprivileged) */
    mkdir("/sys/fs/cgroup", 0755);
    mount_if_needed("cgroup2", "/sys/fs/cgroup", "cgroup2",
                    MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL, VFS_CGROUP2_MAGIC);
    mkdir("/sys/fs/cgroup/echelon", 0755);

    if (mount_if_needed("tmpfs", "/run", "tmpfs",
                        MS_NOSUID | MS_NODEV, "mode=0755",
                        VFS_TMPFS_MAGIC) < 0 && is_pid1) {
        failures++;
    }

    /* PF-02 resilience: if /run is already mounted read-only (EROFS), overlay a writable tmpfs */
    if (access("/run", W_OK) != 0 && errno == EROFS) {
        write_str(2, "[ ! ] [Echelon /INIT] /run is read-only (EROFS) -- mounting fallback tmpfs\n");
        if (mount("tmpfs", "/run", "tmpfs",
                  MS_NOSUID | MS_NODEV, "mode=0755") == 0 ||
            mount(NULL, "/run", NULL,
                  MS_REMOUNT | MS_NOSUID | MS_NODEV, "mode=0755") == 0) {
            write_str(2, "  --> Fallback /run tmpfs ........... [MOUNTED]\n");
        } else {
            write_str(2, "[ ! ] [Echelon /INIT] Fallback tmpfs on /run denied (continuing degraded)\n");
        }
    }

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

    /* Pre-create A/B ping-pong state.shm backing file without clobbering live state */
    {
        int shm_fd;
        struct stat st;
        shm_fd = open(ECHELON_SHM_PATH, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (shm_fd >= 0) {
            if (fstat(shm_fd, &st) == 0 && (size_t)st.st_size < sizeof(echelon_shm_table_t)) {
                if (ftruncate(shm_fd, (off_t)sizeof(echelon_shm_table_t)) < 0) {
                    /* Best-effort in unprivileged test mode */
                }
            }
            close(shm_fd);
        }
    }

    return (failures == 0) ? 0 : -1;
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
        n = recv(g_netlink_fd, g_nl_buf, sizeof(g_nl_buf) - 1, MSG_DONTWAIT);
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
        unused = write(fd, "add\n", 4);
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
        struct linux_dirent64_c89 *ent;
        const char *name;
        size_t name_len;
        size_t new_len;

        fr = &g_cp_stack[depth];

        if (fr->buf_pos >= fr->buf_len) {
            long nread;
            nread = syscall(SYS_getdents64, fr->fd, fr->buf, sizeof(fr->buf));
            if (nread <= 0) {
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

        ent = (struct linux_dirent64_c89 *)(fr->buf + fr->buf_pos);
        fr->buf_pos += (int)ent->d_reclen;
        name = ent->d_name;

        if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) {
            continue;
        }

        name_len = strlen(name);
        if (fr->path_len + 1 + name_len + 1 >= COLDPLUG_PATH_MAX) {
            continue;
        }

        g_cp_path[fr->path_len] = '/';
        memcpy(g_cp_path + fr->path_len + 1, name, name_len + 1);
        new_len = fr->path_len + 1 + name_len;

        if (strcmp(name, "uevent") == 0) {
            trigger_uevent_file(g_cp_path);
        } else if (ent->d_type == DT_DIR_LINUX && (depth + 1) < COLDPLUG_MAX_DEPTH) {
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
    chmod("/dev/null", 0666);
    chmod("/dev/zero", 0666);
    chmod("/dev/console", 0600);
    symlink("/proc/self/fd", "/dev/fd");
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
/* Crash-loop circuit breaker (5 crashes within 30s)                          */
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

/* -------------------------------------------------------------------------- */
/* Process & hardware helpers                                                 */
/* -------------------------------------------------------------------------- */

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
        waitpid(g_titan_pid, NULL, 0);
        g_titan_pid = -1;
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

        close(sv[0]);
        if (g_watchdog_fd >= 0) close(g_watchdog_fd);
        if (g_netlink_fd >= 0)  close(g_netlink_fd);
        if (g_speech_ctx.fd >= 0) close(g_speech_ctx.fd);
        if (sm != NULL) {
            omni_loop_fini(sm->epoll_fd, sm->sig_fd);
        }

        setpgid(0, 0);

        sigemptyset(&empty_mask);
        sigprocmask(SIG_SETMASK, &empty_mask, NULL);

        _exit(omni_titan_daemon(sv[1], recover_mode));
    }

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
    struct sockaddr_in *sin;

    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        return;
    }

    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, "lo", IFNAMSIZ - 1);

    sin = (struct sockaddr_in *)&ifr.ifr_addr;
    sin->sin_family = AF_INET;
    sin->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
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

static pid_t spawn_rescue_shell(const char *reason, int err_code) {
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
        strncpy(g_env_reason + rlen, reason, sizeof(g_env_reason) - rlen - 1);
        g_env_reason[sizeof(g_env_reason) - 1] = '\0';
    }

    strcpy(g_env_errno, "ECHELON_FAULT_ERRNO=");
    int_to_str(err_code, g_env_errno + strlen(g_env_errno),
               sizeof(g_env_errno) - strlen(g_env_errno));

    envp[0] = "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
    envp[1] = g_env_reason;
    envp[2] = g_env_errno;
    envp[3] = NULL;

    cfd = open("/dev/console", O_RDWR | O_CLOEXEC);
    if (cfd >= 0) {
        reset_console_termios(cfd);
        close(cfd);
    }

    write_str(2, "\n[Echelon /INIT] STAGE 3 RESCUE TRAP: ");
    write_str(2, reason ? reason : "unknown");
    write_str(2, " (errno=");
    write_int(2, err_code);
    write_str(2, ")\n");

    pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        sigset_t empty_mask;
        int tty;

        setsid();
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

        signal(SIGPIPE, SIG_DFL);
        sigemptyset(&empty_mask);
        sigprocmask(SIG_SETMASK, &empty_mask, NULL);

        execve(argv_ash[0], argv_ash, envp);
        execve(argv_sh[0], argv_sh, envp);
        _exit(RESCUE_EXIT_MISSING);
    }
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
        sm->state_enter_ms = sm->now_ms;
        if (g_titan_pid <= 0) {
            sm->last_hb_ms = sm->now_ms;
            sm->hb_boot_acked = 0;
            sm->last_seq = 0u;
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
        write_str(2, "[HFSM] -> SUPER_ACTIVE_CYCLE :: SUB_S1_SOFT_QUARANTINE\n");
        speech_emit_stage(sm, "SUB_S1_SOFT_QUARANTINE");
        sm->state_enter_ms = sm->now_ms;
        kill_titan_group(sm);
        verify_and_mount_vfs(sm->is_pid1);
        unlink("/run/echelon/titan.sock");
        sm->last_hb_ms    = sm->now_ms;
        sm->hb_boot_acked = 0;
        sm->last_seq      = 0u;
        if (spawn_upper_echelon(sm, 1) < 0) {
            sm->fault_reason = "Stage 1 Titan respawn failed";
            sm->fault_errno  = errno;
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S2_DEGRADED_FLOOR);
        }
        return 1;
    }
    if (ev == EV_TICK) {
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
    (void)arg;
    if (ev == EV_EXIT) {
        kill_titan_group(sm);
        return 1;
    }
    if (ev == EV_HB_VALID) {
        sm->last_hb_ms = sm->now_ms;
        return 1;
    }
    if (ev == EV_TICK) {
        long limit;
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
        sm->state_enter_ms = sm->now_ms;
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
    if (ev == EV_GETTY_EXIT) {
        if (arg == RESCUE_EXIT_MISSING) {
            sm->fault_reason = "Stage 2 getty binary missing";
            sm->fault_errno  = ENOENT;
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S3_RESCUE_TRAP);
        } else {
            g_getty_pid = spawn_degraded_getty();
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
        g_rescue_pid = spawn_rescue_shell(sm->fault_reason, sm->fault_errno);
        if (g_rescue_pid < 0) {
            hfsm_transition(sm, SUPER_FALLBACK_LADDER, SUB_S4_SURVIVAL_HALT);
        }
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

    if (signo == (unsigned int)SIGTERM || signo == (unsigned int)SIGUSR1) {
        hfsm_dispatch(sm, EV_SHUTDOWN, 1);
        return (sm->super == SUPER_SHUTDOWN) ? 1 : 0;
    }
    if (signo == (unsigned int)SIGINT) {
        hfsm_dispatch(sm, EV_SHUTDOWN, 2);
        return (sm->super == SUPER_SHUTDOWN) ? 1 : 0;
    }
    if (signo == (unsigned int)SIGUSR2) {
        hfsm_dispatch(sm, EV_TITAN_FAULT, 0);
        return 0;
    }
    if (signo == (unsigned int)SIGSEGV ||
        signo == (unsigned int)SIGILL  ||
        signo == (unsigned int)SIGFPE  ||
        signo == (unsigned int)SIGBUS) {
        hfsm_dispatch(sm, EV_FATAL_SIG, (int)signo);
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

/* -------------------------------------------------------------------------- */
/* PID 1 SCM_RIGHTS FD-Store & RLIMIT_NOFILE Helpers                          */
/* -------------------------------------------------------------------------- */

static void fd_store_init(void) {
    int i;
    for (i = 0; i < SOLARIS_FD_STORE_CAP; i++) {
        g_fd_store[i].service_hash = 0u;
        g_fd_store[i].fd_kind      = 0u;
        g_fd_store[i].fd           = -1;
        g_fd_store[i].in_use       = 0;
    }
}

static int fd_store_put(uint32_t service_hash, uint32_t fd_kind, int fd) {
    int i;
    int free_idx;
    int fd_flags;

    if (fd < 0) {
        return -EINVAL;
    }
    /* Belt-and-suspenders FD_CLOEXEC on top of MSG_CMSG_CLOEXEC */
    fd_flags = fcntl(fd, F_GETFD, 0);
    if (fd_flags >= 0) {
        (void)fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
    }
    free_idx = -1;
    for (i = 0; i < SOLARIS_FD_STORE_CAP; i++) {
        if (g_fd_store[i].in_use &&
            g_fd_store[i].service_hash == service_hash &&
            g_fd_store[i].fd_kind == fd_kind) {
            if (g_fd_store[i].fd >= 0) {
                close(g_fd_store[i].fd);
            }
            g_fd_store[i].fd = fd;
            return 0;
        }
        if (!g_fd_store[i].in_use && free_idx < 0) {
            free_idx = i;
        }
    }
    if (free_idx < 0) {
        close(fd);
        return -ENOSPC;
    }
    g_fd_store[free_idx].service_hash = service_hash;
    g_fd_store[free_idx].fd_kind      = fd_kind;
    g_fd_store[free_idx].fd           = fd;
    g_fd_store[free_idx].in_use       = 1;
    return 0;
}

static int fd_store_get(uint32_t service_hash, uint32_t fd_kind) {
    int i;
    for (i = 0; i < SOLARIS_FD_STORE_CAP; i++) {
        if (g_fd_store[i].in_use &&
            g_fd_store[i].service_hash == service_hash &&
            g_fd_store[i].fd_kind == fd_kind) {
            return g_fd_store[i].fd;
        }
    }
    return -1;
}

static void fd_store_drop(uint32_t service_hash, uint32_t fd_kind) {
    int i;
    for (i = 0; i < SOLARIS_FD_STORE_CAP; i++) {
        if (g_fd_store[i].in_use &&
            g_fd_store[i].service_hash == service_hash &&
            (fd_kind == 0u || g_fd_store[i].fd_kind == fd_kind)) {
            if (g_fd_store[i].fd >= 0) {
                close(g_fd_store[i].fd);
            }
            g_fd_store[i].fd     = -1;
            g_fd_store[i].in_use = 0;
        }
    }
}

static void fd_store_close_all(void) {
    int i;
    for (i = 0; i < SOLARIS_FD_STORE_CAP; i++) {
        if (g_fd_store[i].in_use) {
            if (g_fd_store[i].fd >= 0) {
                close(g_fd_store[i].fd);
            }
            g_fd_store[i].fd     = -1;
            g_fd_store[i].in_use = 0;
        }
    }
}

static void send_fd_reply(int sock_fd, const echelon_fd_msg_t *reply, int fd_to_send) {
    struct msghdr msg;
    struct iovec iov;
    unsigned char cmsg_buf[CMSG_SPACE(sizeof(int))];

    if (sock_fd < 0 || reply == NULL) {
        return;
    }
    memset(&msg, 0, sizeof(msg));
    memset(cmsg_buf, 0, sizeof(cmsg_buf));

    iov.iov_base = (void *)reply;
    iov.iov_len  = sizeof(*reply);
    msg.msg_iov    = &iov;
    msg.msg_iovlen = 1;

    if (fd_to_send >= 0) {
        struct cmsghdr *cmsg;
        msg.msg_control    = cmsg_buf;
        msg.msg_controllen = sizeof(cmsg_buf);
        cmsg = CMSG_FIRSTHDR(&msg);
        if (cmsg != NULL) {
            cmsg->cmsg_level = SOL_SOCKET;
            cmsg->cmsg_type  = SCM_RIGHTS;
            cmsg->cmsg_len   = CMSG_LEN(sizeof(int));
            memcpy(CMSG_DATA(cmsg), &fd_to_send, sizeof(int));
        }
    }

    (void)sendmsg(sock_fd, &msg, MSG_NOSIGNAL | MSG_DONTWAIT);
}

/* Guardrail #2: Raise RLIMIT_NOFILE in PID 1 so SCM_RIGHTS FD-store never hits EMFILE */
static void solaris_bump_rlimit_nofile(void) {
    struct rlimit rl;

    rl.rlim_cur = (rlim_t)SOLARIS_NOFILE_TARGET;
    rl.rlim_max = (rlim_t)SOLARIS_NOFILE_TARGET;
    if (setrlimit(RLIMIT_NOFILE, &rl) == 0) {
        return;
    }

    rl.rlim_cur = (rlim_t)SOLARIS_NOFILE_FALLBK;
    rl.rlim_max = (rlim_t)SOLARIS_NOFILE_FALLBK;
    if (setrlimit(RLIMIT_NOFILE, &rl) == 0) {
        return;
    }

    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < rl.rlim_max) {
        rl.rlim_cur = rl.rlim_max;
        setrlimit(RLIMIT_NOFILE, &rl);
    }
}

static void handle_titan_ipc_ready(struct solaris_hfsm *sm, unsigned int revents) {
    unsigned char raw_buf[32];
    int rx_fds[2];
    size_t fd_cap;
    int n;

    if (g_titan_ipc < 0) {
        return;
    }

    if (revents & (EPOLLHUP | EPOLLERR)) {
        hfsm_dispatch(sm, EV_TITAN_FAULT, EPIPE);
        return;
    }

    rx_fds[0] = -1;
    rx_fds[1] = -1;
    fd_cap    = 1u;
    n = omni_recv_seqpacket_guarded(g_titan_ipc, raw_buf, sizeof(raw_buf),
                                    1, 1, rx_fds, &fd_cap);
    if (n == (int)sizeof(struct echelon_heartbeat)) {
        struct echelon_heartbeat hb;
        unsigned int expected_crc;

        if (fd_cap > 0u && rx_fds[0] >= 0) {
            close(rx_fds[0]);
        }
        memcpy(&hb, raw_buf, sizeof(hb));
        expected_crc = crc32_compute((const unsigned char *)&hb, 12);

        if (hb.magic == ECHELON_HB_MAGIC &&
            hb.crc32 == expected_crc &&
            hb.seq > sm->last_seq) {
            sm->last_seq = hb.seq;
            if (hb.flags & 1u) {
                sm->hb_boot_acked = 1;
            }
            hfsm_dispatch(sm, EV_HB_VALID, (int)hb.flags);
        } else {
            write_str(2, "[Echelon /INIT] Heartbeat CRC/magic corruption!\n");
            hfsm_dispatch(sm, EV_TITAN_FAULT, EBADMSG);
        }
    } else if (n == (int)sizeof(echelon_fd_msg_t)) {
        echelon_fd_msg_t fmsg;
        memcpy(&fmsg, raw_buf, sizeof(fmsg));

        if (fmsg.magic != ECHELON_FD_MSG_MAGIC) {
            if (fd_cap > 0u && rx_fds[0] >= 0) {
                close(rx_fds[0]);
            }
            return;
        }

        if (fmsg.op == ECHELON_FD_OP_STORE) {
            if (fd_cap > 0u && rx_fds[0] >= 0) {
                (void)fd_store_put(fmsg.service_hash, fmsg.fd_kind, rx_fds[0]);
            }
        } else if (fmsg.op == ECHELON_FD_OP_RESTORE) {
            echelon_fd_msg_t reply;
            int stored_fd;

            if (fd_cap > 0u && rx_fds[0] >= 0) {
                close(rx_fds[0]);
            }
            stored_fd = fd_store_get(fmsg.service_hash, fmsg.fd_kind);
            memset(&reply, 0, sizeof(reply));
            reply.magic        = ECHELON_FD_MSG_MAGIC;
            reply.op           = ECHELON_FD_OP_RESTORE_REPLY;
            reply.service_hash = fmsg.service_hash;
            reply.fd_kind      = fmsg.fd_kind;
            reply.status       = (stored_fd >= 0) ? 0 : -ENOENT;
            send_fd_reply(g_titan_ipc, &reply, stored_fd);
        } else if (fmsg.op == ECHELON_FD_OP_DROP) {
            if (fd_cap > 0u && rx_fds[0] >= 0) {
                close(rx_fds[0]);
            }
            fd_store_drop(fmsg.service_hash, fmsg.fd_kind);
        } else if (fd_cap > 0u && rx_fds[0] >= 0) {
            close(rx_fds[0]);
        }
    } else if (n == 0 || (n < 0 && n != -EAGAIN && n != -EWOULDBLOCK && n != -EINTR)) {
        if (fd_cap > 0u && rx_fds[0] >= 0) {
            close(rx_fds[0]);
        }
        hfsm_dispatch(sm, EV_TITAN_FAULT, EPIPE);
    } else if (fd_cap > 0u && rx_fds[0] >= 0) {
        close(rx_fds[0]);
    }
}

static int loop_on_fd_ready(void *ctx, int fd, unsigned int revents, uint32_t tag) {
    struct solaris_hfsm *sm;
    (void)fd;

    sm = (struct solaris_hfsm *)ctx;
    if (sm == NULL) {
        return 0;
    }

    if (tag == WATCH_TAG_TITAN_IPC) {
        handle_titan_ipc_ready(sm, revents);
    } else if (tag == WATCH_TAG_NETLINK) {
        if (revents & EPOLLIN) {
            drain_netlink_uevents();
        }
    } else if (tag == WATCH_TAG_SPEECH_BUS) {
        if (revents & (EPOLLIN | EPOLLHUP | EPOLLERR)) {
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
    struct solaris_hfsm sm;
    omni_loop_hooks_t hooks;
    const int watched_sigs[8] = {
        SIGCHLD, SIGTERM, SIGINT, SIGUSR1, SIGUSR2, SIGSEGV, SIGILL, SIGFPE
    };

    (void)argc;
    (void)argv;

    memset(&sm, 0, sizeof(sm));
    memset(&g_speech_ctx, 0, sizeof(g_speech_ctx));
    fd_store_init();
    solaris_bump_rlimit_nofile();
    g_speech_ctx.fd = -1;
    sm.epoll_fd     = -1;
    sm.sig_fd       = -1;
    sm.is_pid1      = (getpid() == 1);

    umask(0022);
    signal(SIGPIPE, SIG_IGN);

    write_solaris_banner();
    write_str(1, "[Echelon /INIT] Pure C89 Metal Floor HFSM online.\n");

    ss.ss_sp    = g_alt_stack;
    ss.ss_size  = sizeof(g_alt_stack);
    ss.ss_flags = 0;
    sigaltstack(&ss, NULL);

    if (omni_loop_init(&sm.epoll_fd, &sm.sig_fd,
                       watched_sigs, sizeof(watched_sigs) / sizeof(watched_sigs[0])) < 0) {
        write_str(2, "[Echelon /INIT] Fatal: omni_loop_init() failed\n");
        return 1;
    }

    /* Phase II & III: VFS + Device Lifecycle */
    sm.now_ms = monotonic_ms();
    if (verify_and_mount_vfs(sm.is_pid1) < 0 && sm.is_pid1) {
        sm.fault_reason = "Phase II VFS mount failure";
        sm.fault_errno  = errno;
        hfsm_transition(&sm, SUPER_FALLBACK_LADDER, SUB_S3_RESCUE_TRAP);
    } else {
        if (sm.is_pid1) {
            open_netlink_uevent();
            coldplug_enumerate_devices(sm.is_pid1);
            open_watchdog();
            if (g_netlink_fd >= 0) {
                omni_loop_watch_add(sm.epoll_fd, g_netlink_fd,
                                    EPOLLIN, WATCH_TAG_NETLINK);
            }
        } else {
            write_str(1, "[Echelon /INIT] Running in non-PID 1 test mode.\n");
        }
        {
            ech_ui_style_t bst;
            bst = ech_detect_style(1);
            if (bst.standalone) {
                char foot[160];
                ech_fmt_nominal_footer(foot, sizeof(foot), &bst,
                                       "Stage 0 Metal Floor nominal; handing off to Titan");
                write_str(1, foot);
                write_str(1, "\n");
            }
        }
        hfsm_transition(&sm, SUPER_ACTIVE_CYCLE, SUB_S0_NOMINAL);
    }

    memset(&hooks, 0, sizeof(hooks));
    hooks.ctx           = &sm;
    hooks.on_signal     = loop_on_signal;
    hooks.on_child_exit = loop_on_child_exit;
    hooks.on_fd_ready   = loop_on_fd_ready;
    hooks.on_tick       = loop_on_tick;

    if (sm.super != SUPER_SHUTDOWN) {
        omni_loop_run(sm.epoll_fd, sm.sig_fd, POLL_TICK_MS, &hooks);
    }

    /* Clean shutdown sequence */
    write_str(1, "[Echelon /INIT] Shutdown requested. Stopping services...\n");

    speech_disconnect_clean(&sm);

    if (g_titan_pid > 0) {
        kill(-g_titan_pid, SIGTERM);
    }
    if (g_titan_ipc >= 0) {
        omni_loop_watch_del(sm.epoll_fd, g_titan_ipc);
        close(g_titan_ipc);
        g_titan_ipc = -1;
    }
    if (g_netlink_fd >= 0) {
        omni_loop_watch_del(sm.epoll_fd, g_netlink_fd);
        close(g_netlink_fd);
        g_netlink_fd = -1;
    }

    unlink("/run/echelon/titan.sock");
    unlink("/run/omnivault/speech.sock");
    fd_store_close_all();

    if (sm.is_pid1) {
        long deadline_ms;
        int all_reaped;
        struct epoll_event drain_ev[8];

        kill(-1, SIGTERM);
        /* Wake SIGSTOP/SIGTSTP processes so they handle SIGTERM instead of stalling */
        kill(-1, SIGCONT);
        deadline_ms = monotonic_ms() + SHUTDOWN_DRAIN_MAX_MS;
        all_reaped  = 0;

        /* Event-driven Stage D drain: exits immediately once all children exit */
        while (monotonic_ms() < deadline_ms) {
            pid_t rpid;
            int st;
            int nfds;

            for (;;) {
                st   = 0;
                rpid = waitpid(-1, &st, WNOHANG);
                if (rpid > 0) {
                    continue;
                }
                if (rpid < 0 && errno == ECHILD) {
                    all_reaped = 1;
                }
                break;
            }
            if (all_reaped) {
                break;
            }

            if (sm.epoll_fd >= 0) {
                nfds = epoll_wait(sm.epoll_fd, drain_ev, 8, SHUTDOWN_POLL_TICK_MS);
                if (nfds > 0 && sm.sig_fd >= 0) {
                    unsigned char sig_discard[128];
                    while (read(sm.sig_fd, sig_discard, sizeof(sig_discard)) > 0) {
                        /* Drain signalfd readability */
                    }
                }
            } else {
                struct timespec ts;
                ts.tv_sec  = 0;
                ts.tv_nsec = (long)SHUTDOWN_POLL_TICK_MS * 1000000L;
                nanosleep(&ts, NULL);
            }
        }

        if (!all_reaped) {
            long kill_deadline_ms;
            kill(-1, SIGKILL);
            /* Bounded post-SIGKILL reap window so D-state processes never block reboot */
            kill_deadline_ms = monotonic_ms() + SHUTDOWN_KILL_DRAIN_MS;
            while (monotonic_ms() < kill_deadline_ms) {
                pid_t rpid;
                int st;
                int done;

                done = 0;
                for (;;) {
                    st   = 0;
                    rpid = waitpid(-1, &st, WNOHANG);
                    if (rpid > 0) {
                        continue;
                    }
                    if (rpid < 0 && errno == ECHILD) {
                        done = 1;
                    }
                    break;
                }
                if (done) {
                    break;
                }
                if (sm.epoll_fd >= 0) {
                    (void)epoll_wait(sm.epoll_fd, drain_ev, 8, SHUTDOWN_POLL_TICK_MS);
                } else {
                    struct timespec ts;
                    ts.tv_sec  = 0;
                    ts.tv_nsec = (long)SHUTDOWN_POLL_TICK_MS * 1000000L;
                    nanosleep(&ts, NULL);
                }
            }
        }

        omni_loop_fini(sm.epoll_fd, sm.sig_fd);
        sm.epoll_fd = -1;
        sm.sig_fd   = -1;

        sync();
        mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL);

        {
            int rrc;
            if (sm.shutdown_mode == 2) {
                rrc = reboot(RB_AUTOBOOT);
            } else {
                rrc = reboot(RB_POWER_OFF);
            }
            /* Unprivileged PID namespace / container: clean exit after Stage D drain */
            if (rrc < 0 && errno == EPERM) {
                return 0;
            }
        }

        for (;;) {
            pause();
        }
    }

    omni_loop_fini(sm.epoll_fd, sm.sig_fd);
    sm.epoll_fd = -1;
    sm.sig_fd   = -1;

    if (g_titan_pid > 0) {
        waitpid(g_titan_pid, NULL, 0);
    }
    return 0;
}
