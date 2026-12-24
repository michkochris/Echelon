/*******************************************************************************
 * Omnivault / Echelon (/INIT)
 * Deterministic Process Spawner Implementation (ISO C89, Zero Heap)
 *
 * - Filename:    omni_spawn.c
 * - Language:    ISO C89 (-std=c89 -pedantic -Wall -Wextra -Werror)
 * - Description: Zero-allocation child spawner supporting clone3(CLONE_INTO_CGROUP)
 *                WITHOUT CLONE_VM|CLONE_VFORK (safe COW address space for child
 *                pre-exec hygiene), cgroup2 directory recycling against
 *                torvalds/linux@8e35992, readiness/listen/log FD handoff,
 *                close_range with /proc/self/fd fallback, prctl comm naming,
 *                SIGPIPE reset, cleared sigmask, and non-blocking zombie reaping.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "omni_spawn.h"

#ifndef SYS_close_range
#define SYS_close_range 436
#endif

#ifndef CLOSE_RANGE_UNSHARE
#define CLOSE_RANGE_UNSHARE 2
#endif

#ifndef SYS_clone3
#define SYS_clone3 435
#endif

#ifndef CLONE_INTO_CGROUP
#define CLONE_INTO_CGROUP (((uint64_t)2u) << 32)
#endif

/* Portable C89 layout of Linux struct clone_args (88 bytes for cgroup field) */
struct omni_clone_args {
    uint64_t flags;
    uint64_t pidfd;
    uint64_t child_tid;
    uint64_t parent_tid;
    uint64_t exit_signal;
    uint64_t stack;
    uint64_t stack_size;
    uint64_t tls;
    uint64_t set_tid;
    uint64_t set_tid_size;
    uint64_t cgroup;
};

/* C89-strict layout for /proc/self/fd raw directory scan */
struct omni_proc_dirent64 {
    unsigned char  d_ino[8];
    unsigned char  d_off[8];
    unsigned short d_reclen;
    unsigned char  d_type;
    char           d_name[1];
};

static int set_nonblock_cloexec(int fd) {
    int flags;
    flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return -1;
    }
    flags = fcntl(fd, F_GETFD, 0);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

static int parse_fd_num(const char *s, int *out_fd) {
    long val;
    const char *p;

    if (s == NULL || s[0] == '\0') {
        return -1;
    }
    val = 0L;
    for (p = s; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') {
            return -1;
        }
        val = val * 10L + (long)(*p - '0');
        if (val > (long)INT_MAX) {
            return -1;
        }
    }
    *out_fd = (int)val;
    return 0;
}

static int build_cg_subpath(char *dst, size_t dst_sz,
                            const char *dir, const char *leaf) {
    size_t dlen;
    size_t llen;

    if (dst == NULL || dir == NULL || leaf == NULL) {
        return -EINVAL;
    }
    dlen = strlen(dir);
    llen = strlen(leaf);
    if (dlen == 0u || dlen + 1u + llen + 1u > dst_sz) {
        return -ENAMETOOLONG;
    }
    memcpy(dst, dir, dlen);
    dst[dlen] = '/';
    memcpy(dst + dlen + 1u, leaf, llen);
    dst[dlen + 1u + llen] = '\0';
    return 0;
}

static int write_small_file(const char *path, const char *content) {
    int fd;
    size_t len;
    ssize_t wr;

    if (path == NULL || content == NULL) {
        return -EINVAL;
    }
    fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return -errno;
    }
    len = strlen(content);
    wr = write(fd, content, len);
    close(fd);
    return (wr == (ssize_t)len) ? 0 : -EIO;
}

static size_t fmt_pid_str(char *dst, size_t dst_sz, pid_t pid) {
    char tmp[24];
    unsigned long v;
    size_t n;
    size_t i;

    if (dst == NULL || dst_sz < 2u || pid <= 0) {
        return 0u;
    }
    v = (unsigned long)pid;
    n = 0u;
    while (v > 0ul && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10ul));
        v /= 10ul;
    }
    if (n + 1u >= dst_sz) {
        n = dst_sz - 2u;
    }
    for (i = 0u; i < n; i++) {
        dst[i] = tmp[n - 1u - i];
    }
    dst[n++] = '\n';
    dst[n] = '\0';
    return n;
}

