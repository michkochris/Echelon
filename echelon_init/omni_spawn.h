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
    const char        *exe_path;       /* Defaults to "/proc/self/exe" if NULL */
    const char        *comm_name;      /* <= 15 chars for prctl(PR_SET_NAME)   */
    char * const      *argv;           /* NULL-terminated argument vector       */
    char * const      *envp;           /* NULL-terminated environment vector     */
    int                want_tier0_ipc; /* 1 = create SOCK_SEQPACKET pair       */
    int                detach_session; /* 1 = setsid() away from console TTY   */
    pid_t              pgid;           /* 0 = new pgrp in child, >0 = join     */
} omni_spawn_opts_t;

typedef struct omni_spawn_result {
    pid_t pid;      /* Child PID (> 0 on success)                    */
    int   tier0_fd; /* Parent-side socketpair FD (-1 if not requested)*/
} omni_spawn_result_t;

/* Spawns child cleanly; on failure returns -errno and sets tier0_fd = -1. */
int omni_spawn_exec(const omni_spawn_opts_t *opts, omni_spawn_result_t *out);

/* Reaps all exited children synchronously without blocking; returns count. */
int omni_reap_children(pid_t tracked_pid, int *tracked_status);

#ifdef __cplusplus
}
#endif

#endif /* OMNI_SPAWN_H */
