/*******************************************************************************
 * Omnivault / Echelon (/INIT)
 * Race-Free signalfd + epoll Event Loop Implementation (ISO C89, Zero Heap)
 *
 * - Filename:    omni_event_loop.c
 * - Language:    ISO C89 (-std=c89 -pedantic -Wall -Wextra -Werror)
 * - Description: Zero-allocation signalfd + epoll dispatcher, zombie storm
 *                drainer, and SCM_RIGHTS ancillary FD sanitizer.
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
#include <signal.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "omni_event_loop.h"
#include "omni_spawn.h"

#define OMNI_SIG_TAG 0xFFFFFFFDu

int omni_loop_init(int *out_epoll_fd, int *out_sig_fd,
                   const int *signals, size_t num_signals) {
    sigset_t mask;
    size_t i;
    int sfd;
    int efd;
    struct epoll_event ev;

    if (out_epoll_fd == NULL || out_sig_fd == NULL ||
        signals == NULL || num_signals == 0u) {
        return -EINVAL;
    }

    *out_epoll_fd = -1;
    *out_sig_fd   = -1;

    sigemptyset(&mask);
    for (i = 0u; i < num_signals; i++) {
        sigaddset(&mask, signals[i]);
    }

    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0) {
        return -errno;
    }

    sfd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (sfd < 0) {
        int saved = errno;
        sigprocmask(SIG_UNBLOCK, &mask, NULL);
        return -saved;
    }

    efd = epoll_create1(EPOLL_CLOEXEC);
    if (efd < 0) {
        int saved = errno;
        close(sfd);
        sigprocmask(SIG_UNBLOCK, &mask, NULL);
        return -saved;
    }

    memset(&ev, 0, sizeof(ev));
    ev.events   = EPOLLIN;
    ev.data.u32 = OMNI_SIG_TAG;
    if (epoll_ctl(efd, EPOLL_CTL_ADD, sfd, &ev) < 0) {
        int saved = errno;
        close(efd);
        close(sfd);
        sigprocmask(SIG_UNBLOCK, &mask, NULL);
        return -saved;
    }

    *out_epoll_fd = efd;
    *out_sig_fd   = sfd;
    return 0;
}

void omni_loop_fini(int epoll_fd, int sig_fd) {
    if (epoll_fd >= 0) {
        close(epoll_fd);
    }
    if (sig_fd >= 0) {
        close(sig_fd);
    }
}

int omni_loop_watch_add(int epoll_fd, int fd, unsigned int events, unsigned int tag) {
    struct epoll_event ev;
    if (epoll_fd < 0 || fd < 0) {
        return -EINVAL;
    }
    memset(&ev, 0, sizeof(ev));
    ev.events   = events;
    ev.data.u32 = tag;
    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &ev) < 0) {
        if (errno == EEXIST) {
            if (epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &ev) < 0) {
                return -errno;
            }
            return 0;
        }
        return -errno;
    }
    return 0;
}

int omni_loop_watch_del(int epoll_fd, int fd) {
    if (epoll_fd < 0 || fd < 0) {
        return -EINVAL;
    }
    if (epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL) < 0) {
        return -errno;
    }
    return 0;
}

static int drain_signalfd(int sig_fd, const omni_loop_hooks_t *hooks) {
    for (;;) {
        struct signalfd_siginfo ssi;
        ssize_t n;

        n = read(sig_fd, &ssi, sizeof(ssi));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            break;
        }
        if ((size_t)n < sizeof(ssi)) {
            continue;
        }

        if (ssi.ssi_signo == (unsigned int)SIGCHLD) {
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
                if (hooks->on_child_exit != NULL) {
                    if (hooks->on_child_exit(hooks->ctx, pid, status) != 0) {
                        return 1;
                    }
                }
            }
        }

        if (hooks->on_signal != NULL) {
            if (hooks->on_signal(hooks->ctx, ssi.ssi_signo,
                                 ssi.ssi_code, ssi.ssi_errno) != 0) {
                return 1;
            }
        }
    }
    return 0;
}

int omni_loop_run(int epoll_fd, int sig_fd, int timeout_ms,
                  const omni_loop_hooks_t *hooks) {
    struct epoll_event events[OMNI_LOOP_MAX_EVENTS];

    if (epoll_fd < 0 || sig_fd < 0 || hooks == NULL) {
        return -EINVAL;
    }

    for (;;) {
        int nfds;
        int i;

        nfds = epoll_wait(epoll_fd, events, OMNI_LOOP_MAX_EVENTS, timeout_ms);
        if (nfds < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }

        for (i = 0; i < nfds; i++) {
            unsigned int tag;
            unsigned int rev;

            tag = events[i].data.u32;
            rev = events[i].events;

            if (tag == OMNI_SIG_TAG) {
                int sig_rc;
                sig_rc = drain_signalfd(sig_fd, hooks);
                if (sig_rc != 0) {
                    return sig_rc;
                }
            } else if (hooks->on_fd_ready != NULL) {
                if (hooks->on_fd_ready(hooks->ctx, -1, rev, tag) != 0) {
                    return 1;
                }
            }
        }

        if (hooks->on_tick != NULL) {
            if (hooks->on_tick(hooks->ctx) != 0) {
                return 1;
            }
        }
    }
}

static void close_fd_array(int *fds, size_t count) {
    size_t i;
    if (fds == NULL) {
        return;
    }
    for (i = 0u; i < count; i++) {
        if (fds[i] >= 0) {
            close(fds[i]);
            fds[i] = -1;
        }
    }
}

int omni_recv_seqpacket_guarded(int sock_fd, void *buf, size_t buf_len,
                                int allow_scm_fds, int max_allowed_fds,
                                int *out_fds, size_t *io_fd_count) {
    struct msghdr msg;
    struct iovec iov;
    unsigned char cmsg_buf[CMSG_SPACE(sizeof(int) * 8)];
    struct cmsghdr *cmsg;
    ssize_t n;
    size_t kept;
    size_t cap;

    if (sock_fd < 0 || buf == NULL || buf_len == 0u) {
        return -EINVAL;
    }

    cap = (io_fd_count != NULL) ? *io_fd_count : 0u;
    if (io_fd_count != NULL) {
        *io_fd_count = 0u;
    }

    memset(&msg, 0, sizeof(msg));
    memset(cmsg_buf, 0, sizeof(cmsg_buf));

    iov.iov_base = buf;
    iov.iov_len  = buf_len;

    msg.msg_iov        = &iov;
    msg.msg_iovlen     = 1;
    msg.msg_control    = cmsg_buf;
    msg.msg_controllen = sizeof(cmsg_buf);

    n = recvmsg(sock_fd, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    if (n < 0) {
        return -errno;
    }

    kept = 0u;
    for (cmsg = CMSG_FIRSTHDR(&msg); cmsg != NULL; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
            size_t data_bytes;
            size_t fd_count;
            size_t idx;
            const int *rx_fds;

            if (cmsg->cmsg_len < CMSG_LEN(sizeof(int))) {
                continue;
            }
            data_bytes = (size_t)cmsg->cmsg_len - CMSG_LEN(0);
            fd_count   = data_bytes / sizeof(int);
            rx_fds     = (const int *)(void *)CMSG_DATA(cmsg);

            for (idx = 0u; idx < fd_count; idx++) {
                int rfd = rx_fds[idx];
                if (rfd < 0) {
                    continue;
                }
                if (!allow_scm_fds ||
                    (max_allowed_fds >= 0 && (int)kept >= max_allowed_fds) ||
                    out_fds == NULL || kept >= cap) {
                    close(rfd);
                } else {
                    out_fds[kept++] = rfd;
                }
            }
        }
    }

    if (msg.msg_flags & MSG_CTRUNC) {
        close_fd_array(out_fds, kept);
        kept = 0u;
        if (io_fd_count != NULL) {
            *io_fd_count = 0u;
        }
        return -EMSGSIZE;
    }

    if (io_fd_count != NULL) {
        *io_fd_count = kept;
    }
    return (int)n;
}
