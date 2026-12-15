/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * OMNI-SPEECH: Central Binary IPC Message Broker (omnid)
 *
 * - Filename:    omni_broker.c
 * - Language:    ISO C89 (-std=c89 -pedantic -Wall -Wextra -Werror)
 * - Description: Single-threaded epoll(7) router for AF_UNIX/SOCK_SEQPACKET.
 *                Zero heap allocation, SO_PEERCRED identity binding, static
 *                slot routing, 64-bit bitmask pub/sub, and drop backpressure.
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
#include <stddef.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include "omni_speech.h"

#define OMNI_BROKER_MAX_CLIENTS 256
#define OMNI_BROKER_MAX_EVENTS  64

struct broker_client {
    int           in_use;
    int           fd;
    unsigned int  id;
    struct ucred  cred;
    omni_mask64_t sub_mask;
    unsigned int  drop_count;
    int           overflow_pending;
};

/* Static BSS state (Zero Heap Allocation) */
static struct broker_client g_clients[OMNI_BROKER_MAX_CLIENTS];
static unsigned char        g_rx_buf[OMNI_SPEECH_MTU];
static unsigned char        g_tx_buf[OMNI_SPEECH_MTU];
static unsigned int         g_next_ephemeral_id = OMNI_ID_EPHEMERAL_MIN;
static volatile sig_atomic_t g_broker_stop      = 0;

/* -------------------------------------------------------------------------- */
/* Zero-heap I/O & signal helpers                                             */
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

static void broker_sig_handler(int signo) {
    (void)signo;
    g_broker_stop = 1;
}

/* -------------------------------------------------------------------------- */
/* Client slot management                                                     */
/* -------------------------------------------------------------------------- */

static int find_free_slot(void) {
    int i;
    for (i = 0; i < OMNI_BROKER_MAX_CLIENTS; i++) {
        if (!g_clients[i].in_use) {
            return i;
        }
    }
    return -1;
}

static int find_slot_by_id(unsigned int id) {
    int i;
    if (id == OMNI_ID_INVALID) {
        return -1;
    }
    for (i = 0; i < OMNI_BROKER_MAX_CLIENTS; i++) {
        if (g_clients[i].in_use && g_clients[i].id == id) {
            return i;
        }
    }
    return -1;
}

static void drop_client(int epoll_fd, int slot) {
    if (slot < 0 || slot >= OMNI_BROKER_MAX_CLIENTS || !g_clients[slot].in_use) {
        return;
    }
    if (g_clients[slot].fd >= 0) {
        epoll_ctl(epoll_fd, EPOLL_CTL_DEL, g_clients[slot].fd, NULL);
        close(g_clients[slot].fd);
    }
    memset(&g_clients[slot], 0, sizeof(g_clients[slot]));
    g_clients[slot].fd = -1;
}

/* -------------------------------------------------------------------------- */
/* Wire framing & error synthesis                                             */
/* -------------------------------------------------------------------------- */