/*
 * cgroup2 Directory Preparation & Recycling (torvalds/linux@8e35992 mitigation):
 * Always attempts rmdir() before mkdir() to recycle empty zombie cgroup2
 * directories and avoid kernel cgroup inode / memcg buildup across restarts.
 * Writes memory.max, cpu.max, and pids.max when configured, silently ignoring
 * -ENOENT / -EACCES on un-delegated controllers.
 */
int omni_cgroup_prepare_limits(const char *cgroup_dir, const omni_cgroup_limits_t *limits) {
    char ctl_path[256];

    if (cgroup_dir == NULL || cgroup_dir[0] == '\0') {
        return -EINVAL;
    }

    /* Best-effort recycle of stale empty leaf directory */
    rmdir(cgroup_dir);

    if (mkdir(cgroup_dir, 0755) < 0) {
        if (errno != EEXIST) {
            return -errno;
        }
    }

    if (limits != NULL) {
        if (limits->memory_max != NULL && limits->memory_max[0] != '\0') {
            if (build_cg_subpath(ctl_path, sizeof(ctl_path), cgroup_dir, "memory.max") == 0) {
                (void)write_small_file(ctl_path, limits->memory_max);
            }
        }
        if (limits->cpu_max != NULL && limits->cpu_max[0] != '\0') {
            if (build_cg_subpath(ctl_path, sizeof(ctl_path), cgroup_dir, "cpu.max") == 0) {
                (void)write_small_file(ctl_path, limits->cpu_max);
            }
        }
        if (limits->pids_max != NULL && limits->pids_max[0] != '\0') {
            if (build_cg_subpath(ctl_path, sizeof(ctl_path), cgroup_dir, "pids.max") == 0) {
                (void)write_small_file(ctl_path, limits->pids_max);
            }
        }
    }

    return 0;
}

int omni_cgroup_prepare(const char *cgroup_dir, const char *memory_max) {
    omni_cgroup_limits_t lim;
    lim.memory_max = memory_max;
    lim.cpu_max    = NULL;
    lim.pids_max   = NULL;
    return omni_cgroup_prepare_limits(cgroup_dir, &lim);
}

/*
 * cgroup2 Kill & Recycle:
 * Reads <cgroup_dir>/cgroup.procs first and ONLY writes "1" to cgroup.kill if
 * at least one PID remains alive, avoiding redundant kernel teardown overhead.
 */
int omni_cgroup_kill_and_recycle(const char *cgroup_dir) {
    char procs_path[256];
    char kill_path[256];
    char buf[64];
    int fd;
    ssize_t n;
    int has_procs;
    ssize_t i;

    if (cgroup_dir == NULL || cgroup_dir[0] == '\0') {
        return -EINVAL;
    }

    has_procs = 0;
    if (build_cg_subpath(procs_path, sizeof(procs_path), cgroup_dir, "cgroup.procs") == 0) {
        fd = open(procs_path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            n = read(fd, buf, sizeof(buf));
            close(fd);
            for (i = 0; i < n; i++) {
                if (buf[i] >= '0' && buf[i] <= '9') {
                    has_procs = 1;
                    break;
                }
            }
        }
    }

    if (has_procs) {
        if (build_cg_subpath(kill_path, sizeof(kill_path), cgroup_dir, "cgroup.kill") == 0) {
            write_small_file(kill_path, "1\n");
        }
    }

    if (rmdir(cgroup_dir) < 0 && errno != ENOENT && errno != EBUSY) {
        return -errno;
    }
    return 0;
}

static int fd_is_preserved(int fd, const int *keep_list, size_t keep_count) {
    size_t i;
    for (i = 0u; i < keep_count; i++) {
        if (keep_list[i] == fd) {
            return 1;
        }
    }
    return 0;
}

static void close_fds_above_proc_fallback(int keep_min_fd,
                                          const int *keep_list,
                                          size_t keep_count) {
    int dir_fd;
    unsigned char buf[1024];

    dir_fd = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir_fd < 0) {
        int fd;
        int max_fd;
        max_fd = (int)sysconf(_SC_OPEN_MAX);
        if (max_fd < 64 || max_fd > 8192) {
            max_fd = 1024;
        }
        for (fd = keep_min_fd; fd < max_fd; fd++) {
            if (!fd_is_preserved(fd, keep_list, keep_count)) {
                close(fd);
            }
        }
        return;
    }

    for (;;) {
        long nread;
        int pos;

        nread = syscall(SYS_getdents64, dir_fd, buf, sizeof(buf));
        if (nread <= 0L) {
            break;
        }
        pos = 0;
        while (pos < (int)nread) {
            const struct omni_proc_dirent64 *ent;
            int fd_num;

            ent = (const struct omni_proc_dirent64 *)(buf + pos);
            if (ent->d_reclen == 0u) {
                pos = (int)nread;
                break;
            }
            if (parse_fd_num(ent->d_name, &fd_num) == 0) {
                if (fd_num >= keep_min_fd && fd_num != dir_fd &&
                    !fd_is_preserved(fd_num, keep_list, keep_count)) {
                    close(fd_num);
                }
            }
            pos += (int)ent->d_reclen;
        }
    }

    close(dir_fd);
}

