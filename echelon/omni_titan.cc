/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 2: Zero-Heap C++20 Service Supervisor ("Titan" / echelond / echctl)
 *
 * - Filename:    omni_titan.cc
 * - Layer Tier:  Tier 2 (Upper Echelon Service Manager — Isolated from PID 1)
 * - Language:    C++20 (-std=c++20 -fno-exceptions -fno-rtti, Zero Heap)
 * - Description: Static-pool DAG supervisor unified with Layer 0 utility_config,
 *                utility_state, and utility_antimatter; bounded parallel pre-spawn
 *                worker pool; Kahn's cycle detection + wave firing; cgroup2
 *                containment (memory.max, cpu.max, pids.max) & recycling;
 *                listen_socket= pre-binding; per-service watchdog_ms= / watchdog_fd=
 *                active liveness & self-healing; A/B ping-pong state.shm v2
 *                recovery with post-pidfd_open() ownership checks; SCM_RIGHTS
 *                FD-store handoff with Solarus; and echctl (list/status/hud/
 *                pulse/blame/tree/start/stop/restart/reload).
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string_view>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

extern "C" {
#include "omni_spawn.h"
#include "omni_event_loop.h"
#include "omni_echelon_shm.h"
#include "omni_echelon_branding.h"
#include "utility_config.h"
#include "utility_state.h"
#include "utility_antimatter.h"
}

namespace echelon {

static constexpr int MAX_SERVICES        = ECHELON_MAX_SERVICES; /* 256 */
static constexpr int MAX_DEPS            = 8;
static constexpr int MAX_DEPENDENTS      = 32;
static constexpr int MAX_ARGS            = 16;
static constexpr int MAX_PATH_LEN        = 256;
static constexpr int MAX_EXEC_LEN        = 256;
static constexpr int MAX_LIMIT_LEN       = 32;
static constexpr int MAX_LISTEN_LEN      = 128;
static constexpr int MAX_PREP_WORKERS    = 4;
static constexpr int TITAN_MAX_EVENTS    = 64;
static constexpr int DEFAULT_PULSE_SEC   = 120;

static constexpr uint32_t ECHELON_HB_MAGIC = 0x45434842u; /* "ECHB" */
static constexpr const char *CTL_SOCK_PATH = "/run/echelon/titan.sock";
static constexpr const char *ETC_SVC_DIR   = "/etc/echelon/services";
static constexpr const char *RUN_SVC_DIR   = "/run/echelon/services";
static constexpr const char *CGROUP_ROOT   = "/sys/fs/cgroup/echelon";

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif

enum class ServiceType : uint8_t {
    Longrun = 0,
    Oneshot = 1
};

enum class RestartPolicy : uint8_t {
    Always    = 0,
    OnFailure = 1,
    Never     = 2
};

/* Layer 0 utility_state FSM events for every supervised service */
enum SvcFsmEvent : int {
    SVC_EV_LAUNCH        = 1,
    SVC_EV_READY         = 2,
    SVC_EV_EXIT_OK       = 3,
    SVC_EV_CRASH         = 4,
    SVC_EV_BACKOFF_RETRY = 5,
    SVC_EV_RELOAD        = 6,
    SVC_EV_RELOAD_DONE   = 7,
    SVC_EV_STOP          = 8,
    SVC_EV_STOPPED       = 9,
    SVC_EV_CYCLE_FAIL    = 10
};

static const utility_sm_rule_t kServiceFsmRules[] = {
    { (int)ECHELON_SVC_STOPPED,   SVC_EV_LAUNCH,        (int)ECHELON_SVC_STARTING,  nullptr },
    { (int)ECHELON_SVC_FAILED,    SVC_EV_LAUNCH,        (int)ECHELON_SVC_STARTING,  nullptr },
    { (int)ECHELON_SVC_BACKOFF,   SVC_EV_BACKOFF_RETRY, (int)ECHELON_SVC_STARTING,  nullptr },
    { (int)ECHELON_SVC_BACKOFF,   SVC_EV_LAUNCH,        (int)ECHELON_SVC_STARTING,  nullptr },
    { (int)ECHELON_SVC_STARTING,  SVC_EV_READY,         (int)ECHELON_SVC_READY,     nullptr },
    { (int)ECHELON_SVC_STARTING,  SVC_EV_EXIT_OK,       (int)ECHELON_SVC_STOPPED,   nullptr },
    { (int)ECHELON_SVC_STARTING,  SVC_EV_CRASH,         (int)ECHELON_SVC_BACKOFF,   nullptr },
    { (int)ECHELON_SVC_READY,     SVC_EV_RELOAD,        (int)ECHELON_SVC_RELOADING, nullptr },
    { (int)ECHELON_SVC_RELOADING, SVC_EV_RELOAD_DONE,   (int)ECHELON_SVC_READY,     nullptr },
    { (int)ECHELON_SVC_READY,     SVC_EV_EXIT_OK,       (int)ECHELON_SVC_STOPPED,   nullptr },
    { (int)ECHELON_SVC_READY,     SVC_EV_CRASH,         (int)ECHELON_SVC_BACKOFF,   nullptr },
    { (int)ECHELON_SVC_RELOADING, SVC_EV_CRASH,         (int)ECHELON_SVC_BACKOFF,   nullptr },
    { (int)ECHELON_SVC_STARTING,  SVC_EV_STOP,          (int)ECHELON_SVC_STOPPING,  nullptr },
    { (int)ECHELON_SVC_READY,     SVC_EV_STOP,          (int)ECHELON_SVC_STOPPING,  nullptr },
    { (int)ECHELON_SVC_RELOADING, SVC_EV_STOP,          (int)ECHELON_SVC_STOPPING,  nullptr },
    { (int)ECHELON_SVC_BACKOFF,   SVC_EV_STOP,          (int)ECHELON_SVC_STOPPED,   nullptr },
    { (int)ECHELON_SVC_STOPPING,  SVC_EV_STOPPED,       (int)ECHELON_SVC_STOPPED,   nullptr },
    { UTILITY_SM_ANY_STATE,       SVC_EV_CYCLE_FAIL,    (int)ECHELON_SVC_FAILED,    nullptr }
};

/* Fixed 16-byte heartbeat frame (matches omni_solaris.c struct echelon_heartbeat) */
struct HeartbeatFrame {
    uint32_t magic;
    uint32_t seq;
    uint32_t flags;
    uint32_t crc32;
};
static_assert(sizeof(HeartbeatFrame) == 16, "HeartbeatFrame must be 16 bytes");

/* Control plane wire protocol (echctl / service <-> echelond) */
enum class ControlOp : uint32_t {
    List    = 1,
    Start   = 2,
    Stop    = 3,
    Status  = 4,
    Restart = 5,
    Reload  = 6,
    Blame   = 7,
    Tree    = 8
};

enum ControlUiFlags : uint32_t {
    CTL_UI_TTY        = 1u << 0,
    CTL_UI_COLOR      = 1u << 1,
    CTL_UI_UTF8       = 1u << 2,
    CTL_UI_STANDALONE = 1u << 3
};

struct ControlRequest {
    uint32_t  magic; /* 0x45434843 "ECHC" */
    ControlOp op;
    uint32_t  ui_flags;
    char      target[ECHELON_NAME_MAX];
};

static constexpr uint32_t CTL_MAGIC = 0x45434843u;

struct ServiceSlot {
    bool          in_use;
    char          name[ECHELON_NAME_MAX];
    char          exec_cmd[MAX_EXEC_LEN];
    char          etc_path[MAX_PATH_LEN];
    char          run_path[MAX_PATH_LEN];
    char          cgroup_dir[MAX_PATH_LEN];
    char          memory_max[MAX_LIMIT_LEN];
    char          cpu_max[MAX_LIMIT_LEN];
    char          pids_max[MAX_LIMIT_LEN];
    char          listen_socket[MAX_LISTEN_LEN];
    ServiceType   type;
    RestartPolicy restart_policy;
    int           ready_fd_target;    /* -1 = none, >= 3 = target child FD */
    uint32_t      watchdog_ms;        /* 0 = disabled, > 0 = deadline ms   */
    int           watchdog_fd_target; /* -1 = auto when watchdog_ms > 0    */

    /* Dependency names parsed from after= */
    char          after_names[MAX_DEPS][ECHELON_NAME_MAX];
    int           after_count;

    /* Resolved DAG adjacency (indices into nodes_[]) */
    int           deps[MAX_DEPS];
    int           dep_count;
    int           dependents[MAX_DEPENDENTS];
    int           dependent_count;
    int           unmet_deps;
    int           dag_wave;
    bool          in_cycle;

    /* Pre-spawn ELF architecture validation result */
    bool          elf_checked;
    bool          elf_valid;

    /* Runtime state driven by Layer 0 utility_sm_t */
    utility_sm_t  sm;
    pid_t         pid;
    uint64_t      start_ticks;
    int           pidfd;
    int           ready_pipe_read;
    int           watchdog_pipe_read;
    int           listen_fd;
    uint32_t      cgroup_gen;
    uint32_t      restart_count;
    int64_t       next_retry_ms;
    uint64_t      launch_ms;
    uint64_t      ready_ms;
    uint64_t      last_wd_ms;
    uint32_t      health_flags;
    bool          manual_stop;
    bool          restart_pending;
    bool          oneshot_done;
};

/* Tag encoding for epoll u64 data */
static constexpr uint64_t TAG_KIND_SHIFT = 56;
static constexpr uint64_t TAG_MASK       = (1ULL << 56) - 1ULL;

enum EpollTagKind : uint64_t {
    TAG_CTL_LISTEN    = 1,
    TAG_HEARTBEAT     = 2,
    TAG_PIDFD         = 3,
    TAG_READY_PIPE    = 4,
    TAG_WATCHDOG_PIPE = 5
};

static inline uint64_t make_epoll_tag(EpollTagKind kind, int idx) {
    return (static_cast<uint64_t>(kind) << TAG_KIND_SHIFT) |
           (static_cast<uint64_t>(idx) & TAG_MASK);
}

static inline EpollTagKind get_tag_kind(uint64_t data) {
    return static_cast<EpollTagKind>(data >> TAG_KIND_SHIFT);
}

static inline int get_tag_index(uint64_t data) {
    return static_cast<int>(data & TAG_MASK);
}

/* ==========================================================================
 * Zero-Heap Formatting & Raw I/O Helpers
 * ========================================================================== */

static void copy_cstr(char *dst, size_t dst_sz, std::string_view src) {
    if (!dst || dst_sz == 0) {
        return;
    }
    size_t n = src.size();
    if (n >= dst_sz) {
        n = dst_sz - 1;
    }
    if (n > 0) {
        memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

static size_t append_sv(char *buf, size_t cap, size_t pos, std::string_view sv) {
    if (pos >= cap) {
        return pos;
    }
    size_t avail = cap - pos - 1;
    size_t n = sv.size() < avail ? sv.size() : avail;
    if (n > 0) {
        memcpy(buf + pos, sv.data(), n);
        pos += n;
    }
    if (pos < cap) {
        buf[pos] = '\0';
    }
    return pos;
}

static size_t append_pad(char *buf, size_t cap, size_t pos, char ch, size_t count) {
    for (size_t i = 0; i < count && pos + 1 < cap; ++i) {
        buf[pos++] = ch;
    }
    if (cap > 0) {
        buf[pos < cap ? pos : cap - 1] = '\0';
    }
    return pos;
}

static size_t append_padded_sv(char *buf, size_t cap, size_t pos, std::string_view sv, size_t width) {
    size_t n = sv.size() > width ? width : sv.size();
    pos = append_sv(buf, cap, pos, sv.substr(0, n));
    if (n < width) {
        pos = append_pad(buf, cap, pos, ' ', width - n);
    }
    return pos;
}

static size_t append_int(char *buf, size_t cap, size_t pos, long long v) {
    char tmp[32];
    size_t n = 0;
    bool neg = false;
    unsigned long long uv = 0;

    if (v < 0) {
        neg = true;
        uv = static_cast<unsigned long long>(-(v + 1)) + 1ULL;
    } else {
        uv = static_cast<unsigned long long>(v);
    }
    if (uv == 0) {
        tmp[n++] = '0';
    } else {
        while (uv > 0 && n < sizeof(tmp)) {
            tmp[n++] = static_cast<char>('0' + (uv % 10ULL));
            uv /= 10ULL;
        }
    }
    if (neg && n < sizeof(tmp)) {
        tmp[n++] = '-';
    }
    char rev[32];
    for (size_t i = 0; i < n; ++i) {
        rev[i] = tmp[n - 1 - i];
    }
    return append_sv(buf, cap, pos, std::string_view(rev, n));
}

static size_t append_u64(char *buf, size_t cap, size_t pos, uint64_t uv) {
    char tmp[32];
    size_t n = 0;
    if (uv == 0) {
        tmp[n++] = '0';
    } else {
        while (uv > 0 && n < sizeof(tmp)) {
            tmp[n++] = static_cast<char>('0' + (uv % 10ULL));
            uv /= 10ULL;
        }
    }
    char rev[32];
    for (size_t i = 0; i < n; ++i) {
        rev[i] = tmp[n - 1 - i];
    }
    return append_sv(buf, cap, pos, std::string_view(rev, n));
}

static void write_all_fd(int fd, const char *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (w == 0) {
            break;
        }
        off += static_cast<size_t>(w);
    }
}

static void log_line(const char *msg) {
    if (!msg) {
        return;
    }
    write_all_fd(STDERR_FILENO, msg, strlen(msg));
}

static int64_t monotonic_ms() {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }
    return static_cast<int64_t>(ts.tv_sec) * 1000LL +
           static_cast<int64_t>(ts.tv_nsec) / 1000000LL;
}

static uint64_t monotonic_ms_u64() {
    int64_t v = monotonic_ms();
    return v > 0 ? static_cast<uint64_t>(v) : 0ULL;
}

static const char *svc_state_name(int st) {
    switch (st) {
        case (int)ECHELON_SVC_STOPPED:   return "STOPPED";
        case (int)ECHELON_SVC_STARTING:  return "STARTING";
        case (int)ECHELON_SVC_READY:     return "READY";
        case (int)ECHELON_SVC_RELOADING: return "RELOADING";
        case (int)ECHELON_SVC_BACKOFF:   return "BACKOFF";
        case (int)ECHELON_SVC_FAILED:    return "FAILED";
        case (int)ECHELON_SVC_STOPPING:  return "STOPPING";
        default:                         return "UNKNOWN";
    }
}

static int svc_badge_kind(uint32_t state, uint32_t health_flags) {
    if ((health_flags & (ECHELON_HEALTH_STALLED | ECHELON_HEALTH_CYCLE | ECHELON_HEALTH_ELF_INVALID)) != 0u) {
        return ECH_BADGE_ALERT;
    }
    switch (state) {
        case ECHELON_SVC_READY:
            return ECH_BADGE_NOMINAL;
        case ECHELON_SVC_STARTING:
        case ECHELON_SVC_RELOADING:
        case ECHELON_SVC_STOPPING:
            return ECH_BADGE_ACTIVE;
        case ECHELON_SVC_BACKOFF:
        case ECHELON_SVC_FAILED:
            return ECH_BADGE_ALERT;
        default:
            return ECH_BADGE_STOPPED;
    }
}

static bool svc_is_degraded(uint32_t state, uint32_t health_flags) {
    return svc_badge_kind(state, health_flags) == ECH_BADGE_ALERT;
}

static int64_t compute_backoff_ms(uint32_t restart_count) {
    static constexpr int64_t kSteps[] = { 500, 1000, 2000, 4000, 8000, 16000, 30000 };
    uint32_t idx = restart_count;
    if (idx >= static_cast<uint32_t>(sizeof(kSteps) / sizeof(kSteps[0]))) {
        idx = static_cast<uint32_t>(sizeof(kSteps) / sizeof(kSteps[0])) - 1u;
    }
    return kSteps[idx];
}

/* Compute child listen_fd target slot without colliding with ready_fd */
static int resolve_listen_fd_dst(const ServiceSlot &s) {
    if (s.listen_socket[0] == '\0') {
        return -1;
    }
    return (s.ready_fd_target == 3) ? 4 : 3;
}

/*
 * Auto-assign watchdog_fd to the lowest unused FD >= 3 when watchdog_ms > 0
 * and no explicit watchdog_fd= was supplied (avoiding ready_fd and listen_fd).
 */
static int resolve_watchdog_fd_dst(const ServiceSlot &s) {
    if (s.watchdog_ms == 0u) {
        return -1;
    }
    if (s.watchdog_fd_target >= 3 && s.watchdog_fd_target <= 64) {
        return s.watchdog_fd_target;
    }
    int listen_dst = resolve_listen_fd_dst(s);
    for (int fd = 3; fd <= 64; ++fd) {
        if (fd == s.ready_fd_target || fd == listen_dst) {
            continue;
        }
        return fd;
    }
    return -1;
}

/* ==========================================================================
 * Layer 0 utility_config.h Callback for .svc Parsing (Zero Heap)
 * ========================================================================== */

static void parse_after_list(ServiceSlot *slot, const char *val) {
    if (!slot || !val) {
        return;
    }
    slot->after_count = 0;
    const char *p = val;
    while (*p != '\0' && slot->after_count < MAX_DEPS) {
        while (*p == ' ' || *p == '\t' || *p == ',') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        const char *start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != ',') {
            ++p;
        }
        size_t len = static_cast<size_t>(p - start);
        if (len > 0) {
            copy_cstr(slot->after_names[slot->after_count],
                      ECHELON_NAME_MAX,
                      std::string_view(start, len));
            slot->after_count++;
        }
    }
}