static int send_raw_frame(int fd, const void *buf, unsigned int len) {
    ssize_t n;
    n = send(fd, buf, len, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (n < 0) {
        return -errno;
    }
    if ((unsigned int)n != len) {
        return -EIO;
    }
    return 0;
}

static void send_error_reply(int fd, unsigned int dst_id,
                             unsigned int seq_id, int err_code) {
    omni_msg_hdr_t hdr;
    omni_tlv_hdr_t th;
    unsigned char frame[OMNI_SPEECH_HDR_SIZE + 16];

    memset(&hdr, 0, sizeof(hdr));
    hdr.magic       = OMNI_SPEECH_MAGIC;
    hdr.version     = OMNI_SPEECH_VERSION;
    hdr.msg_type    = OMNI_MSG_ERROR;
    hdr.src_id      = OMNI_ID_BROKER;
    hdr.dst_id      = dst_id;
    hdr.seq_id      = seq_id;
    hdr.payload_len = 16u; /* 8B TLV hdr + 4B int + 4B pad */

    th.type   = OMNI_TLV_STATUS_CODE;
    th.flags  = 0u;
    th.length = (unsigned int)sizeof(int);

    memset(frame, 0, sizeof(frame));
    memcpy(frame, &hdr, OMNI_SPEECH_HDR_SIZE);
    memcpy(frame + OMNI_SPEECH_HDR_SIZE, &th, sizeof(th));
    memcpy(frame + OMNI_SPEECH_HDR_SIZE + sizeof(th), &err_code, sizeof(err_code));

    send_raw_frame(fd, frame, (unsigned int)sizeof(frame));
}

static int extract_mask_tlv(const unsigned char *payload, unsigned int len,
                            omni_mask64_t *out_mask, unsigned int *out_val_off) {
    unsigned int off;

    off = 0u;
    while (off + sizeof(omni_tlv_hdr_t) <= len) {
        omni_tlv_hdr_t th;
        unsigned int padded;

        memcpy(&th, payload + off, sizeof(th));
        padded = OMNI_TLV_ALIGN8(th.length);
        if (off + sizeof(th) + padded > len) {
            break;
        }
        if (th.type == OMNI_TLV_EVENT_MASK && th.length == sizeof(omni_mask64_t)) {
            memcpy(out_mask, payload + off + sizeof(th), sizeof(*out_mask));
            if (out_val_off != NULL) {
                *out_val_off = off + (unsigned int)sizeof(th);
            }
            return 0;
        }
        off += (unsigned int)sizeof(th) + padded;
    }
    return -EINVAL;
}

/* -------------------------------------------------------------------------- */
/* Socket setup (Abstract primary + /run/omnivault/speech.sock fallback)        */
/* -------------------------------------------------------------------------- */

static int bind_abstract_listener(void) {
    int fd;
    struct sockaddr_un addr;
    socklen_t addr_len;

    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sun_family  = AF_UNIX;
    addr.sun_path[0] = '\0';
    memcpy(addr.sun_path + 1, OMNI_SPEECH_ABSTRACT_NAME,
           OMNI_SPEECH_ABSTRACT_LEN - 1);
    addr_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                           OMNI_SPEECH_ABSTRACT_LEN);

    if (bind(fd, (struct sockaddr *)&addr, addr_len) < 0) {
        close(fd);
        return -1;
    }
    if (listen(fd, 64) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int bind_fs_listener(void) {
    int fd;
    struct sockaddr_un addr;

    mkdir("/run/omnivault", 0755);
    unlink(OMNI_SPEECH_SOCK_PATH);

    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, OMNI_SPEECH_SOCK_PATH, sizeof(addr.sun_path) - 1);

    if (bind(fd, (struct sockaddr *)&addr, (socklen_t)sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    chmod(OMNI_SPEECH_SOCK_PATH, 0660);

    if (listen(fd, 64) < 0) {
        close(fd);
        unlink(OMNI_SPEECH_SOCK_PATH);
        return -1;
    }
    return fd;
}

/* -------------------------------------------------------------------------- */
/* Client accept & message routing                                            */
/* -------------------------------------------------------------------------- */

static void accept_clients(int epoll_fd, int listen_fd) {
    for (;;) {
        int cfd;
        int slot;
        struct ucred cred;
        socklen_t cred_len;
        struct epoll_event ev;

        cfd = accept4(listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            break;
        }

        slot = find_free_slot();
        if (slot < 0) {
            close(cfd);
            continue;
        }

        cred_len = (socklen_t)sizeof(cred);
        if (getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &cred, &cred_len) < 0) {
            close(cfd);
            continue;
        }

        memset(&g_clients[slot], 0, sizeof(g_clients[slot]));
        g_clients[slot].in_use = 1;
        g_clients[slot].fd     = cfd;
        g_clients[slot].id     = OMNI_ID_INVALID;
        g_clients[slot].cred   = cred;

        memset(&ev, 0, sizeof(ev));
        ev.events   = EPOLLIN;
        ev.data.u32 = (unsigned int)slot;
        if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, cfd, &ev) < 0) {
            close(cfd);
            g_clients[slot].in_use = 0;
            g_clients[slot].fd     = -1;
        }
    }
}

static void handle_hello(int slot, const omni_msg_hdr_t *hdr) {
    struct broker_client *cl;
    unsigned int assigned_id;
    omni_msg_hdr_t ack;

    cl = &g_clients[slot];

    if (hdr->src_id == OMNI_ID_INVALID) {
        /* Assign ephemeral CLI ID */
        assigned_id = g_next_ephemeral_id++;
        if (g_next_ephemeral_id > OMNI_ID_EPHEMERAL_MAX) {
            g_next_ephemeral_id = OMNI_ID_EPHEMERAL_MIN;
        }
    } else {
        /* System daemon IDs (< 0x00010000) require root UID 0 */
        if (hdr->src_id < OMNI_ID_EPHEMERAL_MIN && cl->cred.uid != 0u) {
            send_error_reply(cl->fd, hdr->src_id, hdr->seq_id, -EACCES);
            return;
        }
        /* Reject duplicate static daemon registration */
        if (find_slot_by_id(hdr->src_id) >= 0) {
            send_error_reply(cl->fd, hdr->src_id, hdr->seq_id, -EADDRINUSE);
            return;
        }
        assigned_id = hdr->src_id;
    }

    cl->id = assigned_id;

    memset(&ack, 0, sizeof(ack));
    ack.magic       = OMNI_SPEECH_MAGIC;
    ack.version     = OMNI_SPEECH_VERSION;
    ack.msg_type    = OMNI_MSG_HELLO_ACK;
    ack.src_id      = OMNI_ID_BROKER;
    ack.dst_id      = assigned_id;
    ack.seq_id      = hdr->seq_id;
    ack.payload_len = 0u;

    send_raw_frame(cl->fd, &ack, OMNI_SPEECH_HDR_SIZE);
}