static void close_leaked_fds(const int *keep_list, size_t keep_count) {
    int max_keep;
    size_t i;
    int can_fast_range;

    max_keep = 2;
    for (i = 0u; i < keep_count; i++) {
        if (keep_list[i] > max_keep) {
            max_keep = keep_list[i];
        }
    }

    /* If preserved FDs are contiguous starting at 3, close_range() in one syscall */
    can_fast_range = 1;
    if (max_keep > 6) {
        can_fast_range = 0;
    } else {
        int f;
        for (f = 3; f <= max_keep; f++) {
            if (!fd_is_preserved(f, keep_list, keep_count)) {
                can_fast_range = 0;
                break;
            }
        }
    }

    if (can_fast_range) {
        int keep_min;
        keep_min = max_keep + 1;
        if (syscall(SYS_close_range, (unsigned int)keep_min, ~0u, CLOSE_RANGE_UNSHARE) == 0L) {
            return;
        }
        if (errno == EPERM || errno == EINVAL) {
            if (syscall(SYS_close_range, (unsigned int)keep_min, ~0u, 0u) == 0L) {
                return;
            }
        }
    }

    close_fds_above_proc_fallback(3, keep_list, keep_count);
}

static void set_child_comm(const char *comm) {
    char comm_buf[OMNI_SPAWN_COMM_MAX + 1];
    size_t len;

    if (comm == NULL || comm[0] == '\0') {
        return;
    }
    memset(comm_buf, 0, sizeof(comm_buf));
    len = strlen(comm);
    if (len > OMNI_SPAWN_COMM_MAX) {
        len = OMNI_SPAWN_COMM_MAX;
    }
    memcpy(comm_buf, comm, len);
    prctl(PR_SET_NAME, (unsigned long)comm_buf, 0ul, 0ul, 0ul);
}

/*
 * Safe cgroup2-aware fork:
 * Uses clone3(CLONE_INTO_CGROUP) WITHOUT CLONE_VM | CLONE_VFORK so the child
 * receives a clean copy-on-write address space for FD rewiring, setsid, prctl,
 * and signal cleanup without risking corruption of the parent supervisor.
 */
static pid_t spawn_child_process(int cgroup_fd, int *out_used_clone3) {
    pid_t pid;

    if (out_used_clone3 != NULL) {
        *out_used_clone3 = 0;
    }

    if (cgroup_fd >= 0) {
        struct omni_clone_args cl_args;
        long ret;

        memset(&cl_args, 0, sizeof(cl_args));
        cl_args.flags       = CLONE_INTO_CGROUP; /* Explicitly NO CLONE_VM / CLONE_VFORK */
        cl_args.exit_signal = (uint64_t)SIGCHLD;
        cl_args.cgroup      = (uint64_t)(unsigned int)cgroup_fd;

        ret = syscall(SYS_clone3, &cl_args, (size_t)sizeof(cl_args));
        if (ret >= 0L) {
            if (out_used_clone3 != NULL) {
                *out_used_clone3 = 1;
            }
            return (pid_t)ret;
        }
        if (errno != ENOSYS && errno != EPERM && errno != EINVAL && errno != EOPNOTSUPP) {
            return -1;
        }
    }

    pid = fork();
    return pid;
}

/* Safely move an FD onto a target slot without clobbering sibling source FDs. */
static int dup_keep_fd(int src_fd, int dst_fd) {
    if (src_fd < 0 || dst_fd < 0) {
        return -1;
    }
    if (src_fd != dst_fd) {
        if (dup2(src_fd, dst_fd) < 0) {
            return -1;
        }
    }
    if (fcntl(dst_fd, F_SETFD, 0) < 0) {
        return -1;
    }
    return 0;
}