static int svc_config_kv_callback(const char *key, const char *val, void *ctx) {
    ServiceSlot *slot = static_cast<ServiceSlot *>(ctx);
    if (!slot || !key) {
        return 0;
    }
    /* Ignore INI section headers like [Service] or [Unit] */
    if (key[0] == '[') {
        return 0;
    }
    if (!val) {
        return 0;
    }

    if (strcmp(key, "name") == 0 && val[0] != '\0') {
        copy_cstr(slot->name, sizeof(slot->name), val);
    } else if (strcmp(key, "exec") == 0 && val[0] != '\0') {
        copy_cstr(slot->exec_cmd, sizeof(slot->exec_cmd), val);
    } else if (strcmp(key, "type") == 0) {
        if (strcmp(val, "oneshot") == 0) {
            slot->type = ServiceType::Oneshot;
        } else {
            slot->type = ServiceType::Longrun;
        }
    } else if (strcmp(key, "after") == 0) {
        parse_after_list(slot, val);
    } else if (strcmp(key, "ready_fd") == 0) {
        char *endp = nullptr;
        long rfd = strtol(val, &endp, 10);
        if (endp != val && *endp == '\0' && rfd >= 3 && rfd <= 64) {
            slot->ready_fd_target = static_cast<int>(rfd);
        } else {
            slot->ready_fd_target = -1;
        }
    } else if (strcmp(key, "watchdog_ms") == 0) {
        char *endp = nullptr;
        unsigned long wms = strtoul(val, &endp, 10);
        if (endp != val && *endp == '\0' && wms > 0ul && wms <= 3600000ul) {
            slot->watchdog_ms = static_cast<uint32_t>(wms);
            slot->health_flags |= ECHELON_HEALTH_WATCHDOG_ON;
        } else {
            slot->watchdog_ms = 0u;
            slot->health_flags &= ~ECHELON_HEALTH_WATCHDOG_ON;
        }
    } else if (strcmp(key, "watchdog_fd") == 0) {
        char *endp = nullptr;
        long wfd = strtol(val, &endp, 10);
        if (endp != val && *endp == '\0' && wfd >= 3 && wfd <= 64) {
            slot->watchdog_fd_target = static_cast<int>(wfd);
        } else {
            slot->watchdog_fd_target = -1;
        }
    } else if (strcmp(key, "listen_socket") == 0) {
        copy_cstr(slot->listen_socket, sizeof(slot->listen_socket), val);
    } else if (strcmp(key, "memory_max") == 0) {
        copy_cstr(slot->memory_max, sizeof(slot->memory_max), val);
    } else if (strcmp(key, "cpu_max") == 0) {
        copy_cstr(slot->cpu_max, sizeof(slot->cpu_max), val);
    } else if (strcmp(key, "pids_max") == 0) {
        copy_cstr(slot->pids_max, sizeof(slot->pids_max), val);
    } else if (strcmp(key, "restart") == 0) {
        if (strcmp(val, "never") == 0 || strcmp(val, "no") == 0) {
            slot->restart_policy = RestartPolicy::Never;
        } else if (strcmp(val, "on-failure") == 0) {
            slot->restart_policy = RestartPolicy::OnFailure;
        } else {
            slot->restart_policy = RestartPolicy::Always;
        }
    }
    return 0;
}

static bool has_svc_suffix(const char *name) {
    size_t len = strlen(name);
    return len > 4 && strcmp(name + len - 4, ".svc") == 0;
}

static void strip_svc_suffix(char *dst, size_t dst_sz, const char *filename) {
    size_t len = strlen(filename);
    if (len > 4 && strcmp(filename + len - 4, ".svc") == 0) {
        len -= 4;
    }
    copy_cstr(dst, dst_sz, std::string_view(filename, len));
}

/* Split exec_cmd into argv[] inside caller's fixed buffer (zero heap). */
static int tokenize_exec_cmd(const char *cmd, char *scratch, size_t scratch_sz,
                             char *argv_out[MAX_ARGS + 1]) {
    copy_cstr(scratch, scratch_sz, cmd ? cmd : "");
    int argc = 0;
    char *p = scratch;
    while (*p != '\0' && argc < MAX_ARGS) {
        while (*p == ' ' || *p == '\t') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        argv_out[argc++] = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') {
            ++p;
        }
        if (*p != '\0') {
            *p++ = '\0';
        }
    }
    argv_out[argc] = nullptr;
    return argc;
}

/* ==========================================================================
 * Socket Activation Helper (AF_UNIX / AF_INET Pre-Binding)
 * ========================================================================== */

static int create_listen_socket(const char *spec) {
    if (!spec || spec[0] == '\0') {
        return -1;
    }

    if (strncmp(spec, "unix:", 5) == 0) {
        const char *path = spec + 5;
        if (path[0] == '\0' || strlen(path) >= sizeof(sockaddr_un::sun_path)) {
            return -1;
        }
        int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            return -1;
        }
        unlink(path);
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        copy_cstr(addr.sun_path, sizeof(addr.sun_path), path);
        if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0 ||
            listen(fd, 64) < 0) {
            close(fd);
            return -1;
        }
        return fd;
    }

    if (strncmp(spec, "tcp:", 4) == 0) {
        long port = strtol(spec + 4, nullptr, 10);
        if (port <= 0 || port > 65535) {
            return -1;
        }
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            return -1;
        }
        int opt = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family      = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port        = htons(static_cast<uint16_t>(port));
        if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0 ||
            listen(fd, 64) < 0) {
            close(fd);
            return -1;
        }
        return fd;
    }

    return -1;
}

/* ==========================================================================
 * Zero-Heap TitanSupervisor Class (Static Pools Only)
 * ========================================================================== */

class TitanSupervisor {
public:
    TitanSupervisor() {
        reset();
    }

    void reset() {
        memset(nodes_, 0, sizeof(nodes_));
        node_count_         = 0;
        cycle_count_        = 0;
        topo_count_         = 0;
        solaris_ipc_fd_     = -1;
        epoll_fd_           = -1;
        ctl_fd_             = -1;
        hb_timer_fd_        = -1;
        shm_fd_             = -1;
        shm_table_          = nullptr;
        hb_seq_             = 1;
        supervisor_boot_ms_ = monotonic_ms_u64();
        boot_acked_         = false;
        running_            = true;
        recover_mode_       = false;
        copy_cstr(host_arch_, sizeof(host_arch_), "amd64");

        for (int i = 0; i < MAX_SERVICES; ++i) {
            init_slot_defaults(&nodes_[i]);
        }
    }

    static void init_slot_defaults(ServiceSlot *s) {
        memset(s, 0, sizeof(*s));
        s->type               = ServiceType::Longrun;
        s->restart_policy     = RestartPolicy::Always;
        s->ready_fd_target    = -1;
        s->watchdog_ms        = 0u;
        s->watchdog_fd_target = -1;
        s->pid                = -1;
        s->pidfd              = -1;
        s->ready_pipe_read    = -1;
        s->watchdog_pipe_read = -1;
        s->listen_fd          = -1;
        s->dag_wave           = 0;
        s->elf_valid          = true;
        utility_sm_init(&s->sm,
                        (int)ECHELON_SVC_STOPPED,
                        kServiceFsmRules,
                        sizeof(kServiceFsmRules) / sizeof(kServiceFsmRules[0]),
                        nullptr,
                        s);
    }

    int find_slot_by_name(const char *name) const {
        if (!name || name[0] == '\0') {
            return -1;
        }
        for (int i = 0; i < node_count_; ++i) {
            if (nodes_[i].in_use && strcmp(nodes_[i].name, name) == 0) {
                return i;
            }
        }
        return -1;
    }

    int add_or_get_slot(const char *unit_name) {
        int existing = find_slot_by_name(unit_name);
        if (existing >= 0) {
            return existing;
        }
        if (node_count_ >= MAX_SERVICES) {
            return -1;
        }
        int idx = node_count_++;
        init_slot_defaults(&nodes_[idx]);
        nodes_[idx].in_use = true;
        copy_cstr(nodes_[idx].name, sizeof(nodes_[idx].name), unit_name);
        build_cgroup_path(&nodes_[idx]);
        return idx;
    }

    static void build_cgroup_path(ServiceSlot *s) {
        size_t pos = 0;
        s->cgroup_dir[0] = '\0';
        pos = append_sv(s->cgroup_dir, sizeof(s->cgroup_dir), pos, CGROUP_ROOT);
        pos = append_sv(s->cgroup_dir, sizeof(s->cgroup_dir), pos, "/");
        append_sv(s->cgroup_dir, sizeof(s->cgroup_dir), pos, s->name);
    }

    /* Scan a service directory (etc or run overlay) without heap allocation */
    void scan_service_dir(const char *dir_path, bool is_overlay) {
        DIR *d = opendir(dir_path);
        if (!d) {
            return;
        }
        struct dirent *ent;
        while ((ent = readdir(d)) != nullptr) {
            if (ent->d_name[0] == '.' || !has_svc_suffix(ent->d_name)) {
                continue;
            }
            char unit_name[ECHELON_NAME_MAX];
            strip_svc_suffix(unit_name, sizeof(unit_name), ent->d_name);
            int idx = add_or_get_slot(unit_name);
            if (idx < 0) {
                break;
            }
            char *dst_path = is_overlay ? nodes_[idx].run_path : nodes_[idx].etc_path;
            size_t pos = 0;
            dst_path[0] = '\0';
            pos = append_sv(dst_path, MAX_PATH_LEN, pos, dir_path);
            pos = append_sv(dst_path, MAX_PATH_LEN, pos, "/");
            append_sv(dst_path, MAX_PATH_LEN, pos, ent->d_name);
        }
        closedir(d);
    }

    /* Parse a single slot using Layer 0 utility_config.h + utility_antimatter ELF check */
    void prep_single_slot(int idx) {
        ServiceSlot *s = &nodes_[idx];
        utility_tri_cfg_t cfg;
        utility_tri_cfg_init(&cfg);

        if (s->etc_path[0] != '\0') {
            (void)utility_tri_cfg_overlay_file(&cfg, s->etc_path, svc_config_kv_callback, s);
        }
        if (s->run_path[0] != '\0') {
            (void)utility_tri_cfg_overlay_file(&cfg, s->run_path, svc_config_kv_callback, s);
        }
        build_cgroup_path(s);

        /* Auto-assign watchdog_fd_target if watchdog_ms > 0 and unset */
        if (s->watchdog_ms > 0u) {
            s->health_flags |= ECHELON_HEALTH_WATCHDOG_ON;
            if (s->watchdog_fd_target < 3) {
                s->watchdog_fd_target = resolve_watchdog_fd_dst(*s);
            }
        } else {
            s->health_flags &= ~ECHELON_HEALTH_WATCHDOG_ON;
        }

        /* Extract executable path and validate ELF architecture via Layer 0 utility_antimatter */
        s->elf_checked = false;
        s->elf_valid   = true;
        s->health_flags &= ~ECHELON_HEALTH_ELF_INVALID;
        if (s->exec_cmd[0] != '\0') {
            char scratch[MAX_EXEC_LEN];
            char *argv_tmp[MAX_ARGS + 1];
            int argc = tokenize_exec_cmd(s->exec_cmd, scratch, sizeof(scratch), argv_tmp);
            if (argc > 0 && argv_tmp[0] != nullptr) {
                int fd = open(argv_tmp[0], O_RDONLY | O_CLOEXEC);
                if (fd >= 0) {
                    unsigned char hdr[64];
                    ssize_t n = read(fd, hdr, sizeof(hdr));
                    close(fd);
                    if (n >= 20 && hdr[0] == 0x7F && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F') {
                        s->elf_checked = true;
                        utility_decon_status_t st = utility_antimatter_validate_payload_arch(
                            UTILITY_MODE_HOST,
                            host_arch_,
                            hdr,
                            static_cast<unsigned long>(n)
                        );
                        s->elf_valid = (st == UTILITY_DECON_OK);
                        if (!s->elf_valid) {
                            s->health_flags |= ECHELON_HEALTH_ELF_INVALID;
                        }
                    } else if (n >= 2 && hdr[0] == '#' && hdr[1] == '!') {
                        s->elf_checked = true;
                        s->elf_valid   = true;
                    } else {
                        /* Corrupt / random / non-ELF binary: reject prior to fork/exec */
                        s->elf_checked = true;
                        s->elf_valid   = false;
                        s->health_flags |= ECHELON_HEALTH_ELF_INVALID;
                    }
                }
            }
        }
    }

    struct PrepWorkerCtx {
        TitanSupervisor *self;
        int start_idx;
        int end_idx;
    };

    static void *prep_worker_entry(void *arg) {
        PrepWorkerCtx *w = static_cast<PrepWorkerCtx *>(arg);
        for (int i = w->start_idx; i < w->end_idx; ++i) {
            w->self->prep_single_slot(i);
        }
        return nullptr;
    }