static void handle_event_broadcast(int epoll_fd, int src_slot,
                                   const omni_msg_hdr_t *hdr,
                                   unsigned int total_len) {
    omni_mask64_t evt_mask;
    unsigned int val_off;
    int i;

    if (extract_mask_tlv(g_rx_buf + OMNI_SPEECH_HDR_SIZE, hdr->payload_len,
                         &evt_mask, &val_off) < 0) {
        send_error_reply(g_clients[src_slot].fd, g_clients[src_slot].id,
                         hdr->seq_id, -EINVAL);
        return;
    }

    for (i = 0; i < OMNI_BROKER_MAX_CLIENTS; i++) {
        struct broker_client *dst;
        omni_mask64_t out_mask;
        int rc;

        dst = &g_clients[i];
        if (!dst->in_use || dst->id == OMNI_ID_INVALID || i == src_slot) {
            continue;
        }
        if (((dst->sub_mask.lo & evt_mask.lo) == 0u) &&
            ((dst->sub_mask.hi & evt_mask.hi) == 0u)) {
            continue;
        }

        memcpy(g_tx_buf, g_rx_buf, total_len);
        /* Stamp verified sender ID */
        ((omni_msg_hdr_t *)g_tx_buf)->src_id = g_clients[src_slot].id;

        if (dst->overflow_pending) {
            out_mask = evt_mask;
            out_mask.hi |= OMNI_EVT_HI_OVERFLOW;
            memcpy(g_tx_buf + OMNI_SPEECH_HDR_SIZE + val_off,
                   &out_mask, sizeof(out_mask));
        }

        rc = send_raw_frame(dst->fd, g_tx_buf, total_len);
        if (rc == 0) {
            dst->drop_count       = 0u;
            dst->overflow_pending = 0;
        } else if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            dst->drop_count++;
            dst->overflow_pending = 1;
            if (dst->drop_count >= OMNI_MAX_CONSECUTIVE_DROPS) {
                drop_client(epoll_fd, i);
            }
        }
    }
}

static void handle_client_io(int epoll_fd, int slot) {
    struct broker_client *cl;
    ssize_t n;
    omni_msg_hdr_t hdr;
    int dst_slot;

    cl = &g_clients[slot];
    n = recv(cl->fd, g_rx_buf, sizeof(g_rx_buf), MSG_DONTWAIT);
    if (n <= 0) {
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
            drop_client(epoll_fd, slot);
        }
        return;
    }

    if ((unsigned int)n < OMNI_SPEECH_HDR_SIZE) {
        send_error_reply(cl->fd, cl->id, 0u, -EINVAL);
        return;
    }

    memcpy(&hdr, g_rx_buf, OMNI_SPEECH_HDR_SIZE);
    if (hdr.magic != OMNI_SPEECH_MAGIC ||
        hdr.version != OMNI_SPEECH_VERSION ||
        OMNI_SPEECH_HDR_SIZE + hdr.payload_len > (unsigned int)n) {
        send_error_reply(cl->fd, cl->id, hdr.seq_id, -EINVAL);
        return;
    }

    if (hdr.msg_type == OMNI_MSG_HELLO) {
        handle_hello(slot, &hdr);
        return;
    }

    /* All other message types require prior HELLO registration */
    if (cl->id == OMNI_ID_INVALID) {
        send_error_reply(cl->fd, OMNI_ID_INVALID, hdr.seq_id, -EACCES);
        return;
    }

    if (hdr.msg_type == OMNI_MSG_SUB) {
        omni_mask64_t mask;
        if (extract_mask_tlv(g_rx_buf + OMNI_SPEECH_HDR_SIZE,
                             hdr.payload_len, &mask, NULL) == 0) {
            cl->sub_mask = mask;
        } else {
            send_error_reply(cl->fd, cl->id, hdr.seq_id, -EINVAL);
        }
        return;
    }

    if (hdr.msg_type == OMNI_MSG_HEARTBEAT) {
        omni_msg_hdr_t pong;
        pong = hdr;
        pong.src_id      = OMNI_ID_BROKER;
        pong.dst_id      = cl->id;
        pong.payload_len = 0u;
        send_raw_frame(cl->fd, &pong, OMNI_SPEECH_HDR_SIZE);
        return;
    }

    if (hdr.msg_type == OMNI_MSG_EVENT) {
        handle_event_broadcast(epoll_fd, slot, &hdr, (unsigned int)n);
        return;
    }

    if (hdr.msg_type == OMNI_MSG_REQUEST || hdr.msg_type == OMNI_MSG_REPLY) {
        dst_slot = find_slot_by_id(hdr.dst_id);
        if (dst_slot < 0) {
            send_error_reply(cl->fd, cl->id, hdr.seq_id, -ENOTCONN);
            return;
        }
        /* Enforce verified sender ID before forwarding */
        hdr.src_id = cl->id;
        memcpy(g_rx_buf, &hdr, OMNI_SPEECH_HDR_SIZE);

        if (send_raw_frame(g_clients[dst_slot].fd, g_rx_buf, (unsigned int)n) < 0) {
            send_error_reply(cl->fd, cl->id, hdr.seq_id, -EAGAIN);
        }
        return;
    }

    send_error_reply(cl->fd, cl->id, hdr.seq_id, -EINVAL);
}