int omni_spawn_exec(const omni_spawn_opts_t *opts, omni_spawn_result_t *out) {
    int sv[2];
    int parent_fd;
    int child_fd;
    int cgroup_fd;
    int used_clone3;
    pid_t pid;
    const char *exe;
    char * const *child_argv;
    char * const *child_envp;
    char *default_argv[2];
    char *default_envp[2];
    char path_env[80];

    if (out != NULL) {
        out->pid                = -1;
        out->tier0_fd           = -1;
        out->used_clone3_cgroup = 0;
    }
    if (opts == NULL || out == NULL) {
        return -EINVAL;
    }

    sv[0]       = -1;
    sv[1]       = -1;
    parent_fd   = -1;
    child_fd    = -1;
    cgroup_fd   = -1;
    used_clone3 = 0;

    if (opts->want_tier0_ipc) {
        if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) {
            return -errno;
        }
        if (set_nonblock_cloexec(sv[0]) < 0) {
            int saved = errno;
            close(sv[0]);
            close(sv[1]);
            return -saved;
        }
        parent_fd = sv[0];
        child_fd  = sv[1];
    }

    if (opts->cgroup_dir != NULL && opts->cgroup_dir[0] != '\0') {
        cgroup_fd = open(opts->cgroup_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    }

    strcpy(path_env, "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin");
    default_argv[0] = (char *)(opts->exe_path != NULL ? opts->exe_path : "/proc/self/exe");
    default_argv[1] = NULL;
    default_envp[0] = path_env;
    default_envp[1] = NULL;

    exe        = (opts->exe_path != NULL) ? opts->exe_path : "/proc/self/exe";
    child_argv = (opts->argv != NULL) ? opts->argv : default_argv;
    child_envp = (opts->envp != NULL) ? opts->envp : default_envp;

    pid = spawn_child_process(cgroup_fd, &used_clone3);
    if (pid < 0) {
        int saved = errno;
        if (cgroup_fd >= 0) close(cgroup_fd);
        if (parent_fd >= 0) close(parent_fd);
        if (child_fd >= 0)  close(child_fd);
        return -saved;
    }

    if (pid == 0) {
        sigset_t empty_mask;
        int keep_list[5];
        size_t keep_count;
        int reloc_min;
        int t_src;
        int r_src;
        int l_src;
        int log_src;
        int wd_src;

        keep_count = 0u;
        if (cgroup_fd >= 0) {
            close(cgroup_fd);
        }
        if (parent_fd >= 0) {
            close(parent_fd);
        }

        /* Compute relocation floor strictly above all requested target FD slots */
        reloc_min = 20;
        if (child_fd >= 0 && OMNI_SPAWN_TIER0_FD >= reloc_min) {
            reloc_min = OMNI_SPAWN_TIER0_FD + 1;
        }
        if (opts->pass_ready_fd && opts->ready_fd_dst >= reloc_min) {
            reloc_min = opts->ready_fd_dst + 1;
        }
        if (opts->pass_listen_fd && opts->listen_fd_dst >= reloc_min) {
            reloc_min = opts->listen_fd_dst + 1;
        }
        if (opts->pass_watchdog_fd && opts->watchdog_fd_dst >= reloc_min) {
            reloc_min = opts->watchdog_fd_dst + 1;
        }

        /*
         * Relocate ALL active source FDs above reloc_min WITHOUT closing originals:
         * - Guarantees src != dst for every target slot (avoiding dup2(x, x) CLOEXEC no-op)
         * - Preserves aliased/duplicate source FDs until all copies are created
         * - All temporary >= reloc_min FDs are swept cleanly by close_leaked_fds()
         */
        t_src   = child_fd;
        r_src   = (opts->pass_ready_fd && opts->ready_fd_src >= 0) ? opts->ready_fd_src : -1;
        l_src   = (opts->pass_listen_fd && opts->listen_fd_src >= 0) ? opts->listen_fd_src : -1;
        log_src = (opts->pass_log_fd && opts->log_fd_src >= 0) ? opts->log_fd_src : -1;
        wd_src  = (opts->pass_watchdog_fd && opts->watchdog_fd_src >= 0) ? opts->watchdog_fd_src : -1;

        if (t_src >= 0) {
            int moved = fcntl(t_src, F_DUPFD_CLOEXEC, reloc_min);
            if (moved < 0) {
                _exit(126);
            }
            t_src = moved;
        }
        if (r_src >= 0) {
            int moved = fcntl(r_src, F_DUPFD_CLOEXEC, reloc_min);
            if (moved < 0) {
                _exit(126);
            }
            r_src = moved;
        }
        if (l_src >= 0) {
            int moved = fcntl(l_src, F_DUPFD_CLOEXEC, reloc_min);
            if (moved < 0) {
                _exit(126);
            }
            l_src = moved;
        }
        if (log_src >= 0) {
            int moved = fcntl(log_src, F_DUPFD_CLOEXEC, reloc_min);
            if (moved < 0) {
                _exit(126);
            }
            log_src = moved;
        }
        if (wd_src >= 0) {
            int moved = fcntl(wd_src, F_DUPFD_CLOEXEC, reloc_min);
            if (moved < 0) {
                _exit(126);
            }
            wd_src = moved;
        }

        /* Optional log pipe redirection to stdout/stderr */
        if (log_src >= 0) {
            if (dup_keep_fd(log_src, STDOUT_FILENO) < 0 ||
                dup_keep_fd(log_src, STDERR_FILENO) < 0) {
                _exit(126);
            }
        }

        if (t_src >= 0) {
            if (dup_keep_fd(t_src, OMNI_SPAWN_TIER0_FD) < 0) {
                _exit(126);
            }
            keep_list[keep_count++] = OMNI_SPAWN_TIER0_FD;
        }
        if (r_src >= 0 && opts->ready_fd_dst >= 3) {
            if (dup_keep_fd(r_src, opts->ready_fd_dst) < 0) {
                _exit(126);
            }
            keep_list[keep_count++] = opts->ready_fd_dst;
        }
        if (l_src >= 0 && opts->listen_fd_dst >= 3) {
            if (dup_keep_fd(l_src, opts->listen_fd_dst) < 0) {
                _exit(126);
            }
            keep_list[keep_count++] = opts->listen_fd_dst;
        }
        if (wd_src >= 0 && opts->watchdog_fd_dst >= 3) {
            if (dup_keep_fd(wd_src, opts->watchdog_fd_dst) < 0) {
                _exit(126);
            }
            keep_list[keep_count++] = opts->watchdog_fd_dst;
        }

        close_leaked_fds(keep_list, keep_count);

        if (opts->detach_session) {
            setsid();
        }
        if (opts->pgid > 0) {
            setpgid(0, opts->pgid);
        } else if (opts->pgid == 0 && !opts->detach_session) {
            setpgid(0, 0);
        }

        set_child_comm(opts->comm_name);

        /* Reset SIGPIPE to default for standard userland utilities */
        signal(SIGPIPE, SIG_DFL);

        /* Clear inherited signal mask so daemons receive SIGTERM/SIGCHLD */
        sigemptyset(&empty_mask);
        sigprocmask(SIG_SETMASK, &empty_mask, NULL);

        execve(exe, child_argv, child_envp);
        _exit(127);
    }

    /* Fallback cgroup placement if clone3(CLONE_INTO_CGROUP) was unavailable */
    if (!used_clone3 && opts->cgroup_dir != NULL && opts->cgroup_dir[0] != '\0') {
        char procs_path[256];
        char pid_line[24];
        if (build_cg_subpath(procs_path, sizeof(procs_path), opts->cgroup_dir, "cgroup.procs") == 0 &&
            fmt_pid_str(pid_line, sizeof(pid_line), pid) > 0u) {
            write_small_file(procs_path, pid_line);
        }
    }

    if (cgroup_fd >= 0) {
        close(cgroup_fd);
    }
    if (child_fd >= 0) {
        close(child_fd);
    }

    out->pid                = pid;
    out->tier0_fd           = parent_fd;
    out->used_clone3_cgroup = used_clone3;
    return 0;
}

int omni_reap_children(pid_t tracked_pid, int *tracked_status) {
    int reaped;

    reaped = 0;
    for (;;) {
        int status;
        pid_t pid;

        status = 0;
        pid = waitpid(-1, &status, WNOHANG);
        if (pid <= 0) {
            if (pid < 0 && errno == EINTR) {
                continue;
            }
            break;
        }
        reaped++;
        if (tracked_pid > 0 && pid == tracked_pid && tracked_status != NULL) {
            *tracked_status = status;
        }
    }
    return reaped;
}