    /* Bounded 2-4 thread pre-spawn prep pool that joins BEFORE any fork/clone3 */
    void load_and_prep_services(const char *etc_dir, const char *run_dir) {
        utility_decon_ctx_t decon;
        if (utility_antimatter_probe_environment("/", &decon) == UTILITY_DECON_OK &&
            decon.host_arch[0] != '\0') {
            copy_cstr(host_arch_, sizeof(host_arch_), decon.host_arch);
        }

        scan_service_dir(etc_dir, false);
        scan_service_dir(run_dir, true);

        if (node_count_ <= 0) {
            return;
        }

        if (node_count_ < 4) {
            for (int i = 0; i < node_count_; ++i) {
                prep_single_slot(i);
            }
            return;
        }

        int workers = node_count_ < MAX_PREP_WORKERS ? node_count_ : MAX_PREP_WORKERS;
        pthread_t tids[MAX_PREP_WORKERS];
        PrepWorkerCtx ctxs[MAX_PREP_WORKERS];
        bool started[MAX_PREP_WORKERS];
        int chunk = (node_count_ + workers - 1) / workers;

        for (int w = 0; w < workers; ++w) {
            ctxs[w].self      = this;
            ctxs[w].start_idx = w * chunk;
            ctxs[w].end_idx   = (w + 1) * chunk;
            if (ctxs[w].end_idx > node_count_) {
                ctxs[w].end_idx = node_count_;
            }
            started[w] = false;
            if (ctxs[w].start_idx < ctxs[w].end_idx) {
                if (pthread_create(&tids[w], nullptr, prep_worker_entry, &ctxs[w]) == 0) {
                    started[w] = true;
                } else {
                    prep_worker_entry(&ctxs[w]);
                }
            }
        }
        /* Strict barrier: all prep threads joined BEFORE single-threaded spawn loop */
        for (int w = 0; w < workers; ++w) {
            if (started[w]) {
                pthread_join(tids[w], nullptr);
            }
        }
    }

    /*
     * Build DAG adjacency and run zero-heap Kahn's algorithm cycle detector +
     * parallel wave assignment (Wave 0, Wave 1, ...).
     * Cyclic nodes are transitioned cleanly into ECHELON_SVC_FAILED (ELOOP).
     */
    int build_dag() {
        cycle_count_ = 0;
        topo_count_  = 0;

        for (int i = 0; i < node_count_; ++i) {
            nodes_[i].dep_count       = 0;
            nodes_[i].dependent_count = 0;
            nodes_[i].unmet_deps      = 0;
            nodes_[i].dag_wave        = 0;
            nodes_[i].in_cycle        = false;
            nodes_[i].health_flags   &= ~ECHELON_HEALTH_CYCLE;
        }

        for (int i = 0; i < node_count_; ++i) {
            ServiceSlot &s = nodes_[i];
            for (int a = 0; a < s.after_count; ++a) {
                int dep_idx = find_slot_by_name(s.after_names[a]);
                if (dep_idx < 0) {
                    continue;
                }
                if (dep_idx == i) {
                    s.in_cycle = true;
                    continue;
                }
                bool dup = false;
                for (int d = 0; d < s.dep_count; ++d) {
                    if (s.deps[d] == dep_idx) {
                        dup = true;
                        break;
                    }
                }
                if (dup) {
                    continue;
                }
                if (s.dep_count < MAX_DEPS && nodes_[dep_idx].dependent_count < MAX_DEPENDENTS) {
                    s.deps[s.dep_count++] = dep_idx;
                    s.unmet_deps++;
                    nodes_[dep_idx].dependents[nodes_[dep_idx].dependent_count++] = i;
                }
            }
        }

        /* Kahn's algorithm over static queue with parallel wave computation */
        int rem_in[MAX_SERVICES];
        int queue[MAX_SERVICES];
        int q_head = 0;
        int q_tail = 0;

        for (int i = 0; i < node_count_; ++i) {
            rem_in[i] = nodes_[i].in_cycle ? 1 : nodes_[i].unmet_deps;
            if (rem_in[i] == 0) {
                nodes_[i].dag_wave = 0;
                queue[q_tail++] = i;
            }
        }

        while (q_head < q_tail) {
            int u = queue[q_head++];
            topo_order_[topo_count_++] = u;
            for (int k = 0; k < nodes_[u].dependent_count; ++k) {
                int v = nodes_[u].dependents[k];
                if (nodes_[u].dag_wave + 1 > nodes_[v].dag_wave) {
                    nodes_[v].dag_wave = nodes_[u].dag_wave + 1;
                }
                if (rem_in[v] > 0) {
                    rem_in[v]--;
                    if (rem_in[v] == 0) {
                        queue[q_tail++] = v;
                    }
                }
            }
        }

        for (int i = 0; i < node_count_; ++i) {
            if (rem_in[i] > 0 || nodes_[i].in_cycle) {
                nodes_[i].in_cycle = true;
                nodes_[i].dag_wave = -1;
                nodes_[i].health_flags |= ECHELON_HEALTH_CYCLE;
                utility_sm_fail(&nodes_[i].sm, (int)ECHELON_SVC_FAILED, ELOOP);
                cycle_count_++;
            }
        }
        return cycle_count_;
    }

    int node_count() const { return node_count_; }
    int cycle_count() const { return cycle_count_; }
    int topo_count() const { return topo_count_; }
    int topo_at(int i) const { return (i >= 0 && i < topo_count_) ? topo_order_[i] : -1; }
    ServiceSlot *slot_at(int i) { return (i >= 0 && i < node_count_) ? &nodes_[i] : nullptr; }
    const ServiceSlot *slot_at(int i) const { return (i >= 0 && i < node_count_) ? &nodes_[i] : nullptr; }
    uint64_t supervisor_boot_ms() const { return supervisor_boot_ms_; }

    /* ======================================================================
     * A/B Ping-Pong state.shm v2 Persistence & Recovery
     * ====================================================================== */

    void open_state_shm(const char *shm_path = ECHELON_SHM_PATH) {
        shm_fd_ = open(shm_path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (shm_fd_ < 0) {
            return;
        }
        struct stat st;
        if (fstat(shm_fd_, &st) == 0 &&
            static_cast<size_t>(st.st_size) < sizeof(echelon_shm_table_t)) {
            if (ftruncate(shm_fd_, static_cast<off_t>(sizeof(echelon_shm_table_t))) < 0) {
                close(shm_fd_);
                shm_fd_ = -1;
                return;
            }
        }
        void *ptr = mmap(nullptr, sizeof(echelon_shm_table_t),
                         PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd_, 0);
        if (ptr == MAP_FAILED) {
            close(shm_fd_);
            shm_fd_ = -1;
            return;
        }
        shm_table_ = static_cast<echelon_shm_table_t *>(ptr);
    }

    void commit_state_shm() {
        if (!shm_table_) {
            return;
        }
        echelon_shm_buffer_t snap;
        memset(&snap, 0, sizeof(snap));
        snap.supervisor_boot_ms = supervisor_boot_ms_;
        snap.active_slots       = static_cast<uint32_t>(node_count_);
        for (int i = 0; i < node_count_; ++i) {
            const ServiceSlot &s = nodes_[i];
            echelon_shm_entry_t &e = snap.entries[i];
            copy_cstr(e.name, sizeof(e.name), s.name);
            e.pid           = static_cast<int32_t>(s.pid);
            e.state         = static_cast<uint32_t>(utility_sm_state(&s.sm));
            e.start_ticks   = s.start_ticks;
            e.cgroup_gen    = s.cgroup_gen;
            e.restart_count = s.restart_count;
            e.stored_fd_tag = echelon_fnv1a_hash(s.name);
            e.flags         = (s.listen_fd >= 0 ? 1u : 0u)
                            | (s.ready_pipe_read >= 0 ? 2u : 0u)
                            | (s.watchdog_pipe_read >= 0 ? 4u : 0u);
            e.launch_ms     = s.launch_ms;
            e.ready_ms      = s.ready_ms;
            e.last_wd_ms    = s.last_wd_ms;
            e.watchdog_ms   = s.watchdog_ms;
            e.health_flags  = s.health_flags;
        }
        (void)echelon_shm_commit(shm_table_, &snap);
    }

    /* ======================================================================
     * SCM_RIGHTS FD-Store Client (Titan -> Solarus PID 1)
     * ====================================================================== */

    void fd_store_send(const char *unit_name, uint32_t fd_kind, int fd_to_store) {
        if (solaris_ipc_fd_ < 0 || fd_to_store < 0 || !unit_name) {
            return;
        }
        echelon_fd_msg_t hdr;
        memset(&hdr, 0, sizeof(hdr));
        hdr.magic        = ECHELON_FD_MSG_MAGIC;
        hdr.op           = ECHELON_FD_OP_STORE;
        hdr.service_hash = echelon_fnv1a_hash(unit_name);
        hdr.fd_kind      = fd_kind;

        struct msghdr msg;
        struct iovec iov;
        unsigned char cmsg_buf[CMSG_SPACE(sizeof(int))];
        memset(&msg, 0, sizeof(msg));
        memset(cmsg_buf, 0, sizeof(cmsg_buf));
        iov.iov_base       = &hdr;
        iov.iov_len        = sizeof(hdr);
        msg.msg_iov        = &iov;
        msg.msg_iovlen     = 1;
        msg.msg_control    = cmsg_buf;
        msg.msg_controllen = sizeof(cmsg_buf);

        struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
        if (cmsg) {
            cmsg->cmsg_level = SOL_SOCKET;
            cmsg->cmsg_type  = SCM_RIGHTS;
            cmsg->cmsg_len   = CMSG_LEN(sizeof(int));
            memcpy(CMSG_DATA(cmsg), &fd_to_store, sizeof(int));
        }
        (void)sendmsg(solaris_ipc_fd_, &msg, MSG_NOSIGNAL | MSG_DONTWAIT);
    }

    int fd_store_restore(const char *unit_name, uint32_t fd_kind) {
        if (solaris_ipc_fd_ < 0 || !unit_name) {
            return -1;
        }
        echelon_fd_msg_t req;
        memset(&req, 0, sizeof(req));
        req.magic        = ECHELON_FD_MSG_MAGIC;
        req.op           = ECHELON_FD_OP_RESTORE;
        req.service_hash = echelon_fnv1a_hash(unit_name);
        req.fd_kind      = fd_kind;

        if (send(solaris_ipc_fd_, &req, sizeof(req), MSG_NOSIGNAL) != static_cast<ssize_t>(sizeof(req))) {
            return -1;
        }

        int64_t deadline = monotonic_ms() + 100;
        while (monotonic_ms() < deadline) {
            echelon_fd_msg_t reply;
            int rx_fds[1] = { -1 };
            size_t rx_cap = 1;
            int n = omni_recv_seqpacket_guarded(solaris_ipc_fd_, &reply, sizeof(reply),
                                                1, 1, rx_fds, &rx_cap);
            if (n == static_cast<int>(sizeof(reply)) &&
                reply.magic == ECHELON_FD_MSG_MAGIC &&
                reply.op == ECHELON_FD_OP_RESTORE_REPLY) {
                return (reply.status == 0 && rx_cap == 1) ? rx_fds[0] : -1;
            }
            if (n == -EAGAIN || n == -EWOULDBLOCK) {
                struct timespec ts = { 0, 2000000L };
                nanosleep(&ts, nullptr);
                continue;
            }
            break;
        }
        return -1;
    }

    void fd_store_drop(const char *unit_name, uint32_t fd_kind) {
        if (solaris_ipc_fd_ < 0 || !unit_name) {
            return;
        }
        echelon_fd_msg_t req;
        memset(&req, 0, sizeof(req));
        req.magic        = ECHELON_FD_MSG_MAGIC;
        req.op           = ECHELON_FD_OP_DROP;
        req.service_hash = echelon_fnv1a_hash(unit_name);
        req.fd_kind      = fd_kind;
        (void)send(solaris_ipc_fd_, &req, sizeof(req), MSG_NOSIGNAL | MSG_DONTWAIT);
    }

    /* ======================================================================
     * Recovery Mode (recover_mode == 1): Re-attach Running Daemons Safely
     * Guardrail #3 (A/B SHM v2) + Guardrail #4 (post-pidfd_open ownership)
     * ====================================================================== */

    int recover_from_shm() {
        if (!shm_table_) {
            return 0;
        }
        int active_slot = echelon_shm_pick_latest(shm_table_);
        if (active_slot < 0) {
            log_line("[Titan] No valid A/B state.shm v2 snapshot; cold-booting DAG.\n");
            return 0;
        }

        const echelon_shm_buffer_t &buf = shm_table_->slots[active_slot];
        if (buf.supervisor_boot_ms > 0u) {
            supervisor_boot_ms_ = buf.supervisor_boot_ms;
        }
        int reattached = 0;

        for (uint32_t i = 0; i < buf.active_slots && i < static_cast<uint32_t>(MAX_SERVICES); ++i) {
            const echelon_shm_entry_t &e = buf.entries[i];
            if (e.name[0] == '\0' || e.pid <= 0) {
                continue;
            }
            int idx = find_slot_by_name(e.name);
            if (idx < 0) {
                continue;
            }
            ServiceSlot &s = nodes_[idx];
            s.cgroup_gen    = e.cgroup_gen;
            s.restart_count = e.restart_count;

            int pfd = static_cast<int>(syscall(SYS_pidfd_open, static_cast<pid_t>(e.pid), 0u));
            if (pfd < 0) {
                continue;
            }

            if (!echelon_verify_pid_ownership(static_cast<pid_t>(e.pid),
                                              s.name,
                                              e.start_ticks,
                                              0)) {
                close(pfd);
                continue;
            }

            s.pid          = static_cast<pid_t>(e.pid);
            s.start_ticks  = e.start_ticks;
            s.pidfd        = pfd;
            s.launch_ms    = e.launch_ms;
            s.ready_ms     = e.ready_ms;
            s.last_wd_ms   = e.last_wd_ms > 0u ? e.last_wd_ms : monotonic_ms_u64();
            s.health_flags = e.health_flags;
            if (s.watchdog_ms > 0u) {
                s.health_flags |= ECHELON_HEALTH_WATCHDOG_ON;
            }
            utility_sm_force_state(&s.sm, static_cast<int>(e.state), SVC_EV_READY);

            if (epoll_fd_ >= 0) {
                struct epoll_event ev;
                memset(&ev, 0, sizeof(ev));
                ev.events   = EPOLLIN;
                ev.data.u64 = make_epoll_tag(TAG_PIDFD, idx);
                epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, pfd, &ev);
            }

            if (e.flags & 1u) {
                s.listen_fd = fd_store_restore(s.name, ECHELON_FD_KIND_LISTEN);
            }
            if (e.flags & 2u) {
                int rfd = fd_store_restore(s.name, ECHELON_FD_KIND_READY);
                if (rfd >= 0 && epoll_fd_ >= 0) {
                    s.ready_pipe_read = rfd;
                    struct epoll_event ev;
                    memset(&ev, 0, sizeof(ev));
                    ev.events   = EPOLLIN | EPOLLHUP;
                    ev.data.u64 = make_epoll_tag(TAG_READY_PIPE, idx);
                    epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, rfd, &ev);
                }
            }
            if (e.flags & 4u) {
                int wfd = fd_store_restore(s.name, ECHELON_FD_KIND_WATCHDOG);
                if (wfd >= 0 && epoll_fd_ >= 0) {
                    s.watchdog_pipe_read = wfd;
                    struct epoll_event ev;
                    memset(&ev, 0, sizeof(ev));
                    ev.events   = EPOLLIN | EPOLLHUP;
                    ev.data.u64 = make_epoll_tag(TAG_WATCHDOG_PIPE, idx);
                    epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, wfd, &ev);
                }
            }

