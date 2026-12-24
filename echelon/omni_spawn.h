/*******************************************************************************
 * Omnivault / Echelon (/INIT)
 * Deterministic Process Spawner, FD Hygiene & Exec Pre-Flight (ISO C89)
 *
 * - Filename:    omni_spawn.h
 * - Language:    ISO C89 / C++20 FFI-Safe (Zero Heap Allocation)
 * - Description: Spawns child daemons/applets with optional Tier 0
 *                SOCK_SEQPACKET socketpair wired to fixed FD 3, prctl comm
 *                naming, close_range / /proc/self/fd cleanup above FD 3,
 *                SIGPIPE reset to SIG_DFL, cleared signal mask, and setsid().
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#ifndef OMNI_SPAWN_H
#define OMNI_SPAWN_H

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OMNI_SPAWN_TIER0_FD   3
#define OMNI_SPAWN_COMM_MAX   15

typedef struct omni_spawn_opts {
    const char        *exe_path;       /* Defaults to "/proc/self/exe" if NULL  */
    const char        *comm_name;      /* <= 15 chars for prctl(PR_SET_NAME)    */
    char * const      *argv;           /* NULL-terminated argument vector       */
    char * const      *envp;           /* NULL-terminated environment vector    */
    int                want_tier0_ipc; /* 1 = create SOCK_SEQPACKET pair        */
    int                detach_session; /* 1 = setsid() away from console TTY    */
    pid_t              pgid;           /* 0 = new pgrp in child, >0 = join      */
    const char        *cgroup_dir;     /* Optional cgroup2 leaf dir for clone3  */
    int                pass_ready_fd;  /* 1 = dup2(ready_fd_src -> ready_fd_dst)*/
    int                ready_fd_src;   /* Write end of readiness notification   */
    int                ready_fd_dst;   /* Target FD inside child (e.g. 3 or 4)  */
    int                pass_listen_fd; /* 1 = dup2(listen_fd_src->listen_fd_dst)*/
    int                listen_fd_src;  /* Pre-bound socket activation FD        */
    int                listen_fd_dst;  /* Target FD inside child (e.g. 3 or 5)  */
    int                pass_log_fd;       /* 1 = wire log_fd_src to stdout/stderr  */
    int                log_fd_src;        /* Write end of log pipe                 */
    int                pass_watchdog_fd;  /* 1 = dup2(watchdog_fd_src->dst)        */
    int                watchdog_fd_src;   /* Write end of watchdog heartbeat pipe  */
    int                watchdog_fd_dst;   /* Target FD inside child (e.g. 3..64)   */
} omni_spawn_opts_t;

typedef struct omni_cgroup_limits {
    const char        *memory_max; /* Written to memory.max (optional) */
    const char        *cpu_max;    /* Written to cpu.max    (optional) */
    const char        *pids_max;   /* Written to pids.max   (optional) */
} omni_cgroup_limits_t;

typedef struct omni_spawn_result {
    pid_t pid;      /* Child PID (> 0 on success)                    */
    int   tier0_fd; /* Parent-side socketpair FD (-1 if not requested)*/
    int   used_clone3_cgroup; /* 1 if spawned directly via clone3(CLONE_INTO_CGROUP) */
} omni_spawn_result_t;

/* Spawns child cleanly via clone3(CLONE_INTO_CGROUP) without CLONE_VM (or fork fallback). */
int omni_spawn_exec(const omni_spawn_opts_t *opts, omni_spawn_result_t *out);

/* Prepares a cgroup2 leaf directory with memory.max / cpu.max / pids.max limits. */
int omni_cgroup_prepare_limits(const char *cgroup_dir, const omni_cgroup_limits_t *limits);

/* Backward-compatible cgroup2 helper (memory.max only). */
int omni_cgroup_prepare(const char *cgroup_dir, const char *memory_max);

/* Kills any remaining procs in cgroup2 leaf (if cgroup.procs non-empty) and recycles dir. */
int omni_cgroup_kill_and_recycle(const char *cgroup_dir);

/* Reaps all exited children synchronously without blocking; returns count. */
int omni_reap_children(pid_t tracked_pid, int *tracked_status);

#ifdef __cplusplus
}
#endif

#endif /* OMNI_SPAWN_H */
