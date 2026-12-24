/*******************************************************************************
 * Omnivault / Echelon (/INIT)
 * Shared A/B Ping-Pong State Table, SCM_RIGHTS FD-Store Framing & PID Verifier
 *
 * - Filename:    omni_echelon_shm.h
 * - Layer Tier:  Tier 1 <-> Tier 2 Recovery Contract
 * - Language:    ANSI C89 / C++20 Compatible (Zero Heap Allocation, Zero stdio)
 * - Description: Defines the A/B double-buffered /run/echelon/state.shm table
 *                surviving mid-write SIGKILL, the ECFD SCM_RIGHTS descriptor
 *                store protocol between Titan and Solarus, and post-pidfd_open
 *                /proc/<pid>/cgroup + start_ticks ownership verification.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#ifndef OMNI_ECHELON_SHM_H
#define OMNI_ECHELON_SHM_H

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__GNUC__) || defined(__clang__)
#define ECHELON_MAYBE_UNUSED __attribute__((unused))
#else
#define ECHELON_MAYBE_UNUSED
#endif

#define ECHELON_SHM_PATH        "/run/echelon/state.shm"
#define ECHELON_SHM_MAGIC       0x45435348u /* "ECSH" */
#define ECHELON_SHM_VERSION     2u
#define ECHELON_MAX_SERVICES    256
#define ECHELON_NAME_MAX        64

/* SCM_RIGHTS FD-Store protocol framing (distinct 24-byte frame vs 16-byte ECHB) */
#define ECHELON_FD_MSG_MAGIC    0x45434644u /* "ECFD" */

#define ECHELON_FD_OP_STORE         1u
#define ECHELON_FD_OP_RESTORE       2u
#define ECHELON_FD_OP_DROP          3u
#define ECHELON_FD_OP_RESTORE_REPLY 4u

#define ECHELON_FD_KIND_READY    1u
#define ECHELON_FD_KIND_LISTEN   2u
#define ECHELON_FD_KIND_LOG      3u
#define ECHELON_FD_KIND_WATCHDOG 4u

/* Service lifecycle states mirrored in state.shm (aligned with utility_state) */
#define ECHELON_SVC_STOPPED     0u
#define ECHELON_SVC_STARTING    1u
#define ECHELON_SVC_READY       2u
#define ECHELON_SVC_RELOADING   3u
#define ECHELON_SVC_BACKOFF     4u
#define ECHELON_SVC_FAILED      5u
#define ECHELON_SVC_STOPPING    6u

/* Per-service health & telemetry bitflags mirrored in state.shm v2 */
#define ECHELON_HEALTH_WATCHDOG_ON  (1u << 0)
#define ECHELON_HEALTH_STALLED      (1u << 1)
#define ECHELON_HEALTH_CYCLE        (1u << 2)
#define ECHELON_HEALTH_ELF_INVALID  (1u << 3)

typedef struct echelon_shm_entry {
    char     name[ECHELON_NAME_MAX];
    int32_t  pid;
    uint32_t state;
    uint64_t start_ticks;
    uint32_t cgroup_gen;
    uint32_t restart_count;
    uint32_t stored_fd_tag;
    uint32_t flags;
    uint64_t launch_ms;
    uint64_t ready_ms;
    uint64_t last_wd_ms;
    uint32_t watchdog_ms;
    uint32_t health_flags;
} echelon_shm_entry_t;

typedef struct echelon_shm_buffer {
    uint32_t            magic;
    uint32_t            version;
    uint64_t            generation;
    uint64_t            supervisor_boot_ms;
    uint32_t            active_slots;
    uint32_t            reserved;
    echelon_shm_entry_t entries[ECHELON_MAX_SERVICES];
    uint32_t            crc32; /* Written LAST after memory barrier */
} echelon_shm_buffer_t;

/* A/B ping-pong table: Titan writes inactive slot; recovery picks valid max(generation) */
typedef struct echelon_shm_table {
    echelon_shm_buffer_t slots[2];
} echelon_shm_table_t;