            if (utility_sm_state(&s.sm) == (int)ECHELON_SVC_READY) {
                satisfy_dependents(idx);
            }
            reattached++;
        }

        char msg[128];
        size_t pos = 0;
        pos = append_sv(msg, sizeof(msg), pos, "[Titan] A/B state.shm v2 slot ");
        pos = append_int(msg, sizeof(msg), pos, active_slot);
        pos = append_sv(msg, sizeof(msg), pos, " (gen=");
        pos = append_int(msg, sizeof(msg), pos, static_cast<long long>(buf.generation));
        pos = append_sv(msg, sizeof(msg), pos, "): re-attached ");
        pos = append_int(msg, sizeof(msg), pos, reattached);
        pos = append_sv(msg, sizeof(msg), pos, " live daemon(s).\n");
        log_line(msg);
        return reattached;
    }

    /* ======================================================================
     * Service Launch, Dependency Fanout, Readiness, Watchdog & Crash Backoff
     * ====================================================================== */

    void satisfy_dependents(int idx) {
        ServiceSlot &s = nodes_[idx];
        for (int k = 0; k < s.dependent_count; ++k) {
            int dep_idx = s.dependents[k];
            if (nodes_[dep_idx].unmet_deps > 0) {
                nodes_[dep_idx].unmet_deps--;
            }
            if (nodes_[dep_idx].unmet_deps == 0 &&
                !nodes_[dep_idx].in_cycle &&
                !nodes_[dep_idx].manual_stop &&
                utility_sm_state(&nodes_[dep_idx].sm) == (int)ECHELON_SVC_STOPPED) {
                launch_service(dep_idx);
            }
        }
    }

    void launch_wave_zero() {
        for (int i = 0; i < node_count_; ++i) {
            ServiceSlot &s = nodes_[i];
            if (!s.in_use || s.in_cycle || s.manual_stop) {
                continue;
            }
            if (s.unmet_deps == 0 &&
                utility_sm_state(&s.sm) == (int)ECHELON_SVC_STOPPED) {
                launch_service(i);
            }
        }
    }

    bool launch_service(int idx) {
        if (idx < 0 || idx >= node_count_) {
            return false;
        }
        ServiceSlot &s = nodes_[idx];
        if (!s.in_use || s.in_cycle || s.exec_cmd[0] == '\0') {
            return false;
        }
        if (s.elf_checked && !s.elf_valid) {
            s.health_flags |= ECHELON_HEALTH_ELF_INVALID;
            utility_sm_fail(&s.sm, (int)ECHELON_SVC_FAILED, ENOEXEC);
            commit_state_shm();
            return false;
        }

        /* Prepare/recycle cgroup2 leaf directory with memory.max, cpu.max, pids.max */
        omni_cgroup_limits_t cg_lim;
        cg_lim.memory_max = s.memory_max[0] ? s.memory_max : nullptr;
        cg_lim.cpu_max    = s.cpu_max[0]    ? s.cpu_max    : nullptr;
        cg_lim.pids_max   = s.pids_max[0]   ? s.pids_max   : nullptr;
        (void)omni_cgroup_prepare_limits(s.cgroup_dir, &cg_lim);
        s.cgroup_gen++;

        /* Pre-bind listen_socket= if requested and not already held/restored */
        if (s.listen_socket[0] != '\0' && s.listen_fd < 0) {
            s.listen_fd = create_listen_socket(s.listen_socket);
            if (s.listen_fd >= 0) {
                fd_store_send(s.name, ECHELON_FD_KIND_LISTEN, s.listen_fd);
            }
        }

        int ready_pipe[2] = { -1, -1 };
        if (s.ready_fd_target >= 3) {
            if (pipe2(ready_pipe, O_CLOEXEC | O_NONBLOCK) < 0) {
                ready_pipe[0] = -1;
                ready_pipe[1] = -1;
            }
        }

        int wd_pipe[2] = { -1, -1 };
        int wd_dst = resolve_watchdog_fd_dst(s);
        if (s.watchdog_ms > 0u && wd_dst >= 3) {
            if (pipe2(wd_pipe, O_CLOEXEC | O_NONBLOCK) < 0) {
                wd_pipe[0] = -1;
                wd_pipe[1] = -1;
            }
        }

        char scratch[MAX_EXEC_LEN];
        char *argv_exec[MAX_ARGS + 1];
        int argc = tokenize_exec_cmd(s.exec_cmd, scratch, sizeof(scratch), argv_exec);
        if (argc <= 0) {
            if (ready_pipe[0] >= 0) close(ready_pipe[0]);
            if (ready_pipe[1] >= 0) close(ready_pipe[1]);
            if (wd_pipe[0] >= 0)    close(wd_pipe[0]);
            if (wd_pipe[1] >= 0)    close(wd_pipe[1]);
            return false;
        }

        omni_spawn_opts_t opts;
        memset(&opts, 0, sizeof(opts));
        opts.exe_path       = argv_exec[0];
        opts.comm_name      = s.name;
        opts.argv           = argv_exec;
        opts.envp           = environ;
        opts.want_tier0_ipc = 0;
        opts.detach_session = 1;
        opts.pgid           = 0;
        opts.cgroup_dir     = s.cgroup_dir;

        if (ready_pipe[1] >= 0) {
            opts.pass_ready_fd = 1;
            opts.ready_fd_src  = ready_pipe[1];
            opts.ready_fd_dst  = s.ready_fd_target;
        }
        if (s.listen_fd >= 0) {
            opts.pass_listen_fd = 1;
            opts.listen_fd_src  = s.listen_fd;
            opts.listen_fd_dst  = resolve_listen_fd_dst(s);
        }
        if (wd_pipe[1] >= 0 && wd_dst >= 3) {
            opts.pass_watchdog_fd = 1;
            opts.watchdog_fd_src  = wd_pipe[1];
            opts.watchdog_fd_dst  = wd_dst;
            s.watchdog_fd_target  = wd_dst;
        }

        uint64_t launch_ts = monotonic_ms_u64();
        omni_spawn_result_t res;
        int rc = omni_spawn_exec(&opts, &res);

        if (ready_pipe[1] >= 0) {
            close(ready_pipe[1]);
        }
        if (wd_pipe[1] >= 0) {
            close(wd_pipe[1]);
        }

        if (rc < 0 || res.pid <= 0) {
            if (ready_pipe[0] >= 0) close(ready_pipe[0]);
            if (wd_pipe[0] >= 0)    close(wd_pipe[0]);
            utility_sm_fail(&s.sm, (int)ECHELON_SVC_FAILED, -rc);
            commit_state_shm();
            return false;
        }

        s.pid          = res.pid;
        s.launch_ms    = launch_ts;
        s.ready_ms     = 0u;
        s.last_wd_ms   = launch_ts;
        s.health_flags &= ~ECHELON_HEALTH_STALLED;
        if (s.watchdog_ms > 0u) {
            s.health_flags |= ECHELON_HEALTH_WATCHDOG_ON;
        }
        (void)echelon_read_proc_start_ticks(s.pid, &s.start_ticks);
        (void)utility_sm_step(&s.sm, SVC_EV_LAUNCH);

        /* Register pidfd for O(1) race-free exit detection */
        s.pidfd = static_cast<int>(syscall(SYS_pidfd_open, s.pid, 0u));
        if (s.pidfd >= 0 && epoll_fd_ >= 0) {
            struct epoll_event ev;
            memset(&ev, 0, sizeof(ev));
            ev.events   = EPOLLIN;
            ev.data.u64 = make_epoll_tag(TAG_PIDFD, idx);
            epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, s.pidfd, &ev);
        }

        if (wd_pipe[0] >= 0) {
            s.watchdog_pipe_read = wd_pipe[0];
            fd_store_send(s.name, ECHELON_FD_KIND_WATCHDOG, s.watchdog_pipe_read);
            if (epoll_fd_ >= 0) {
                struct epoll_event ev;
                memset(&ev, 0, sizeof(ev));
                ev.events   = EPOLLIN | EPOLLHUP;
                ev.data.u64 = make_epoll_tag(TAG_WATCHDOG_PIPE, idx);
                epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, s.watchdog_pipe_read, &ev);
            }
        }

        if (ready_pipe[0] >= 0) {
            s.ready_pipe_read = ready_pipe[0];
            fd_store_send(s.name, ECHELON_FD_KIND_READY, s.ready_pipe_read);
            if (epoll_fd_ >= 0) {
                struct epoll_event ev;
                memset(&ev, 0, sizeof(ev));
                ev.events   = EPOLLIN | EPOLLHUP;
                ev.data.u64 = make_epoll_tag(TAG_READY_PIPE, idx);
                epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, s.ready_pipe_read, &ev);
            }
        } else if (s.type == ServiceType::Longrun) {
            /* Longrun without ready_fd becomes READY immediately on spawn */
            s.ready_ms   = monotonic_ms_u64();
            s.last_wd_ms = s.ready_ms;
            (void)utility_sm_step(&s.sm, SVC_EV_READY);
            satisfy_dependents(idx);
        }

        commit_state_shm();
        return true;
    }

    void handle_ready_pipe(int idx) {
        if (idx < 0 || idx >= node_count_) {
            return;
        }
        ServiceSlot &s = nodes_[idx];
        if (s.ready_pipe_read < 0) {
            return;
        }
        char buf[64];
        ssize_t n = read(s.ready_pipe_read, buf, sizeof(buf));
        if (n > 0) {
            if (epoll_fd_ >= 0) {
                epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, s.ready_pipe_read, nullptr);
            }
            close(s.ready_pipe_read);
            s.ready_pipe_read = -1;
            fd_store_drop(s.name, ECHELON_FD_KIND_READY);

            if (utility_sm_state(&s.sm) == (int)ECHELON_SVC_STARTING) {
                s.ready_ms   = monotonic_ms_u64();
                s.last_wd_ms = s.ready_ms;
                (void)utility_sm_step(&s.sm, SVC_EV_READY);
                satisfy_dependents(idx);
                commit_state_shm();
            }
        } else if (n == 0) {
            if (epoll_fd_ >= 0) {
                epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, s.ready_pipe_read, nullptr);
            }
            close(s.ready_pipe_read);
            s.ready_pipe_read = -1;
            fd_store_drop(s.name, ECHELON_FD_KIND_READY);
        }
    }

    void handle_watchdog_pipe(int idx) {
        if (idx < 0 || idx >= node_count_) {
            return;
        }
        ServiceSlot &s = nodes_[idx];
        if (s.watchdog_pipe_read < 0) {
            return;
        }
        char buf[64];
        bool petted = false;
        bool closed = false;
        for (;;) {
            ssize_t n = read(s.watchdog_pipe_read, buf, sizeof(buf));
            if (n > 0) {
                petted = true;
                continue;
            }
            if (n == 0) {
                closed = true;
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (petted) {
            s.last_wd_ms    = monotonic_ms_u64();
            s.health_flags &= ~ECHELON_HEALTH_STALLED;
            commit_state_shm();
        }
        if (closed) {
            if (epoll_fd_ >= 0) {
                epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, s.watchdog_pipe_read, nullptr);
            }
            close(s.watchdog_pipe_read);
            s.watchdog_pipe_read = -1;
            fd_store_drop(s.name, ECHELON_FD_KIND_WATCHDOG);
        }
    }

    /*
     * Active Watchdog Liveness Sweep (invoked on 500ms timer tick):
     * Detects wedged/deadlocked READY daemons whose PID still exists but missed
     * their watchdog_ms deadline, marks ECHELON_HEALTH_STALLED in state.shm v2,
     * and terminates the cgroup/process group so the backoff FSM heals it.
     */
    int sweep_watchdogs(uint64_t now_ms) {
        int stalled_count = 0;
        bool dirty = false;

        for (int i = 0; i < node_count_; ++i) {
            ServiceSlot &s = nodes_[i];
            if (!s.in_use || s.manual_stop || s.watchdog_ms == 0u || s.pid <= 0) {
                continue;
            }
            int st = utility_sm_state(&s.sm);
            if (st != (int)ECHELON_SVC_READY && st != (int)ECHELON_SVC_RELOADING) {
                continue;
            }
            uint64_t base = s.last_wd_ms > 0u ? s.last_wd_ms : s.launch_ms;
            if (now_ms > base && (now_ms - base) > static_cast<uint64_t>(s.watchdog_ms)) {
                bool already_stalled = (s.health_flags & ECHELON_HEALTH_STALLED) != 0u;
                s.health_flags |= ECHELON_HEALTH_STALLED;
                stalled_count++;
                dirty = true;

                char msg[192];
                size_t pos = 0;
                pos = append_sv(msg, sizeof(msg), pos, "[ ! ] [Titan] Watchdog timeout on '");
                pos = append_sv(msg, sizeof(msg), pos, s.name);
                pos = append_sv(msg, sizeof(msg), pos, "' (pid=");
                pos = append_int(msg, sizeof(msg), pos, static_cast<long long>(s.pid));
                pos = append_sv(msg, sizeof(msg), pos, ", age=");
                pos = append_u64(msg, sizeof(msg), pos, now_ms - base);
                pos = append_sv(msg, sizeof(msg), pos, "ms > ");
                pos = append_u64(msg, sizeof(msg), pos, s.watchdog_ms);
                pos = append_sv(msg, sizeof(msg), pos, "ms) — self-healing restart\n");
                log_line(msg);

                int sig = already_stalled ? SIGKILL : SIGTERM;
                kill(-s.pid, sig);
                kill(s.pid, sig);
                if (already_stalled) {
                    (void)omni_cgroup_kill_and_recycle(s.cgroup_dir);
                }
            }
        }
        if (dirty) {
            commit_state_shm();
        }
        return stalled_count;
    }

    void handle_service_exit(int idx) {
        if (idx < 0 || idx >= node_count_) {
            return;
        }
        ServiceSlot &s = nodes_[idx];
        pid_t dead_pid = s.pid;
        int wstatus = 0;

        if (dead_pid > 0) {
            (void)waitpid(dead_pid, &wstatus, WNOHANG);
        }
        if (s.pidfd >= 0) {
            if (epoll_fd_ >= 0) {
                epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, s.pidfd, nullptr);
            }
            close(s.pidfd);
            s.pidfd = -1;
        }
        if (s.ready_pipe_read >= 0) {
            if (epoll_fd_ >= 0) {
                epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, s.ready_pipe_read, nullptr);
            }
            close(s.ready_pipe_read);
            s.ready_pipe_read = -1;
            fd_store_drop(s.name, ECHELON_FD_KIND_READY);
        }
        if (s.watchdog_pipe_read >= 0) {
            if (epoll_fd_ >= 0) {
                epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, s.watchdog_pipe_read, nullptr);
            }
            close(s.watchdog_pipe_read);
            s.watchdog_pipe_read = -1;
            fd_store_drop(s.name, ECHELON_FD_KIND_WATCHDOG);
        }

        s.pid         = -1;
        s.start_ticks = 0;

        (void)omni_cgroup_kill_and_recycle(s.cgroup_dir);

        bool clean_exit = WIFEXITED(wstatus) && (WEXITSTATUS(wstatus) == 0);
        int exit_code   = WIFEXITED(wstatus) ? WEXITSTATUS(wstatus)
                        : (WIFSIGNALED(wstatus) ? (128 + WTERMSIG(wstatus)) : 1);

        char msg[160];
        size_t pos = 0;
        pos = append_sv(msg, sizeof(msg), pos, "[Titan] Service '");
        pos = append_sv(msg, sizeof(msg), pos, s.name);
        pos = append_sv(msg, sizeof(msg), pos, "' exited (pid=");
        pos = append_int(msg, sizeof(msg), pos, static_cast<long long>(dead_pid));
        pos = append_sv(msg, sizeof(msg), pos, ", code=");
        pos = append_int(msg, sizeof(msg), pos, exit_code);
        pos = append_sv(msg, sizeof(msg), pos, ")\n");
        log_line(msg);

        if (s.manual_stop) {
            s.health_flags &= ~ECHELON_HEALTH_STALLED;
            (void)utility_sm_step(&s.sm, SVC_EV_STOPPED);
            if (s.restart_pending) {
                s.manual_stop     = false;
                s.restart_pending = false;
                launch_service(idx);
                return;
            }
            commit_state_shm();
            return;
        }

        if (s.type == ServiceType::Oneshot) {
            if (clean_exit) {
                s.oneshot_done = true;
                s.ready_ms     = monotonic_ms_u64();
                (void)utility_sm_step(&s.sm, SVC_EV_EXIT_OK);
                satisfy_dependents(idx);
            } else {
                utility_sm_fail(&s.sm, (int)ECHELON_SVC_FAILED, exit_code);
            }
            commit_state_shm();
            return;
        }

        bool should_restart =
            (s.restart_policy == RestartPolicy::Always) ||
            (s.restart_policy == RestartPolicy::OnFailure && !clean_exit) ||
            ((s.health_flags & ECHELON_HEALTH_STALLED) != 0u);

        if (should_restart) {
            int64_t delay_ms = compute_backoff_ms(s.restart_count);
            s.restart_count++;
            s.next_retry_ms = monotonic_ms() + delay_ms;
            (void)utility_sm_step(&s.sm, SVC_EV_CRASH);
        } else {
            (void)utility_sm_step(&s.sm, clean_exit ? SVC_EV_EXIT_OK : SVC_EV_CRASH);
            if (!clean_exit) {
                utility_sm_fail(&s.sm, (int)ECHELON_SVC_FAILED, exit_code);
            }
        }
        commit_state_shm();
    }

    void stop_service(int idx, bool and_restart) {
        if (idx < 0 || idx >= node_count_) {
            return;
        }
        ServiceSlot &s = nodes_[idx];
        s.manual_stop     = true;
        s.restart_pending = and_restart;
        s.next_retry_ms   = 0;

        if (s.pid > 0) {
            (void)utility_sm_step(&s.sm, SVC_EV_STOP);
            kill(-s.pid, SIGTERM);
            kill(s.pid, SIGTERM);
        } else {
            (void)utility_sm_force_state(&s.sm, (int)ECHELON_SVC_STOPPED, SVC_EV_STOPPED);
            if (and_restart) {
                s.manual_stop     = false;
                s.restart_pending = false;
                launch_service(idx);
                return;
            }
        }
        commit_state_shm();
    }

    bool reload_service(int idx) {
        if (idx < 0 || idx >= node_count_) {
            return false;
        }
        ServiceSlot &s = nodes_[idx];
        if (s.pid <= 0 || utility_sm_state(&s.sm) != (int)ECHELON_SVC_READY) {
            return false;
        }
        (void)utility_sm_step(&s.sm, SVC_EV_RELOAD);
        kill(s.pid, SIGHUP);
        (void)utility_sm_step(&s.sm, SVC_EV_RELOAD_DONE);
        commit_state_shm();
        return true;
    }

    void process_backoff_timers() {
        int64_t now = monotonic_ms();
        for (int i = 0; i < node_count_; ++i) {
            ServiceSlot &s = nodes_[i];
            if (s.in_use &&
                !s.manual_stop &&
                utility_sm_state(&s.sm) == (int)ECHELON_SVC_BACKOFF &&
                s.next_retry_ms > 0 &&
                now >= s.next_retry_ms) {
                s.next_retry_ms = 0;
                (void)utility_sm_step(&s.sm, SVC_EV_BACKOFF_RETRY);
                launch_service(i);
            }
        }
    }

    /* ======================================================================
     * Heartbeat, Scannable Telemetry Reports (list / blame / tree) & Control
     * ====================================================================== */

    void send_heartbeat(bool boot_done) {
        if (solaris_ipc_fd_ < 0) {
            return;
        }
        HeartbeatFrame hb;
        hb.magic = ECHELON_HB_MAGIC;
        hb.seq   = hb_seq_++;
        hb.flags = boot_done ? 1u : 0u;
        hb.crc32 = echelon_shm_crc32(reinterpret_cast<const unsigned char *>(&hb), 12);
        (void)send(solaris_ipc_fd_, &hb, sizeof(hb), MSG_NOSIGNAL | MSG_DONTWAIT);
    }

    static ech_ui_style_t style_from_ui_flags(uint32_t ui_flags) {
        ech_ui_style_t st;
        st.use_color  = (ui_flags & CTL_UI_COLOR)      ? 1 : 0;
        st.use_utf8   = (ui_flags & CTL_UI_UTF8)       ? 1 : 0;
        st.standalone = (ui_flags & CTL_UI_STANDALONE) ? 1 : 0;
        return st;
    }

    void format_service_tsv_row(char *out, size_t cap, size_t &pos,
                                const ServiceSlot &s, uint64_t now_ms) const {
        uint64_t boot_dur = (s.ready_ms >= s.launch_ms && s.ready_ms > 0u) ? (s.ready_ms - s.launch_ms) : 0u;
        pos = append_sv(out, cap, pos, s.name);
        pos = append_sv(out, cap, pos, "\t");
        pos = append_sv(out, cap, pos, svc_state_name(utility_sm_state(&s.sm)));
        pos = append_sv(out, cap, pos, "\tpid=");
        pos = append_int(out, cap, pos, static_cast<long long>(s.pid));
        pos = append_sv(out, cap, pos, "\trestarts=");
        pos = append_int(out, cap, pos, static_cast<long long>(s.restart_count));
        pos = append_sv(out, cap, pos, "\tcg_gen=");
        pos = append_int(out, cap, pos, static_cast<long long>(s.cgroup_gen));
        pos = append_sv(out, cap, pos, "\tboot=");
        pos = append_u64(out, cap, pos, boot_dur);
        pos = append_sv(out, cap, pos, "ms");
        if (s.watchdog_ms > 0u) {
            if ((s.health_flags & ECHELON_HEALTH_STALLED) != 0u) {
                pos = append_sv(out, cap, pos, "\thb=STALLED");
            } else {
                uint64_t age = (now_ms >= s.last_wd_ms && s.last_wd_ms > 0u) ? (now_ms - s.last_wd_ms) : 0u;
                pos = append_sv(out, cap, pos, "\thb=");
                pos = append_u64(out, cap, pos, age);
                pos = append_sv(out, cap, pos, "ms");
            }
        }
        if (s.listen_socket[0] != '\0') {
            pos = append_sv(out, cap, pos, "\tlisten=");
            pos = append_sv(out, cap, pos, s.listen_socket);
        }
        pos = append_sv(out, cap, pos, "\n");
    }

    size_t format_list_report(char *out, size_t cap, uint32_t ui_flags,
                              int single_idx, int *out_degraded) const {
        size_t pos = 0;
        if (!out || cap == 0) {
            return 0;
        }
        out[0] = '\0';

        uint64_t now_ms = monotonic_ms_u64();
        int total = 0;
        int degraded = 0;

        int start_i = (single_idx >= 0) ? single_idx : 0;
        int end_i   = (single_idx >= 0) ? (single_idx + 1) : node_count_;
        if (end_i > node_count_) {
            end_i = node_count_;
        }

        for (int i = start_i; i < end_i; ++i) {
            if (!nodes_[i].in_use) continue;
            total++;
            if (svc_is_degraded(static_cast<uint32_t>(utility_sm_state(&nodes_[i].sm)), nodes_[i].health_flags)) {
                degraded++;
            }
        }
        if (out_degraded) {
            *out_degraded = degraded;
        }

        bool is_tty = (ui_flags & CTL_UI_TTY) != 0u;
        if (!is_tty) {
            if (single_idx < 0) {
                pos = append_sv(out, cap, pos, "UNIT\tSTATE\tPID\tRESTARTS\tCG_GEN\tBOOT\tHB\n");
            }
            for (int i = start_i; i < end_i; ++i) {
                if (nodes_[i].in_use) {
                    format_service_tsv_row(out, cap, pos, nodes_[i], now_ms);
                }
            }
            return pos;
        }

        ech_ui_style_t st = style_from_ui_flags(ui_flags);
        const char *c_dim = st.use_color ? ECH_DIM    : "";
        const char *c_org = st.use_color ? ECH_ORANGE : "";
        const char *c_yel = st.use_color ? ECH_YELLOW_BOLD : "";
        const char *c_rst = st.use_color ? ECH_RST    : "";

        char line[192];
        ech_fmt_echctl_title(line, sizeof(line), &st,
                             single_idx >= 0 ? "ECHELON SERVICE STATUS" : "ECHELON SUPERVISOR SERVICES",
                             degraded > 0 ? 1 : 0);
        pos = append_sv(out, cap, pos, line);
        pos = append_sv(out, cap, pos, "\n");
        pos = append_sv(out, cap, pos, c_dim);
        pos = append_sv(out, cap, pos, "  BADGE  UNIT                  STATE      PID      RST  BOOT     WATCHDOG\n");
        pos = append_sv(out, cap, pos, c_rst);

        for (int i = start_i; i < end_i; ++i) {
            if (!nodes_[i].in_use) continue;
            const ServiceSlot &s = nodes_[i];
            uint32_t state = static_cast<uint32_t>(utility_sm_state(&s.sm));
            int bkind = svc_badge_kind(state, s.health_flags);
            char badge[48];
            ech_fmt_row_badge(badge, sizeof(badge), &st, bkind);

            uint64_t boot_dur = (s.ready_ms >= s.launch_ms && s.ready_ms > 0u) ? (s.ready_ms - s.launch_ms) : 0u;

            pos = append_sv(out, cap, pos, "  ");
            pos = append_sv(out, cap, pos, badge);
            pos = append_sv(out, cap, pos, "  ");
            pos = append_padded_sv(out, cap, pos, s.name, 20);
            pos = append_sv(out, cap, pos, "  ");
            pos = append_padded_sv(out, cap, pos, svc_state_name(static_cast<int>(state)), 9);
            pos = append_sv(out, cap, pos, "  ");

            char num[24];
            size_t np = append_int(num, sizeof(num), 0, static_cast<long long>(s.pid));
            pos = append_padded_sv(out, cap, pos, std::string_view(num, np), 7);
            pos = append_sv(out, cap, pos, "  ");

            np = append_u64(num, sizeof(num), 0, s.restart_count);
            pos = append_padded_sv(out, cap, pos, std::string_view(num, np), 3);
            pos = append_sv(out, cap, pos, "  ");

            np = append_u64(num, sizeof(num), 0, boot_dur);
            np = append_sv(num, sizeof(num), np, "ms");
            pos = append_padded_sv(out, cap, pos, std::string_view(num, np), 7);
            pos = append_sv(out, cap, pos, "  ");

            if ((s.health_flags & ECHELON_HEALTH_STALLED) != 0u) {
                pos = append_sv(out, cap, pos, c_yel);
                pos = append_sv(out, cap, pos, "STALLED");
                pos = append_sv(out, cap, pos, c_rst);
            } else if ((s.health_flags & ECHELON_HEALTH_CYCLE) != 0u) {
                pos = append_sv(out, cap, pos, c_yel);
                pos = append_sv(out, cap, pos, "CYCLE(ELOOP)");
                pos = append_sv(out, cap, pos, c_rst);
            } else if ((s.health_flags & ECHELON_HEALTH_ELF_INVALID) != 0u) {
                pos = append_sv(out, cap, pos, c_yel);
                pos = append_sv(out, cap, pos, "BAD_ELF");
                pos = append_sv(out, cap, pos, c_rst);
            } else if (s.watchdog_ms > 0u) {
                uint64_t age = (now_ms >= s.last_wd_ms && s.last_wd_ms > 0u) ? (now_ms - s.last_wd_ms) : 0u;
                pos = append_sv(out, cap, pos, c_org);
                pos = append_sv(out, cap, pos, "hb=");
                pos = append_u64(out, cap, pos, age);
                pos = append_sv(out, cap, pos, "ms/");
                pos = append_u64(out, cap, pos, s.watchdog_ms);
                pos = append_sv(out, cap, pos, "ms");
                pos = append_sv(out, cap, pos, c_rst);
            } else {
                pos = append_sv(out, cap, pos, c_dim);
                pos = append_sv(out, cap, pos, "-");
                pos = append_sv(out, cap, pos, c_rst);
            }
            pos = append_sv(out, cap, pos, "\n");
        }

        /* Column-0 final summary line: 🪐 ONLY here on nominal runs */
        char foot_msg[128];
        size_t fpos = 0;
        if (degraded == 0) {
            fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, "All ");
            fpos = append_int(foot_msg, sizeof(foot_msg), fpos, total);
            fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, " service(s) nominal");
            ech_fmt_nominal_footer(line, sizeof(line), &st, foot_msg);
        } else {
            fpos = append_int(foot_msg, sizeof(foot_msg), fpos, degraded);
            fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, " of ");
            fpos = append_int(foot_msg, sizeof(foot_msg), fpos, total);
            fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, " service(s) require attention");
            ech_fmt_alert_footer(line, sizeof(line), &st, foot_msg);
        }
        pos = append_sv(out, cap, pos, line);
        pos = append_sv(out, cap, pos, "\n");
        return pos;
    }

    size_t format_blame_report(char *out, size_t cap, uint32_t ui_flags,
                               int *out_failed) const {
        size_t pos = 0;
        if (!out || cap == 0) {
            return 0;
        }
        out[0] = '\0';

        int order[MAX_SERVICES];
        uint64_t durs[MAX_SERVICES];
        int count = 0;
        int failed = 0;
        uint64_t seq_sum = 0;
        uint64_t max_dur = 0;
        uint64_t min_launch = 0;
        uint64_t max_ready  = 0;

        for (int i = 0; i < node_count_; ++i) {
            if (!nodes_[i].in_use) continue;
            uint32_t state = static_cast<uint32_t>(utility_sm_state(&nodes_[i].sm));
            if (svc_is_degraded(state, nodes_[i].health_flags)) {
                failed++;
            }
            uint64_t d = (nodes_[i].ready_ms >= nodes_[i].launch_ms && nodes_[i].ready_ms > 0u)
                         ? (nodes_[i].ready_ms - nodes_[i].launch_ms)
                         : 0u;
            order[count] = i;
            durs[count]  = d;
            count++;
            seq_sum += d;
            if (d > max_dur) max_dur = d;
            if (nodes_[i].launch_ms > 0u && (min_launch == 0u || nodes_[i].launch_ms < min_launch)) {
                min_launch = nodes_[i].launch_ms;
            }
            if (nodes_[i].ready_ms > max_ready) {
                max_ready = nodes_[i].ready_ms;
            }
        }
        if (out_failed) {
            *out_failed = failed;
        }

        /* Descending insertion sort by boot duration (zero heap) */
        for (int i = 1; i < count; ++i) {
            int key_idx = order[i];
            uint64_t key_dur = durs[i];
            int j = i - 1;
            while (j >= 0 && durs[j] < key_dur) {
                order[j + 1] = order[j];
                durs[j + 1]  = durs[j];
                j--;
            }
            order[j + 1] = key_idx;
            durs[j + 1]  = key_dur;
        }

        uint64_t wall_ms = (max_ready >= min_launch && min_launch > 0u) ? (max_ready - min_launch) : seq_sum;
        bool is_tty = (ui_flags & CTL_UI_TTY) != 0u;
        ech_ui_style_t st = style_from_ui_flags(ui_flags);
        const char *c_gold = (is_tty && st.use_color) ? ECH_GOLD   : "";
        const char *c_org  = (is_tty && st.use_color) ? ECH_ORANGE : "";
        const char *c_dim  = (is_tty && st.use_color) ? ECH_DIM    : "";
        const char *c_rst  = (is_tty && st.use_color) ? ECH_RST    : "";

        if (!is_tty) {
            pos = append_sv(out, cap, pos, "DURATION_MS\tWAVE\tSTATE\tUNIT\n");
            for (int i = 0; i < count; ++i) {
                const ServiceSlot &s = nodes_[order[i]];
                pos = append_u64(out, cap, pos, durs[i]);
                pos = append_sv(out, cap, pos, "\t");
                pos = append_int(out, cap, pos, s.dag_wave);
                pos = append_sv(out, cap, pos, "\t");
                pos = append_sv(out, cap, pos, svc_state_name(utility_sm_state(&s.sm)));
                pos = append_sv(out, cap, pos, "\t");
                pos = append_sv(out, cap, pos, s.name);
                pos = append_sv(out, cap, pos, "\n");
            }
            pos = append_sv(out, cap, pos, "SUMMARY\twall_ms=");
            pos = append_u64(out, cap, pos, wall_ms);
            pos = append_sv(out, cap, pos, "\tseq_ms=");
            pos = append_u64(out, cap, pos, seq_sum);
            pos = append_sv(out, cap, pos, "\n");
            return pos;
        }

        char line[192];
        ech_fmt_echctl_title(line, sizeof(line), &st, "ECHELON BOOT TELEMETRY (BLAME)", failed > 0 ? 1 : 0);
        pos = append_sv(out, cap, pos, line);
        pos = append_sv(out, cap, pos, "\n");

        for (int i = 0; i < count; ++i) {
            const ServiceSlot &s = nodes_[order[i]];
            uint32_t state = static_cast<uint32_t>(utility_sm_state(&s.sm));
            char badge[48];
            ech_fmt_row_badge(badge, sizeof(badge), &st, svc_badge_kind(state, s.health_flags));

            size_t bar_len = (max_dur > 0u) ? static_cast<size_t>((durs[i] * 24u) / max_dur) : 0u;
            if (durs[i] > 0u && bar_len == 0u) bar_len = 1u;

            char dstr[24];
            size_t dp = append_u64(dstr, sizeof(dstr), 0, durs[i]);
            dp = append_sv(dstr, sizeof(dstr), dp, "ms");

            pos = append_sv(out, cap, pos, "  ");
            pos = append_sv(out, cap, pos, badge);
            pos = append_sv(out, cap, pos, "  ");
            pos = append_padded_sv(out, cap, pos, std::string_view(dstr, dp), 8);
            pos = append_sv(out, cap, pos, " ");
            pos = append_sv(out, cap, pos, durs[i] > (max_dur / 2u) ? c_org : c_gold);
            pos = append_pad(out, cap, pos, '#', bar_len);
            pos = append_sv(out, cap, pos, c_dim);
            pos = append_pad(out, cap, pos, '.', 24u - bar_len);
            pos = append_sv(out, cap, pos, c_rst);
            pos = append_sv(out, cap, pos, "  ");
            pos = append_padded_sv(out, cap, pos, s.name, 20);
            pos = append_sv(out, cap, pos, c_dim);
            pos = append_sv(out, cap, pos, " wave=");
            pos = append_int(out, cap, pos, s.dag_wave);
            pos = append_sv(out, cap, pos, c_rst);
            pos = append_sv(out, cap, pos, "\n");
        }

        char foot_msg[160];
        size_t fpos = 0;
        fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, "Boot wall=");
        fpos = append_u64(foot_msg, sizeof(foot_msg), fpos, wall_ms);
        fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, "ms vs sequential=");
        fpos = append_u64(foot_msg, sizeof(foot_msg), fpos, seq_sum);
        fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, "ms (");
        fpos = append_int(foot_msg, sizeof(foot_msg), fpos, count);
        fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, " units)");

        if (failed == 0) {
            ech_fmt_nominal_footer(line, sizeof(line), &st, foot_msg);
        } else {
            ech_fmt_alert_footer(line, sizeof(line), &st, foot_msg);
        }
        pos = append_sv(out, cap, pos, line);
        pos = append_sv(out, cap, pos, "\n");
        return pos;
    }

    size_t format_tree_report(char *out, size_t cap, uint32_t ui_flags,
                              int *out_cycles) const {
        size_t pos = 0;
        if (!out || cap == 0) {
            return 0;
        }
        out[0] = '\0';

        if (out_cycles) {
            *out_cycles = cycle_count_;
        }

        bool is_tty = (ui_flags & CTL_UI_TTY) != 0u;
        ech_ui_style_t st = style_from_ui_flags(ui_flags);
        const char *c_org = (is_tty && st.use_color) ? ECH_ORANGE      : "";
        const char *c_dim = (is_tty && st.use_color) ? ECH_DIM         : "";
        const char *c_yel = (is_tty && st.use_color) ? ECH_YELLOW_BOLD : "";
        const char *c_rst = (is_tty && st.use_color) ? ECH_RST         : "";

        char line[192];
        if (is_tty) {
            ech_fmt_echctl_title(line, sizeof(line), &st,
                                 "ECHELON DEPENDENCY DAG (PARALLEL WAVES)",
                                 cycle_count_ > 0 ? 1 : 0);
            pos = append_sv(out, cap, pos, line);
            pos = append_sv(out, cap, pos, "\n");
        } else {
            pos = append_sv(out, cap, pos, "DAG_WAVES\n");
        }

        int max_wave = 0;
        for (int i = 0; i < node_count_; ++i) {
            if (nodes_[i].in_use && !nodes_[i].in_cycle && nodes_[i].dag_wave > max_wave) {
                max_wave = nodes_[i].dag_wave;
            }
        }

        for (int w = 0; w <= max_wave; ++w) {
            int wave_nodes[MAX_SERVICES];
            int wcount = 0;
            for (int i = 0; i < node_count_; ++i) {
                if (nodes_[i].in_use && !nodes_[i].in_cycle && nodes_[i].dag_wave == w) {
                    wave_nodes[wcount++] = i;
                }
            }
            if (wcount == 0) continue;

            pos = append_sv(out, cap, pos, c_org);
            pos = append_sv(out, cap, pos, "Wave ");
            pos = append_int(out, cap, pos, w);
            pos = append_sv(out, cap, pos, " (");
            pos = append_int(out, cap, pos, wcount);
            pos = append_sv(out, cap, pos, " parallel)");
            pos = append_sv(out, cap, pos, c_rst);
            pos = append_sv(out, cap, pos, "\n");

            for (int k = 0; k < wcount; ++k) {
                const ServiceSlot &s = nodes_[wave_nodes[k]];
                uint32_t state = static_cast<uint32_t>(utility_sm_state(&s.sm));
                char badge[48];
                ech_fmt_row_badge(badge, sizeof(badge), &st, svc_badge_kind(state, s.health_flags));
                bool last = (k + 1 == wcount);
                const char *branch = (is_tty && st.use_utf8) ? (last ? "  └─ " : "  ├─ ")
                                                             : (last ? "  `- " : "  |- ");

                pos = append_sv(out, cap, pos, branch);
                pos = append_sv(out, cap, pos, badge);
                pos = append_sv(out, cap, pos, " ");
                pos = append_sv(out, cap, pos, s.name);
                if (s.dep_count > 0) {
                    pos = append_sv(out, cap, pos, c_dim);
                    pos = append_sv(out, cap, pos, " <- [");
                    for (int d = 0; d < s.dep_count; ++d) {
                        if (d > 0) pos = append_sv(out, cap, pos, ", ");
                        pos = append_sv(out, cap, pos, nodes_[s.deps[d]].name);
                    }
                    pos = append_sv(out, cap, pos, "]");
                    pos = append_sv(out, cap, pos, c_rst);
                }
                pos = append_sv(out, cap, pos, "\n");
            }
        }

        if (cycle_count_ > 0) {
            pos = append_sv(out, cap, pos, c_yel);
            pos = append_sv(out, cap, pos, "[ ! ] Cycles detected (ELOOP):\n");
            pos = append_sv(out, cap, pos, c_rst);
            for (int i = 0; i < node_count_; ++i) {
                if (nodes_[i].in_use && nodes_[i].in_cycle) {
                    pos = append_sv(out, cap, pos, "  [ ! ] ");
                    pos = append_sv(out, cap, pos, nodes_[i].name);
                    pos = append_sv(out, cap, pos, " (ELOOP)\n");
                }
            }
        } else if (is_tty) {
            char foot_msg[128];
            size_t fpos = 0;
            fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, "Acyclic DAG verified: ");
            fpos = append_int(foot_msg, sizeof(foot_msg), fpos, topo_count_);
            fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, " unit(s) across ");
            fpos = append_int(foot_msg, sizeof(foot_msg), fpos, max_wave + 1);
            fpos = append_sv(foot_msg, sizeof(foot_msg), fpos, " wave(s)");
            ech_fmt_nominal_footer(line, sizeof(line), &st, foot_msg);
            pos = append_sv(out, cap, pos, line);
            pos = append_sv(out, cap, pos, "\n");
        }
        return pos;
    }

    void handle_control_client() {
        int cfd = accept4(ctl_fd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (cfd < 0) {
            return;
        }
        ControlRequest req;
        memset(&req, 0, sizeof(req));
        ssize_t n = recv(cfd, &req, sizeof(req), 0);
        if (n == static_cast<ssize_t>(sizeof(req)) && req.magic == CTL_MAGIC) {
            req.target[ECHELON_NAME_MAX - 1] = '\0';
            static char reply[16384];
            size_t pos = 0;
            reply[0] = '\0';

            if (req.op == ControlOp::List) {
                int degraded = 0;
                pos = format_list_report(reply, sizeof(reply), req.ui_flags, -1, &degraded);
            } else if (req.op == ControlOp::Blame) {
                int failed = 0;
                pos = format_blame_report(reply, sizeof(reply), req.ui_flags, &failed);
            } else if (req.op == ControlOp::Tree) {
                int cycles = 0;
                pos = format_tree_report(reply, sizeof(reply), req.ui_flags, &cycles);
            } else {
                int idx = find_slot_by_name(req.target);
                if (idx < 0) {
                    pos = append_sv(reply, sizeof(reply), pos, "ERR: unknown service '");
                    pos = append_sv(reply, sizeof(reply), pos, req.target);
                    pos = append_sv(reply, sizeof(reply), pos, "'\n");
                } else if (req.op == ControlOp::Status) {
                    int degraded = 0;
                    pos = format_list_report(reply, sizeof(reply), req.ui_flags, idx, &degraded);
                } else if (req.op == ControlOp::Start) {
                    nodes_[idx].manual_stop = false;
                    if (launch_service(idx)) {
                        pos = append_sv(reply, sizeof(reply), pos, "OK: started ");
                        pos = append_sv(reply, sizeof(reply), pos, req.target);
                        pos = append_sv(reply, sizeof(reply), pos, "\n");
                    } else {
                        pos = append_sv(reply, sizeof(reply), pos, "ERR: failed to start ");
                        pos = append_sv(reply, sizeof(reply), pos, req.target);
                        pos = append_sv(reply, sizeof(reply), pos, "\n");
                    }
                } else if (req.op == ControlOp::Stop) {
                    stop_service(idx, false);
                    pos = append_sv(reply, sizeof(reply), pos, "OK: stopping ");
                    pos = append_sv(reply, sizeof(reply), pos, req.target);
                    pos = append_sv(reply, sizeof(reply), pos, "\n");
                } else if (req.op == ControlOp::Restart) {
                    stop_service(idx, true);
                    pos = append_sv(reply, sizeof(reply), pos, "OK: restarting ");
                    pos = append_sv(reply, sizeof(reply), pos, req.target);
                    pos = append_sv(reply, sizeof(reply), pos, "\n");
                } else if (req.op == ControlOp::Reload) {
                    if (reload_service(idx)) {
                        pos = append_sv(reply, sizeof(reply), pos, "OK: reloaded ");
                        pos = append_sv(reply, sizeof(reply), pos, req.target);
                        pos = append_sv(reply, sizeof(reply), pos, "\n");
                    } else {
                        pos = append_sv(reply, sizeof(reply), pos, "ERR: service not ready for reload\n");
                    }
                }
            }
            write_all_fd(cfd, reply, pos);
        }
        close(cfd);
    }

    int run(int ipc_fd, int recover_mode) {
        solaris_ipc_fd_     = ipc_fd;
        recover_mode_       = (recover_mode != 0);
        supervisor_boot_ms_ = monotonic_ms_u64();

        signal(SIGPIPE, SIG_IGN);
        mkdir("/run/echelon", 0755);

        /* Step 1: Bounded parallel pre-spawn parsing & ELF validation (joined before fork) */
        load_and_prep_services(ETC_SVC_DIR, RUN_SVC_DIR);
        build_dag();

        /* Step 2: Open epoll, heartbeat timerfd, control socket, and A/B state.shm v2 */
        epoll_fd_ = epoll_create1(EPOLL_CLOEXEC);
        if (epoll_fd_ < 0) {
            return 1;
        }

        hb_timer_fd_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
        if (hb_timer_fd_ >= 0) {
            struct itimerspec its;
            memset(&its, 0, sizeof(its));
            its.it_interval.tv_sec  = 0;
            its.it_interval.tv_nsec = 500000000L; /* 500ms tick for heartbeats, watchdogs & backoff */
            its.it_value            = its.it_interval;
            timerfd_settime(hb_timer_fd_, 0, &its, nullptr);

            struct epoll_event ev;
            memset(&ev, 0, sizeof(ev));
            ev.events   = EPOLLIN;
            ev.data.u64 = make_epoll_tag(TAG_HEARTBEAT, 0);
            epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, hb_timer_fd_, &ev);
        }

        ctl_fd_ = create_listen_socket("unix:/run/echelon/titan.sock");
        if (ctl_fd_ >= 0) {
            struct epoll_event ev;
            memset(&ev, 0, sizeof(ev));
            ev.events   = EPOLLIN;
            ev.data.u64 = make_epoll_tag(TAG_CTL_LISTEN, 0);
            epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, ctl_fd_, &ev);
        }

        open_state_shm(ECHELON_SHM_PATH);

        /* Step 3: Re-attach live daemons on recovery, then fire remaining Wave 0 units */
        if (recover_mode_) {
            recover_from_shm();
        }
        launch_wave_zero();
        boot_acked_ = true;
        send_heartbeat(true);
        commit_state_shm();

        /* Step 4: Single-threaded zero-heap epoll supervision loop */
        struct epoll_event events[TITAN_MAX_EVENTS];
        while (running_) {
            int nfds = epoll_wait(epoll_fd_, events, TITAN_MAX_EVENTS, 1000);
            if (nfds < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            for (int i = 0; i < nfds; ++i) {
                EpollTagKind kind = get_tag_kind(events[i].data.u64);
                int idx           = get_tag_index(events[i].data.u64);

                if (kind == TAG_HEARTBEAT) {
                    uint64_t exp = 0;
                    (void)read(hb_timer_fd_, &exp, sizeof(exp));
                    send_heartbeat(boot_acked_);
                    (void)sweep_watchdogs(monotonic_ms_u64());
                    process_backoff_timers();
                } else if (kind == TAG_CTL_LISTEN) {
                    handle_control_client();
                } else if (kind == TAG_PIDFD) {
                    handle_service_exit(idx);
                } else if (kind == TAG_READY_PIPE) {
                    handle_ready_pipe(idx);
                } else if (kind == TAG_WATCHDOG_PIPE) {
                    handle_watchdog_pipe(idx);
                }
            }
        }

        cleanup();
        return 0;
    }

    void cleanup() {
        for (int i = 0; i < node_count_; ++i) {
            if (nodes_[i].pidfd >= 0) {
                close(nodes_[i].pidfd);
                nodes_[i].pidfd = -1;
            }
            if (nodes_[i].ready_pipe_read >= 0) {
                close(nodes_[i].ready_pipe_read);
                nodes_[i].ready_pipe_read = -1;
            }
            if (nodes_[i].watchdog_pipe_read >= 0) {
                close(nodes_[i].watchdog_pipe_read);
                nodes_[i].watchdog_pipe_read = -1;
            }
            if (nodes_[i].listen_fd >= 0) {
                close(nodes_[i].listen_fd);
                nodes_[i].listen_fd = -1;
            }
        }
        if (shm_table_) {
            munmap(shm_table_, sizeof(echelon_shm_table_t));
            shm_table_ = nullptr;
        }
        if (shm_fd_ >= 0) {
            close(shm_fd_);
            shm_fd_ = -1;
        }
        if (ctl_fd_ >= 0) {
            close(ctl_fd_);
            ctl_fd_ = -1;
        }
        if (hb_timer_fd_ >= 0) {
            close(hb_timer_fd_);
            hb_timer_fd_ = -1;
        }
        if (epoll_fd_ >= 0) {
            close(epoll_fd_);
            epoll_fd_ = -1;
        }
    }