/* -------------------------------------------------------------------------- */
/* Applet Entry Point: omnid                                                  */
/* -------------------------------------------------------------------------- */

int omni_broker_main(int argc, char **argv) {
    int epoll_fd;
    int abs_fd;
    int fs_fd;
    int i;
    struct sigaction sa;
    struct epoll_event ev;
    struct epoll_event events[OMNI_BROKER_MAX_EVENTS];

    (void)argc;
    (void)argv;

    for (i = 0; i < OMNI_BROKER_MAX_CLIENTS; i++) {
        g_clients[i].in_use = 0;
        g_clients[i].fd     = -1;
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = broker_sig_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd < 0) {
        write_str(2, "[omnid] epoll_create1() failed\n");
        return 1;
    }

    abs_fd = bind_abstract_listener();
    fs_fd  = bind_fs_listener();

    if (abs_fd < 0 && fs_fd < 0) {
        write_str(2, "[omnid] failed to bind abstract or filesystem socket\n");
        close(epoll_fd);
        return 1;
    }

    if (abs_fd >= 0) {
        memset(&ev, 0, sizeof(ev));
        ev.events   = EPOLLIN;
        ev.data.u32 = 0xFFFFFFFEu; /* Sentinel: abstract listener */
        epoll_ctl(epoll_fd, EPOLL_CTL_ADD, abs_fd, &ev);
    }
    if (fs_fd >= 0) {
        memset(&ev, 0, sizeof(ev));
        ev.events   = EPOLLIN;
        ev.data.u32 = 0xFFFFFFFFu; /* Sentinel: filesystem listener */
        epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fs_fd, &ev);
    }

    write_str(1, "[omnid] OMNI-SPEECH broker online (\\0omnivault.speech.v1).\n");

    while (!g_broker_stop) {
        int n;
        n = epoll_wait(epoll_fd, events, OMNI_BROKER_MAX_EVENTS, 1000);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        for (i = 0; i < n; i++) {
            unsigned int tag = events[i].data.u32;
            if (tag == 0xFFFFFFFEu) {
                accept_clients(epoll_fd, abs_fd);
            } else if (tag == 0xFFFFFFFFu) {
                accept_clients(epoll_fd, fs_fd);
            } else if (tag < (unsigned int)OMNI_BROKER_MAX_CLIENTS) {
                if (events[i].events & (EPOLLHUP | EPOLLERR)) {
                    drop_client(epoll_fd, (int)tag);
                } else if (events[i].events & EPOLLIN) {
                    handle_client_io(epoll_fd, (int)tag);
                }
            }
        }
    }

    for (i = 0; i < OMNI_BROKER_MAX_CLIENTS; i++) {
        if (g_clients[i].in_use) {
            drop_client(epoll_fd, i);
        }
    }
    if (abs_fd >= 0) close(abs_fd);
    if (fs_fd >= 0) {
        close(fs_fd);
        unlink(OMNI_SPEECH_SOCK_PATH);
    }
    close(epoll_fd);
    return 0;
}
