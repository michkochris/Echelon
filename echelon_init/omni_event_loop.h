/*******************************************************************************
 * Omnivault / Echelon (/INIT)
 * Race-Free signalfd + epoll Event Loop & SCM_RIGHTS FD Guard (ISO C89)
 *
 * - Filename:    omni_event_loop.h
 * - Language:    ISO C89 / C++20 FFI-Safe (Zero Heap Allocation)
 * - Description: Synchronous signalfd(2) + epoll(7) dispatch with non-blocking
 *                SIGCHLD storm draining and strict SCM_RIGHTS FD cap/cleanup.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#ifndef OMNI_EVENT_LOOP_H
#define OMNI_EVENT_LOOP_H

#include <stddef.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OMNI_LOOP_MAX_EVENTS   64
#define OMNI_SCM_MAX_FDS_FRAME 1

typedef struct omni_loop_hooks {
    void *ctx;
    int (*on_signal)(void *ctx, unsigned int signo, int sig_code, int sig_errno);
    int (*on_child_exit)(void *ctx, pid_t pid, int wait_status);
    int (*on_fd_ready)(void *ctx, int fd, unsigned int events, uint32_t tag);
    int (*on_tick)(void *ctx);
} omni_loop_hooks_t;

/* Creates signalfd + epoll instance and blocks handled signals in caller mask.
 * Returns 0 on success or -errno on failure. */
int omni_loop_init(int *out_epoll_fd, int *out_sig_fd,
                   const int *signals, size_t num_signals);

/* Closes loop file descriptors cleanly. */
void omni_loop_fini(int epoll_fd, int sig_fd);

/* Adds or modifies an epoll watch entry with a 32-bit caller tag. */
int omni_loop_watch_add(int epoll_fd, int fd, unsigned int events, unsigned int tag);
int omni_loop_watch_del(int epoll_fd, int fd);

/* Runs event loop until a hook returns non-zero (stop requested) or fatal error. */
int omni_loop_run(int epoll_fd, int sig_fd, int timeout_ms,
                  const omni_loop_hooks_t *hooks);

/* Receives a datagram with MSG_CMSG_CLOEXEC, enforcing max_allowed_fds.
 * Any excess or disallowed SCM_RIGHTS FDs are closed immediately.
 * Returns bytes received (>= 0) or -errno. */
int omni_recv_seqpacket_guarded(int sock_fd, void *buf, size_t buf_len,
                                int allow_scm_fds, int max_allowed_fds,
                                int *out_fds, size_t *io_fd_count);

#ifdef __cplusplus
}
#endif

#endif /* OMNI_EVENT_LOOP_H */
