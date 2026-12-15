/*******************************************************************************
 * Omnivault / Echelon (/INIT)
 * Deterministic Process Spawner Implementation (ISO C89, Zero Heap)
 *
 * - Filename:    omni_spawn.c
 * - Language:    ISO C89 (-std=c89 -pedantic -Wall -Wextra -Werror)
 * - Description: Zero-allocation child spawner enforcing CLOEXEC, Tier 0
 *                FD 3 handoff, close_range with /proc/self/fd fallback,
 *                prctl comm naming, SIGPIPE reset, cleared sigmask, and
 *                non-blocking zombie reaping.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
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

static void close_fds_above_proc_fallback(int keep_min_fd, int extra_skip_fd) {
    int dir_fd;
    unsigned char buf[1024];

    dir_fd = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir_fd < 0) {
        int fd;
        int max_fd;
        max_fd = (int)sysconf(_SC_OPEN_MAX);
        if (max_fd < 64 || max_fd > 4096) {
            max_fd = 1024;
        }
        for (fd = keep_min_fd; fd < max_fd; fd++) {
            if (fd != extra_skip_fd) {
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
                if (fd_num >= keep_min_fd && fd_num != dir_fd && fd_num != extra_skip_fd) {
                    close(fd_num);
                }
            }
            pos += (int)ent->d_reclen;
        }
    }

    close(dir_fd);
}

static void close_leaked_fds(int child_tier0_fd) {
    int keep_min;

    keep_min = (child_tier0_fd >= 0) ? (OMNI_SPAWN_TIER0_FD + 1) : 3;

    if (syscall(SYS_close_range, (unsigned int)keep_min, ~0u, CLOSE_RANGE_UNSHARE) == 0L) {
        return;
    }
    if (errno == EPERM || errno == EINVAL) {
        if (syscall(SYS_close_range, (unsigned int)keep_min, ~0u, 0u) == 0L) {
            return;
        }
    }

    close_fds_above_proc_fallback(keep_min, child_tier0_fd);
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

int omni_spawn_exec(const omni_spawn_opts_t *opts, omni_spawn_result_t *out) {
    int sv[2];
    int parent_fd;
    int child_fd;
    pid_t pid;
    const char *exe;
    char * const *child_argv;
    char * const *child_envp;
    char *default_argv[2];
    char *default_envp[2];
    char path_env[80];

    if (out != NULL) {
        out->pid      = -1;
        out->tier0_fd = -1;
    }
    if (opts == NULL || out == NULL) {
        return -EINVAL;
    }

    sv[0]     = -1;
    sv[1]     = -1;
    parent_fd = -1;
    child_fd  = -1;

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

    strcpy(path_env, "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin");
    default_argv[0] = (char *)(opts->exe_path != NULL ? opts->exe_path : "/proc/self/exe");
    default_argv[1] = NULL;
    default_envp[0] = path_env;
    default_envp[1] = NULL;

    exe        = (opts->exe_path != NULL) ? opts->exe_path : "/proc/self/exe";
    child_argv = (opts->argv != NULL) ? opts->argv : default_argv;
    child_envp = (opts->envp != NULL) ? opts->envp : default_envp;

    pid = fork();
    if (pid < 0) {
        int saved = errno;
        if (parent_fd >= 0) close(parent_fd);
        if (child_fd >= 0)  close(child_fd);
        return -saved;
    }

    if (pid == 0) {
        sigset_t empty_mask;

        if (parent_fd >= 0) {
            close(parent_fd);
        }

        if (child_fd >= 0) {
            if (child_fd != OMNI_SPAWN_TIER0_FD) {
                if (dup2(child_fd, OMNI_SPAWN_TIER0_FD) < 0) {
                    _exit(126);
                }
                close(child_fd);
            }
            /* Keep FD 3 open across execve() for Tier 0 IPC */
            if (fcntl(OMNI_SPAWN_TIER0_FD, F_SETFD, 0) < 0) {
                _exit(126);
            }
        }

        close_leaked_fds(child_fd >= 0 ? OMNI_SPAWN_TIER0_FD : -1);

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

    if (child_fd >= 0) {
        close(child_fd);
    }

    out->pid      = pid;
    out->tier0_fd = parent_fd;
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