typedef struct echelon_fd_msg {
    uint32_t magic;        /* ECHELON_FD_MSG_MAGIC ("ECFD") */
    uint32_t op;           /* STORE / RESTORE / DROP / RESTORE_REPLY */
    uint32_t service_hash; /* FNV-1a 32-bit hash of unit name */
    uint32_t fd_kind;      /* READY / LISTEN / LOG */
    int32_t  status;       /* 0 on success, -errno on error */
    uint32_t reserved;
} echelon_fd_msg_t;

typedef char echelon_fd_msg_size_check[(sizeof(echelon_fd_msg_t) == 24) ? 1 : -1];

static ECHELON_MAYBE_UNUSED uint32_t echelon_shm_crc32(const unsigned char *buf, size_t len) {
    uint32_t crc;
    size_t i;
    int b;

    crc = 0xFFFFFFFFu;
    for (i = 0u; i < len; i++) {
        crc ^= (uint32_t)buf[i];
        for (b = 0; b < 8; b++) {
            if (crc & 1u) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

static ECHELON_MAYBE_UNUSED uint32_t echelon_fnv1a_hash(const char *s) {
    uint32_t h;
    const unsigned char *p;

    h = 2166136261u;
    if (s == NULL) {
        return h;
    }
    for (p = (const unsigned char *)s; *p != '\0'; p++) {
        h ^= (uint32_t)(*p);
        h *= 16777619u;
    }
    return h;
}

static ECHELON_MAYBE_UNUSED uint32_t echelon_shm_compute_buf_crc(const echelon_shm_buffer_t *slot) {
    return echelon_shm_crc32((const unsigned char *)slot,
                             offsetof(echelon_shm_buffer_t, crc32));
}

static ECHELON_MAYBE_UNUSED int echelon_shm_slot_valid(const echelon_shm_buffer_t *slot) {
    uint32_t magic;
    uint32_t crc;

    if (slot == NULL) {
        return 0;
    }
    magic = *(const volatile uint32_t *)&slot->magic;
    crc   = *(const volatile uint32_t *)&slot->crc32;
    __sync_synchronize();

    if (magic != ECHELON_SHM_MAGIC ||
        slot->version != ECHELON_SHM_VERSION ||
        slot->active_slots > (uint32_t)ECHELON_MAX_SERVICES) {
        return 0;
    }
    return (crc == echelon_shm_compute_buf_crc(slot)) ? 1 : 0;
}

/*
 * Race-free reader for live concurrent inspection (Solarus / echctl while Titan runs):
 * Copies the A/B slot into a caller-owned local buffer with full memory barriers
 * before verifying magic, version, and CRC32 on the immutable local copy.
 */
static ECHELON_MAYBE_UNUSED int echelon_shm_read_snapshot(const echelon_shm_table_t *tbl,
                                                          int slot_idx,
                                                          echelon_shm_buffer_t *out_local) {
    const echelon_shm_buffer_t *src;
    uint32_t crc_before;
    uint32_t crc_after;
    uint64_t gen_before;
    uint64_t gen_after;

    if (tbl == NULL || out_local == NULL || (slot_idx != 0 && slot_idx != 1)) {
        return 0;
    }
    src = &tbl->slots[slot_idx];
    crc_before = *(const volatile uint32_t *)&src->crc32;
    gen_before = *(const volatile uint64_t *)&src->generation;
    __sync_synchronize();

    memcpy(out_local, src, sizeof(*out_local));
    __sync_synchronize();

    crc_after = *(const volatile uint32_t *)&src->crc32;
    gen_after = *(const volatile uint64_t *)&src->generation;
    if (crc_before != crc_after || gen_before != gen_after) {
        return 0;
    }
    if (out_local->magic != ECHELON_SHM_MAGIC ||
        out_local->version != ECHELON_SHM_VERSION ||
        out_local->active_slots > (uint32_t)ECHELON_MAX_SERVICES) {
        return 0;
    }
    return (out_local->crc32 == echelon_shm_compute_buf_crc(out_local)) ? 1 : 0;
}

/* Returns 0 or 1 for the valid slot with highest generation, or -1 if none valid. */
static ECHELON_MAYBE_UNUSED int echelon_shm_pick_latest(const echelon_shm_table_t *tbl) {
    int v0;
    int v1;

    if (tbl == NULL) {
        return -1;
    }
    v0 = echelon_shm_slot_valid(&tbl->slots[0]);
    v1 = echelon_shm_slot_valid(&tbl->slots[1]);

    if (v0 && v1) {
        return (tbl->slots[1].generation >= tbl->slots[0].generation) ? 1 : 0;
    }
    if (v0) {
        return 0;
    }
    if (v1) {
        return 1;
    }
    return -1;
}

/*
 * Writes a snapshot into the inactive A/B slot with strict ARM64/x86_64 ordering:
 *   1. Invalidate magic & crc32 via volatile 32-bit stores + full barrier
 *   2. Copy payload + version + generation + full barrier
 *   3. Publish magic via volatile store + full barrier
 *   4. Publish crc32 LAST via volatile store + full barrier
 */
static ECHELON_MAYBE_UNUSED int echelon_shm_commit(echelon_shm_table_t *tbl, const echelon_shm_buffer_t *src) {
    int latest;
    int target;
    uint64_t next_gen;
    echelon_shm_buffer_t *dst;
    uint32_t crc;

    if (tbl == NULL || src == NULL) {
        return -EINVAL;
    }

    latest = echelon_shm_pick_latest(tbl);
    if (latest < 0) {
        target = 0;
        next_gen = 1u;
    } else {
        target = (latest == 0) ? 1 : 0;
        next_gen = tbl->slots[latest].generation + 1u;
    }

    dst = &tbl->slots[target];
    /* Step 1: Invalidate target slot via single-instruction volatile stores */
    *(volatile uint32_t *)&dst->crc32 = 0u;
    *(volatile uint32_t *)&dst->magic = 0u;
    __sync_synchronize();

    /* Step 2: Copy payload (bytes after magic up to crc32) */
    memcpy(&dst->version, &src->version,
           offsetof(echelon_shm_buffer_t, crc32) - offsetof(echelon_shm_buffer_t, version));
    dst->version    = ECHELON_SHM_VERSION;
    dst->generation = next_gen;
    __sync_synchronize();

    /* Step 3: Publish magic via volatile store, compute CRC, then publish crc32 LAST */
    *(volatile uint32_t *)&dst->magic = ECHELON_SHM_MAGIC;
    __sync_synchronize();

    crc = echelon_shm_compute_buf_crc(dst);
    __sync_synchronize();
    *(volatile uint32_t *)&dst->crc32 = crc;
    __sync_synchronize();

    return target;
}

/* Format positive integer into buffer without stdio (returns length written). */
static size_t echelon_fmt_uint(char *dst, size_t dst_sz, unsigned long val) {
    char tmp[32];
    size_t n;
    size_t i;

    if (dst == NULL || dst_sz < 2u) {
        return 0u;
    }
    n = 0u;
    if (val == 0ul) {
        tmp[n++] = '0';
    } else {
        while (val > 0ul && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (val % 10ul));
            val /= 10ul;
        }
    }
    if (n >= dst_sz) {
        n = dst_sz - 1u;
    }
    for (i = 0u; i < n; i++) {
        dst[i] = tmp[n - 1u - i];
    }
    dst[n] = '\0';
    return n;
}

/* Build "/proc/<pid>/<leaf>" without stdio or heap allocation. */
static int echelon_build_proc_path(char *out, size_t out_sz, pid_t pid, const char *leaf) {
    char pid_buf[24];
    size_t plen;
    size_t llen;
    size_t pos;

    if (out == NULL || pid <= 0 || leaf == NULL) {
        return -EINVAL;
    }
    plen = echelon_fmt_uint(pid_buf, sizeof(pid_buf), (unsigned long)pid);
    llen = strlen(leaf);
    if (6u + plen + 1u + llen + 1u > out_sz) {
        return -ENAMETOOLONG;
    }
    pos = 0u;
    memcpy(out + pos, "/proc/", 6u);
    pos += 6u;
    memcpy(out + pos, pid_buf, plen);
    pos += plen;
    out[pos++] = '/';
    memcpy(out + pos, leaf, llen);
    pos += llen;
    out[pos] = '\0';
    return 0;
}

/* Reads field 22 (starttime in kernel clock ticks) from /proc/<pid>/stat. */
static int echelon_read_proc_start_ticks(pid_t pid, uint64_t *out_ticks) {
    char path[64];
    char buf[1024];
    int fd;
    ssize_t n;
    const char *rparen;
    const char *p;
    int field;
    uint64_t val;

    if (out_ticks == NULL || pid <= 0) {
        return -EINVAL;
    }
    *out_ticks = 0u;

    if (echelon_build_proc_path(path, sizeof(path), pid, "stat") < 0) {
        return -EINVAL;
    }

    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -errno;
    }
    n = read(fd, buf, sizeof(buf) - 1u);
    close(fd);
    if (n <= 0) {
        return -ESRCH;
    }
    buf[n] = '\0';

    /* Find the LAST ')' to safely skip comm names containing spaces or parens */
    rparen = strrchr(buf, ')');
    if (rparen == NULL || rparen[1] != ' ') {
        return -EINVAL;
    }

    /* Field 3 starts immediately after ") "; field 22 is index 22 (19 spaces after field 3) */
    p = rparen + 2;
    field = 3;
    while (*p != '\0' && field < 22) {
        if (*p == ' ') {
            field++;
        }
        p++;
    }
    if (field != 22 || *p < '0' || *p > '9') {
        return -EINVAL;
    }

    val = 0u;
    while (*p >= '0' && *p <= '9') {
        val = val * 10u + (uint64_t)(*p - '0');
        p++;
    }

    *out_ticks = val;
    return 0;
}

/*
 * Post-pidfd_open() Guardrail:
 * Verifies that `pid` was NOT recycled by the kernel during Titan recovery by
 * checking BOTH:
 *   1. /proc/<pid>/stat field 22 (start_ticks) == expected_start_ticks
 *   2. /proc/<pid>/cgroup matches "/echelon/<unit_name>" (when cgroup2 active)
 * Returns 1 if ownership is verified, 0 if mismatched or process disappeared.
 */
static ECHELON_MAYBE_UNUSED int echelon_verify_pid_ownership(pid_t pid,
                                        const char *unit_name,
                                        uint64_t expected_start_ticks,
                                        int require_cgroup_match) {
    uint64_t actual_ticks;
    char path[64];
    char buf[512];
    char needle[128];
    int fd;
    ssize_t n;
    size_t ulen;

    if (pid <= 0 || unit_name == NULL || unit_name[0] == '\0') {
        return 0;
    }

    actual_ticks = 0u;
    if (echelon_read_proc_start_ticks(pid, &actual_ticks) < 0) {
        return 0;
    }
    if (expected_start_ticks > 0u && actual_ticks != expected_start_ticks) {
        return 0;
    }

    if (echelon_build_proc_path(path, sizeof(path), pid, "cgroup") < 0) {
        return 0;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return require_cgroup_match ? 0 : 1;
    }
    n = read(fd, buf, sizeof(buf) - 1u);
    close(fd);
    if (n <= 0) {
        return require_cgroup_match ? 0 : 1;
    }
    buf[n] = '\0';

    ulen = strlen(unit_name);
    if (9u + ulen + 1u > sizeof(needle)) {
        return 0;
    }
    memcpy(needle, "/echelon/", 9u);
    memcpy(needle + 9u, unit_name, ulen);
    needle[9u + ulen] = '\0';

    if (strstr(buf, needle) != NULL) {
        return 1;
    }
    /* If process is in a DIFFERENT /echelon/<other> cgroup, always reject */
    if (strstr(buf, "/echelon/") != NULL) {
        return 0;
    }
    /* If cgroup2 wasn't available at spawn time, start_ticks match suffices unless required */
    return require_cgroup_match ? 0 : (expected_start_ticks > 0u ? 1 : 0);
}

#ifdef __cplusplus
}
#endif

#endif /* OMNI_ECHELON_SHM_H */