private:
    ServiceSlot          nodes_[MAX_SERVICES];
    int                  topo_order_[MAX_SERVICES];
    int                  node_count_;
    int                  cycle_count_;
    int                  topo_count_;
    int                  solaris_ipc_fd_;
    int                  epoll_fd_;
    int                  ctl_fd_;
    int                  hb_timer_fd_;
    int                  shm_fd_;
    echelon_shm_table_t *shm_table_;
    uint32_t             hb_seq_;
    uint64_t             supervisor_boot_ms_;
    bool                 boot_acked_;
    bool                 running_;
    bool                 recover_mode_;
    char                 host_arch_[64];
};

/* Static BSS supervisor instance (zero heap allocation) */
static TitanSupervisor g_titan;

/* ==========================================================================
 * Zero-/proc Live Supervisor HUD (echctl hud) & Timed Pulse (echctl pulse)
 * Reads directly from /run/echelon/state.shm v2 via echelon_shm_read_snapshot
 * ========================================================================== */

static volatile sig_atomic_t g_ui_interrupted = 0;

static void ui_sig_handler(int signo) {
    (void)signo;
    g_ui_interrupted = 1;
}

static bool read_latest_shm_snapshot(const char *shm_path, echelon_shm_buffer_t *out_snap) {
    int fd = open(shm_path ? shm_path : ECHELON_SHM_PATH, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    struct stat st;
    if (fstat(fd, &st) < 0 || static_cast<size_t>(st.st_size) < sizeof(echelon_shm_table_t)) {
        close(fd);
        return false;
    }
    void *ptr = mmap(nullptr, sizeof(echelon_shm_table_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (ptr == MAP_FAILED) {
        return false;
    }
    const echelon_shm_table_t *tbl = static_cast<const echelon_shm_table_t *>(ptr);
    echelon_shm_buffer_t s0, s1;
    int v0 = echelon_shm_read_snapshot(tbl, 0, &s0);
    int v1 = echelon_shm_read_snapshot(tbl, 1, &s1);
    munmap(ptr, sizeof(echelon_shm_table_t));

    if (v0 && v1) {
        *out_snap = (s1.generation >= s0.generation) ? s1 : s0;
        return true;
    }
    if (v0) {
        *out_snap = s0;
        return true;
    }
    if (v1) {
        *out_snap = s1;
        return true;
    }
    return false;
}

static int send_control_rpc(ControlOp op, const char *target, uint32_t ui_flags,
                            char *resp_out, size_t resp_cap) {
    ControlRequest req;
    memset(&req, 0, sizeof(req));
    req.magic    = CTL_MAGIC;
    req.op       = op;
    req.ui_flags = ui_flags;
    if (target != NULL) {
        copy_cstr(req.target, sizeof(req.target), target);
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    copy_cstr(addr.sun_path, sizeof(addr.sun_path), CTL_SOCK_PATH);

    if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }

    write_all_fd(fd, reinterpret_cast<const char *>(&req), sizeof(req));

    size_t total = 0;
    if (resp_out && resp_cap > 0) {
        resp_out[0] = '\0';
        for (;;) {
            if (total + 1 >= resp_cap) break;
            ssize_t n = read(fd, resp_out + total, resp_cap - 1 - total);
            if (n <= 0) break;
            total += static_cast<size_t>(n);
        }
        resp_out[total] = '\0';
    }
    close(fd);
    return static_cast<int>(total);
}

[[maybe_unused]] static uint32_t detect_client_ui_flags(int fd) {
    ech_ui_style_t st = ech_detect_style(fd);
    uint32_t flags = 0u;
    if (fd >= 0 && isatty(fd)) flags |= CTL_UI_TTY;
    if (st.use_color)          flags |= CTL_UI_COLOR;
    if (st.use_utf8)           flags |= CTL_UI_UTF8;
    if (st.standalone)         flags |= CTL_UI_STANDALONE;
    return flags;
}

static size_t render_shm_frame(char *frame, size_t cap,
                               const echelon_shm_buffer_t &snap,
                               const ech_ui_style_t &st,
                               const char *title_text,
                               int selected_idx,
                               int tick_phase,
                               bool pulse_mode,
                               uint64_t elapsed_sec,
                               uint64_t total_sec,
                               const char *action_note) {
    static const char *kPulseWave[4] = { "~^~ ", " ~^~", "^~ ~", "~ ~^" };
    size_t pos = 0;
    uint64_t now_ms = monotonic_ms_u64();

    int total = static_cast<int>(snap.active_slots);
    if (total > MAX_SERVICES) total = MAX_SERVICES;
    int degraded = 0;
    int ready_cnt = 0;
    for (int i = 0; i < total; ++i) {
        const echelon_shm_entry_t &e = snap.entries[i];
        if (svc_is_degraded(e.state, e.health_flags)) degraded++;
        if (e.state == ECHELON_SVC_READY && !svc_is_degraded(e.state, e.health_flags)) ready_cnt++;
    }

    const char *c_gold = st.use_color ? ECH_GOLD        : "";
    const char *c_org  = st.use_color ? ECH_ORANGE      : "";
    const char *c_yel  = st.use_color ? ECH_YELLOW_BOLD : "";
    const char *c_dim  = st.use_color ? ECH_DIM         : "";
    const char *c_rst  = st.use_color ? ECH_RST         : "";

    pos = append_sv(frame, cap, pos, "\033[H\033[2J");

    /* Column-0 Title Line: 🪐 ONLY here (when nominal) or [ ! ] when alerting */
    char title[192];
    ech_fmt_echctl_title(title, sizeof(title), &st, title_text, degraded > 0 ? 1 : 0);
    pos = append_sv(frame, cap, pos, title);
    pos = append_sv(frame, cap, pos, "\n");

    pos = append_sv(frame, cap, pos, c_org);
    pos = append_sv(frame, cap, pos, "  PULSE ");
    pos = append_sv(frame, cap, pos, kPulseWave[tick_phase & 3]);
    pos = append_sv(frame, cap, pos, c_rst);
    pos = append_sv(frame, cap, pos, c_dim);
    pos = append_sv(frame, cap, pos, "  shm_gen=");
    pos = append_u64(frame, cap, pos, snap.generation);
    pos = append_sv(frame, cap, pos, "  ready=");
    pos = append_int(frame, cap, pos, ready_cnt);
    pos = append_sv(frame, cap, pos, "/");
    pos = append_int(frame, cap, pos, total);
    pos = append_sv(frame, cap, pos, "  alerts=");
    pos = append_sv(frame, cap, pos, degraded > 0 ? c_yel : c_gold);
    pos = append_int(frame, cap, pos, degraded);
    pos = append_sv(frame, cap, pos, c_rst);

    if (pulse_mode && total_sec > 0u) {
        uint64_t rem = (total_sec > elapsed_sec) ? (total_sec - elapsed_sec) : 0u;
        size_t filled = static_cast<size_t>((elapsed_sec * 24u) / total_sec);
        if (filled > 24u) filled = 24u;
        pos = append_sv(frame, cap, pos, "  [");
        pos = append_sv(frame, cap, pos, c_org);
        pos = append_pad(frame, cap, pos, '=', filled);
        pos = append_sv(frame, cap, pos, c_dim);
        pos = append_pad(frame, cap, pos, '-', 24u - filled);
        pos = append_sv(frame, cap, pos, c_rst);
        pos = append_sv(frame, cap, pos, "] ");
        pos = append_u64(frame, cap, pos, rem);
        pos = append_sv(frame, cap, pos, "s left");
    }
    pos = append_sv(frame, cap, pos, "\n");

    pos = append_sv(frame, cap, pos, c_dim);
    pos = append_sv(frame, cap, pos, "  ------------------------------------------------------------------------------\n");
    pos = append_sv(frame, cap, pos, "   BADGE  UNIT                  STATE      PID      RST  BOOT     WATCHDOG\n");
    pos = append_sv(frame, cap, pos, c_rst);

    int max_rows = total < 24 ? total : 24;
    for (int i = 0; i < max_rows; ++i) {
        const echelon_shm_entry_t &e = snap.entries[i];
        int bkind = svc_badge_kind(e.state, e.health_flags);
        char badge[48];
        ech_fmt_row_badge(badge, sizeof(badge), &st, bkind);

        bool sel = (!pulse_mode && i == selected_idx);
        pos = append_sv(frame, cap, pos, sel ? c_gold : "");
        pos = append_sv(frame, cap, pos, sel ? "> " : "  ");
        pos = append_sv(frame, cap, pos, badge);
        pos = append_sv(frame, cap, pos, "  ");
        pos = append_padded_sv(frame, cap, pos, e.name, 20);
        pos = append_sv(frame, cap, pos, "  ");
        pos = append_padded_sv(frame, cap, pos, svc_state_name(static_cast<int>(e.state)), 9);
        pos = append_sv(frame, cap, pos, "  ");

        char num[24];
        size_t np = append_int(num, sizeof(num), 0, static_cast<long long>(e.pid));
        pos = append_padded_sv(frame, cap, pos, std::string_view(num, np), 7);
        pos = append_sv(frame, cap, pos, "  ");

        np = append_u64(num, sizeof(num), 0, e.restart_count);
        pos = append_padded_sv(frame, cap, pos, std::string_view(num, np), 3);
        pos = append_sv(frame, cap, pos, "  ");

        uint64_t boot_dur = (e.ready_ms >= e.launch_ms && e.ready_ms > 0u) ? (e.ready_ms - e.launch_ms) : 0u;
        np = append_u64(num, sizeof(num), 0, boot_dur);
        np = append_sv(num, sizeof(num), np, "ms");
        pos = append_padded_sv(frame, cap, pos, std::string_view(num, np), 7);
        pos = append_sv(frame, cap, pos, "  ");

        if ((e.health_flags & ECHELON_HEALTH_STALLED) != 0u) {
            pos = append_sv(frame, cap, pos, c_yel);
            pos = append_sv(frame, cap, pos, "STALLED");
        } else if (e.watchdog_ms > 0u) {
            uint64_t age = (now_ms >= e.last_wd_ms && e.last_wd_ms > 0u) ? (now_ms - e.last_wd_ms) : 0u;
            pos = append_sv(frame, cap, pos, c_org);
            pos = append_sv(frame, cap, pos, "hb=");
            pos = append_u64(frame, cap, pos, age);
            pos = append_sv(frame, cap, pos, "ms/");
            pos = append_u64(frame, cap, pos, e.watchdog_ms);
            pos = append_sv(frame, cap, pos, "ms");
        } else {
            pos = append_sv(frame, cap, pos, c_dim);
            pos = append_sv(frame, cap, pos, "-");
        }
        pos = append_sv(frame, cap, pos, c_rst);
        pos = append_sv(frame, cap, pos, "\n");
    }

    pos = append_sv(frame, cap, pos, c_dim);
    pos = append_sv(frame, cap, pos, "  ------------------------------------------------------------------------------\n");
    if (pulse_mode) {
        pos = append_sv(frame, cap, pos, "  [q] abort soak   Zero-/proc A/B state.shm v2 monitor\n");
    } else {
        pos = append_sv(frame, cap, pos, "  [j/k] move  [!/n] next alert  [r] restart  [h] reload  [x] stop  [s] start  [q] quit\n");
    }
    pos = append_sv(frame, cap, pos, c_rst);
    if (action_note && action_note[0] != '\0') {
        pos = append_sv(frame, cap, pos, "  ");
        pos = append_sv(frame, cap, pos, c_gold);
        pos = append_sv(frame, cap, pos, action_note);
        pos = append_sv(frame, cap, pos, c_rst);
        pos = append_sv(frame, cap, pos, "\n");
    }
    return pos;
}

[[maybe_unused]] static int run_echctl_hud(const char *shm_path) {
    echelon_shm_buffer_t snap;
    if (!read_latest_shm_snapshot(shm_path, &snap)) {
        const char *err = "[ ! ] echctl hud: cannot read /run/echelon/state.shm (is echelond running?)\n";
        write_all_fd(STDERR_FILENO, err, strlen(err));
        return 1;
    }

    ech_ui_style_t st = ech_detect_style(STDOUT_FILENO);
    bool tty_in  = isatty(STDIN_FILENO) != 0;
    bool tty_out = isatty(STDOUT_FILENO) != 0;

    if (!tty_in || !tty_out) {
        /* Non-interactive fallback: single snapshot dump */
        static char frame[16384];
        size_t len = render_shm_frame(frame, sizeof(frame), snap, st,
                                      "ECHELON SUPERVISOR HUD (SNAPSHOT)", 0, 0,
                                      false, 0, 0, "");
        write_all_fd(STDOUT_FILENO, frame, len);
        return 0;
    }

    struct termios orig_tio, raw_tio;
    bool have_tio = (tcgetattr(STDIN_FILENO, &orig_tio) == 0);
    if (have_tio) {
        raw_tio = orig_tio;
        raw_tio.c_lflag &= ~(ICANON | ECHO);
        raw_tio.c_cc[VMIN]  = 0;
        raw_tio.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw_tio);
    }

    g_ui_interrupted = 0;
    signal(SIGINT, ui_sig_handler);
    signal(SIGTERM, ui_sig_handler);

    write_all_fd(STDOUT_FILENO, "\033[?1049h\033[?25l", 14);

    int selected = 0;
    int tick_phase = 0;
    char action_note[128];
    action_note[0] = '\0';
    static char frame[16384];

    while (!g_ui_interrupted) {
        (void)read_latest_shm_snapshot(shm_path, &snap);
        int total = static_cast<int>(snap.active_slots);
        if (total > MAX_SERVICES) total = MAX_SERVICES;
        if (selected >= total && total > 0) selected = total - 1;
        if (selected < 0) selected = 0;

        size_t flen = render_shm_frame(frame, sizeof(frame), snap, st,
                                       "ECHELON SUPERVISOR HUD", selected, tick_phase++,
                                       false, 0, 0, action_note);
        write_all_fd(STDOUT_FILENO, frame, flen);

        struct pollfd pfd;
        pfd.fd      = STDIN_FILENO;
        pfd.events  = POLLIN;
        pfd.revents = 0;
        int prc = poll(&pfd, 1, 250);
        if (prc > 0 && (pfd.revents & POLLIN)) {
            char key[8];
            ssize_t kn = read(STDIN_FILENO, key, sizeof(key));
            if (kn > 0) {
                char c = key[0];
                if (c == 'q' || c == 'Q' || c == 3) {
                    break;
                } else if (c == 'j' || (kn >= 3 && key[0] == '\033' && key[1] == '[' && key[2] == 'B')) {
                    if (selected + 1 < total) selected++;
                } else if (c == 'k' || (kn >= 3 && key[0] == '\033' && key[1] == '[' && key[2] == 'A')) {
                    if (selected > 0) selected--;
                } else if (c == '!' || c == 'n') {
                    /* Jump straight to next [ ! ] alert */
                    bool found = false;
                    for (int off = 1; off <= total; ++off) {
                        int cand = (selected + off) % (total > 0 ? total : 1);
                        if (svc_is_degraded(snap.entries[cand].state, snap.entries[cand].health_flags)) {
                            selected = cand;
                            found = true;
                            copy_cstr(action_note, sizeof(action_note), "Jumped to [ ! ] alert unit");
                            break;
                        }
                    }
                    if (!found) {
                        copy_cstr(action_note, sizeof(action_note), "No [ ! ] alerts active");
                    }
                } else if (total > 0 && (c == 'r' || c == 'h' || c == 'x' || c == 's')) {
                    ControlOp op = ControlOp::Restart;
                    if (c == 'h') op = ControlOp::Reload;
                    else if (c == 'x') op = ControlOp::Stop;
                    else if (c == 's') op = ControlOp::Start;
                    char rpc_out[256];
                    if (send_control_rpc(op, snap.entries[selected].name, 0u, rpc_out, sizeof(rpc_out)) >= 0) {
                        size_t rlen = strlen(rpc_out);
                        while (rlen > 0 && (rpc_out[rlen - 1] == '\n' || rpc_out[rlen - 1] == '\r')) {
                            rpc_out[--rlen] = '\0';
                        }
                        copy_cstr(action_note, sizeof(action_note), rpc_out);
                    } else {
                        copy_cstr(action_note, sizeof(action_note), "[ ! ] Control socket unavailable");
                    }
                }
            }
        }
    }

    write_all_fd(STDOUT_FILENO, "\033[?25h\033[?1049l", 14);
    if (have_tio) {
        tcsetattr(STDIN_FILENO, TCSANOW, &orig_tio);
    }
    return 0;
}

[[maybe_unused]] static int run_echctl_pulse(int duration_sec, const char *shm_path) {
    if (duration_sec <= 0) {
        duration_sec = DEFAULT_PULSE_SEC;
    }

    echelon_shm_buffer_t snap;
    if (!read_latest_shm_snapshot(shm_path, &snap)) {
        const char *err = "[ ! ] echctl pulse: cannot read /run/echelon/state.shm (is echelond running?)\n";
        write_all_fd(STDERR_FILENO, err, strlen(err));
        return 1;
    }

    ech_ui_style_t st = ech_detect_style(STDOUT_FILENO);
    bool tty_in  = isatty(STDIN_FILENO) != 0;
    bool tty_out = isatty(STDOUT_FILENO) != 0;

    uint32_t base_restarts[MAX_SERVICES];
    int base_count = static_cast<int>(snap.active_slots);
    if (base_count > MAX_SERVICES) base_count = MAX_SERVICES;
    for (int i = 0; i < base_count; ++i) {
        base_restarts[i] = snap.entries[i].restart_count;
    }

    struct termios orig_tio, raw_tio;
    bool have_tio = false;
    if (tty_in && tty_out) {
        have_tio = (tcgetattr(STDIN_FILENO, &orig_tio) == 0);
        if (have_tio) {
            raw_tio = orig_tio;
            raw_tio.c_lflag &= ~(ICANON | ECHO);
            raw_tio.c_cc[VMIN]  = 0;
            raw_tio.c_cc[VTIME] = 0;
            tcsetattr(STDIN_FILENO, TCSANOW, &raw_tio);
        }
        write_all_fd(STDOUT_FILENO, "\033[?1049h\033[?25l", 14);
    }

    g_ui_interrupted = 0;
    signal(SIGINT, ui_sig_handler);
    signal(SIGTERM, ui_sig_handler);

    uint64_t start_ms = monotonic_ms_u64();
    uint64_t total_ms = static_cast<uint64_t>(duration_sec) * 1000ULL;
    bool fault_seen   = false;
    bool user_aborted = false;
    char fault_unit[ECHELON_NAME_MAX];
    fault_unit[0] = '\0';
    int tick_phase = 0;
    static char frame[16384];

    for (;;) {
        if (g_ui_interrupted) {
            user_aborted = true;
            break;
        }
        uint64_t now_ms = monotonic_ms_u64();
        uint64_t elapsed_ms = (now_ms >= start_ms) ? (now_ms - start_ms) : 0u;

        if (!read_latest_shm_snapshot(shm_path, &snap)) {
            fault_seen = true;
            copy_cstr(fault_unit, sizeof(fault_unit), "state.shm");
            break;
        }

        int cur_count = static_cast<int>(snap.active_slots);
        if (cur_count > MAX_SERVICES) cur_count = MAX_SERVICES;
        for (int i = 0; i < cur_count; ++i) {
            const echelon_shm_entry_t &e = snap.entries[i];
            bool restart_delta = (i < base_count && e.restart_count > base_restarts[i]);
            if (svc_is_degraded(e.state, e.health_flags) || restart_delta) {
                fault_seen = true;
                if (fault_unit[0] == '\0') {
                    copy_cstr(fault_unit, sizeof(fault_unit), e.name);
                }
            }
        }

        if (tty_out) {
            size_t flen = render_shm_frame(frame, sizeof(frame), snap, st,
                                           "ECHELON PULSE SOAK MONITOR", -1, tick_phase++,
                                           true, elapsed_ms / 1000ULL,
                                           static_cast<uint64_t>(duration_sec), "");
            write_all_fd(STDOUT_FILENO, frame, flen);
        }

        if (elapsed_ms >= total_ms) {
            break;
        }

        if (tty_in) {
            struct pollfd pfd;
            pfd.fd      = STDIN_FILENO;
            pfd.events  = POLLIN;
            pfd.revents = 0;
            int prc = poll(&pfd, 1, 250);
            if (prc > 0 && (pfd.revents & POLLIN)) {
                char c = 0;
                if (read(STDIN_FILENO, &c, 1) == 1 && (c == 'q' || c == 'Q' || c == 3)) {
                    user_aborted = true;
                    break;
                }
            }
        } else {
            uint64_t rem_ms = total_ms - elapsed_ms;
            uint64_t nap_ms = rem_ms < 250u ? rem_ms : 250u;
            struct timespec ts;
            ts.tv_sec  = static_cast<time_t>(nap_ms / 1000u);
            ts.tv_nsec = static_cast<long>((nap_ms % 1000u) * 1000000u);
            nanosleep(&ts, nullptr);
        }
    }

    if (tty_in && tty_out) {
        write_all_fd(STDOUT_FILENO, "\033[?25h\033[?1049l", 14);
        if (have_tio) {
            tcsetattr(STDIN_FILENO, TCSANOW, &orig_tio);
        }
    }

    char verdict[256];
    char body[192];
    size_t bpos = 0;
    int total = static_cast<int>(snap.active_slots);
    if (total > MAX_SERVICES) total = MAX_SERVICES;

    if (!fault_seen && !user_aborted) {
        bpos = append_sv(body, sizeof(body), bpos, "Pulse nominal: ");
        bpos = append_int(body, sizeof(body), bpos, total);
        bpos = append_sv(body, sizeof(body), bpos, "/");
        bpos = append_int(body, sizeof(body), bpos, total);
        bpos = append_sv(body, sizeof(body), bpos, " services held for ");
        bpos = append_int(body, sizeof(body), bpos, duration_sec);
        bpos = append_sv(body, sizeof(body), bpos, "s");
        ech_fmt_nominal_footer(verdict, sizeof(verdict), &st, body);
        write_all_fd(STDOUT_FILENO, verdict, strlen(verdict));
        write_all_fd(STDOUT_FILENO, "\n", 1);
        return 0;
    }

    if (user_aborted) {
        bpos = append_sv(body, sizeof(body), bpos, "Pulse aborted by operator");
        ech_fmt_alert_footer(verdict, sizeof(verdict), &st, body);
        write_all_fd(STDERR_FILENO, verdict, strlen(verdict));
        write_all_fd(STDERR_FILENO, "\n", 1);
        return 130;
    }

    bpos = append_sv(body, sizeof(body), bpos, "Pulse fault detected on '");
    bpos = append_sv(body, sizeof(body), bpos, fault_unit[0] ? fault_unit : "unknown");
    bpos = append_sv(body, sizeof(body), bpos, "' during ");
    bpos = append_int(body, sizeof(body), bpos, duration_sec);
    bpos = append_sv(body, sizeof(body), bpos, "s soak");
    ech_fmt_alert_footer(verdict, sizeof(verdict), &st, body);
    write_all_fd(STDERR_FILENO, verdict, strlen(verdict));
    write_all_fd(STDERR_FILENO, "\n", 1);
    return 1;
}

} /* namespace echelon */

/* ==========================================================================
 * C89 <-> C++20 FFI Entry Points (echelond / service / echctl)
 * ========================================================================== */

#ifndef ECHELON_UNIT_TEST

extern "C" int omni_titan_daemon(int ipc_fd, int recover_mode) {
    echelon::g_titan.reset();
    return echelon::g_titan.run(ipc_fd, recover_mode);
}

extern "C" int omni_titan_main(int argc, char **argv) {
    using namespace echelon;

    if (argc < 2) {
        const char *usage =
            "Usage: echctl|service <list|status|hud|pulse [sec]|blame|tree|start|stop|restart|reload> [unit]\n";
        write_all_fd(STDERR_FILENO, usage, strlen(usage));
        return 1;
    }

    const char *cmd = argv[1];

    /* Zero-/proc A/B state.shm v2 interactive commands */
    if (strcmp(cmd, "hud") == 0) {
        const char *shm_override = (argc >= 4 && strcmp(argv[2], "--shm") == 0) ? argv[3] : nullptr;
        return run_echctl_hud(shm_override);
    }
    if (strcmp(cmd, "pulse") == 0) {
        int sec = DEFAULT_PULSE_SEC;
        const char *shm_override = nullptr;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--shm") == 0 && i + 1 < argc) {
                shm_override = argv[++i];
            } else {
                long v = strtol(argv[i], nullptr, 10);
                if (v > 0 && v <= 86400) {
                    sec = static_cast<int>(v);
                }
            }
        }
        return run_echctl_pulse(sec, shm_override);
    }

    ControlOp op = ControlOp::List;
    const char *target = nullptr;
    if (strcmp(cmd, "list") == 0) {
        op = ControlOp::List;
    } else if (strcmp(cmd, "blame") == 0) {
        op = ControlOp::Blame;
    } else if (strcmp(cmd, "tree") == 0) {
        op = ControlOp::Tree;
    } else if (strcmp(cmd, "status") == 0 && argc >= 3) {
        op = ControlOp::Status;
        target = argv[2];
    } else if (strcmp(cmd, "start") == 0 && argc >= 3) {
        op = ControlOp::Start;
        target = argv[2];
    } else if (strcmp(cmd, "stop") == 0 && argc >= 3) {
        op = ControlOp::Stop;
        target = argv[2];
    } else if (strcmp(cmd, "restart") == 0 && argc >= 3) {
        op = ControlOp::Restart;
        target = argv[2];
    } else if (strcmp(cmd, "reload") == 0 && argc >= 3) {
        op = ControlOp::Reload;
        target = argv[2];
    } else {
        const char *usage =
            "Usage: echctl|service <list|status|hud|pulse [sec]|blame|tree|start|stop|restart|reload> [unit]\n";
        write_all_fd(STDERR_FILENO, usage, strlen(usage));
        return 1;
    }

    uint32_t ui_flags = detect_client_ui_flags(STDOUT_FILENO);
    static char resp[16384];
    int rlen = send_control_rpc(op, target, ui_flags, resp, sizeof(resp));
    if (rlen < 0) {
        const char *err = "[ ! ] echctl: cannot connect to /run/echelon/titan.sock (is echelond running?)\n";
        write_all_fd(STDERR_FILENO, err, strlen(err));
        return 1;
    }
    write_all_fd(STDOUT_FILENO, resp, static_cast<size_t>(rlen));

    if (strstr(resp, "ERR:") != nullptr || strstr(resp, "[ ! ]") != nullptr) {
        return 1;
    }
    return 0;
}

#endif /* ECHELON_UNIT_TEST */
