/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * OMNI-SPEECH: Zero-Heap C89 Client Library (libomni_ipc)
 *
 * - Filename:    omni_ipc.c
 * - Language:    ISO C89 (-std=c89 -pedantic -Wall -Wextra -Werror)
 * - Description: Non-blocking AF_UNIX / SOCK_SEQPACKET client library with
 *                abstract-socket primary + filesystem fallback, TLV framing,
 *                monotonic RPC timeouts, and zero dynamic memory allocation.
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
#include <poll.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "omni_speech.h"

#define OMNI_HELLO_TIMEOUT_MS 2000

/* -------------------------------------------------------------------------- */
/* Internal helpers                                                           */
/* -------------------------------------------------------------------------- */

static long ipc_monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0L;
    }
    return (long)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

static int ipc_connect_socket(void) {
    int fd;
    struct sockaddr_un addr;
    socklen_t addr_len;

    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -errno;
    }

    /* 1. Try early-boot abstract namespace: "\0omnivault.speech.v1" */
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    addr.sun_path[0] = '\0';
    memcpy(addr.sun_path + 1, OMNI_SPEECH_ABSTRACT_NAME,
           OMNI_SPEECH_ABSTRACT_LEN - 1);
    addr_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                           OMNI_SPEECH_ABSTRACT_LEN);

    if (connect(fd, (struct sockaddr *)&addr, addr_len) == 0) {
        return fd;
    }

    /* 2. Fallback to post-mount filesystem socket */
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, OMNI_SPEECH_SOCK_PATH, sizeof(addr.sun_path) - 1);
    addr_len = (socklen_t)sizeof(addr);

    if (connect(fd, (struct sockaddr *)&addr, addr_len) == 0) {
        return fd;
    }

    close(fd);
    return -errno;
}

static int ipc_send_frame(int fd, const omni_msg_hdr_t *hdr,
                          const void *payload, unsigned int payload_len) {
    unsigned char frame[OMNI_SPEECH_MTU];
    unsigned int total_len;
    ssize_t n;

    if (payload_len > OMNI_SPEECH_MAX_PAYLOAD) {
        return -EMSGSIZE;
    }

    total_len = OMNI_SPEECH_HDR_SIZE + payload_len;
    memcpy(frame, hdr, OMNI_SPEECH_HDR_SIZE);
    if (payload_len > 0u && payload != NULL) {
        memcpy(frame + OMNI_SPEECH_HDR_SIZE, payload, payload_len);
    }

    n = send(fd, frame, total_len, MSG_NOSIGNAL);
    if (n < 0) {
        return -errno;
    }
    if ((unsigned int)n != total_len) {
        return -EIO;
    }
    return 0;
}

static int ipc_extract_status_tlv(const unsigned char *buf, unsigned int len) {
    unsigned int off;

    off = 0u;
    while (off + sizeof(omni_tlv_hdr_t) <= len) {
        omni_tlv_hdr_t th;
        unsigned int padded;

        memcpy(&th, buf + off, sizeof(th));
        padded = OMNI_TLV_ALIGN8(th.length);
        if (off + sizeof(th) + padded > len) {
            break;
        }
        if (th.type == OMNI_TLV_STATUS_CODE && th.length == sizeof(int)) {
            int code;
            memcpy(&code, buf + off + sizeof(th), sizeof(code));
            return code;
        }
        off += (unsigned int)sizeof(th) + padded;
    }
    return -EIO;
}

/* -------------------------------------------------------------------------- */
/* Public C89 Client API                                                      */
/* -------------------------------------------------------------------------- */

int omni_ipc_open(omni_ctx_t *ctx, unsigned int self_id) {
    int fd;
    int rc;
    omni_msg_hdr_t req;
    omni_msg_hdr_t ack;
    unsigned char dummy_tlv[64];

    if (ctx == NULL) {
        return -EINVAL;
    }

    memset(ctx, 0, sizeof(*ctx));
    ctx->fd = -1;

    fd = ipc_connect_socket();
    if (fd < 0) {
        return fd;
    }

    ctx->fd      = fd;
    ctx->self_id = self_id;
    ctx->seq_id  = 1u;

    memset(&req, 0, sizeof(req));
    req.magic       = OMNI_SPEECH_MAGIC;
    req.version     = OMNI_SPEECH_VERSION;
    req.msg_type    = OMNI_MSG_HELLO;
    req.src_id      = self_id;
    req.dst_id      = OMNI_ID_BROKER;
    req.seq_id      = ctx->seq_id;
    req.payload_len = 0u;

    rc = ipc_send_frame(fd, &req, NULL, 0u);
    if (rc < 0) {
        omni_ipc_close(ctx);
        return rc;
    }

    rc = omni_ipc_poll(ctx, &ack, dummy_tlv, sizeof(dummy_tlv), OMNI_HELLO_TIMEOUT_MS);
    if (rc < 0) {
        omni_ipc_close(ctx);
        return rc;
    }
    if (ack.msg_type != OMNI_MSG_HELLO_ACK) {
        omni_ipc_close(ctx);
        return -EPROTO;
    }

    /* Adopt broker-assigned ephemeral ID if caller passed OMNI_ID_INVALID */
    if (ack.dst_id != OMNI_ID_INVALID) {
        ctx->self_id = ack.dst_id;
    }
    return 0;
}

void omni_ipc_close(omni_ctx_t *ctx) {
    if (ctx == NULL) {
        return;
    }
    if (ctx->fd >= 0) {
        close(ctx->fd);
        ctx->fd = -1;
    }
    ctx->self_id = OMNI_ID_INVALID;
}

int omni_ipc_subscribe(omni_ctx_t *ctx, omni_mask64_t event_mask) {
    omni_msg_hdr_t hdr;
    unsigned char payload[16];
    omni_tlv_hdr_t th;
    int rc;

    if (ctx == NULL || ctx->fd < 0) {
        return -EBADF;
    }

    th.type   = OMNI_TLV_EVENT_MASK;
    th.flags  = 0u;
    th.length = (unsigned int)sizeof(omni_mask64_t);

    memcpy(payload, &th, sizeof(th));
    memcpy(payload + sizeof(th), &event_mask, sizeof(event_mask));

    memset(&hdr, 0, sizeof(hdr));
    hdr.magic       = OMNI_SPEECH_MAGIC;
    hdr.version     = OMNI_SPEECH_VERSION;
    hdr.msg_type    = OMNI_MSG_SUB;
    hdr.src_id      = ctx->self_id;
    hdr.dst_id      = OMNI_ID_BROKER;
    hdr.seq_id      = ++ctx->seq_id;
    hdr.payload_len = (unsigned int)sizeof(payload);

    rc = ipc_send_frame(ctx->fd, &hdr, payload, hdr.payload_len);
    if (rc == 0) {
        ctx->sub_mask = event_mask;
    }
    return rc;
}

int omni_ipc_emit(omni_ctx_t *ctx, omni_mask64_t event_bit,
                  const void *tlv_buf, unsigned int tlv_len) {
    omni_msg_hdr_t hdr;
    unsigned char payload[OMNI_SPEECH_MAX_PAYLOAD];
    omni_tlv_hdr_t th;
    unsigned int prefix_len;

    if (ctx == NULL || ctx->fd < 0) {
        return -EBADF;
    }

    prefix_len = (unsigned int)(sizeof(omni_tlv_hdr_t) + sizeof(omni_mask64_t));
    if (prefix_len + tlv_len > OMNI_SPEECH_MAX_PAYLOAD) {
        return -EMSGSIZE;
    }

    th.type   = OMNI_TLV_EVENT_MASK;
    th.flags  = 0u;
    th.length = (unsigned int)sizeof(omni_mask64_t);

    memcpy(payload, &th, sizeof(th));
    memcpy(payload + sizeof(th), &event_bit, sizeof(event_bit));
    if (tlv_len > 0u && tlv_buf != NULL) {
        memcpy(payload + prefix_len, tlv_buf, tlv_len);
    }

    memset(&hdr, 0, sizeof(hdr));
    hdr.magic       = OMNI_SPEECH_MAGIC;
    hdr.version     = OMNI_SPEECH_VERSION;
    hdr.msg_type    = OMNI_MSG_EVENT;
    hdr.src_id      = ctx->self_id;
    hdr.dst_id      = OMNI_ID_BROADCAST;
    hdr.seq_id      = ++ctx->seq_id;
    hdr.payload_len = prefix_len + tlv_len;

    return ipc_send_frame(ctx->fd, &hdr, payload, hdr.payload_len);
}

int omni_ipc_poll(omni_ctx_t *ctx, omni_msg_hdr_t *out_hdr,
                  void *out_tlv, unsigned int max_len, int timeout_ms) {
    struct pollfd pfd;
    unsigned char frame[OMNI_SPEECH_MTU];
    int ret;
    ssize_t n;
    omni_msg_hdr_t hdr;

    if (ctx == NULL || ctx->fd < 0 || out_hdr == NULL) {
        return -EINVAL;
    }

    pfd.fd      = ctx->fd;
    pfd.events  = POLLIN;
    pfd.revents = 0;

    ret = poll(&pfd, 1, timeout_ms);
    if (ret < 0) {
        return -errno;
    }
    if (ret == 0) {
        return -ETIMEDOUT;
    }
    if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) {
        return -ECONNRESET;
    }

    n = recv(ctx->fd, frame, sizeof(frame), MSG_DONTWAIT);
    if (n < 0) {
        return -errno;
    }
    if (n == 0) {
        return -ECONNRESET;
    }
    if ((unsigned int)n < OMNI_SPEECH_HDR_SIZE) {
        return -EINVAL;
    }

    memcpy(&hdr, frame, OMNI_SPEECH_HDR_SIZE);
    if (hdr.magic != OMNI_SPEECH_MAGIC || hdr.version != OMNI_SPEECH_VERSION) {
        return -EINVAL;
    }
    if (OMNI_SPEECH_HDR_SIZE + hdr.payload_len > (unsigned int)n) {
        return -EINVAL;
    }

    *out_hdr = hdr;
    if (hdr.payload_len > 0u) {
        if (out_tlv == NULL || hdr.payload_len > max_len) {
            return -EMSGSIZE;
        }
        memcpy(out_tlv, frame + OMNI_SPEECH_HDR_SIZE, hdr.payload_len);
    }

    return (int)hdr.payload_len;
}

int omni_ipc_call(omni_ctx_t *ctx, unsigned int dst_id,
                  const void *req_tlv, unsigned int req_len,
                  void *resp_buf, unsigned int *resp_len,
                  int timeout_ms) {
    omni_msg_hdr_t req;
    omni_msg_hdr_t rx_hdr;
    unsigned char rx_tlv[OMNI_SPEECH_MAX_PAYLOAD];
    unsigned int expected_seq;
    long deadline_ms;
    int rc;

    if (ctx == NULL || ctx->fd < 0) {
        return -EBADF;
    }

    expected_seq = ++ctx->seq_id;

    memset(&req, 0, sizeof(req));
    req.magic       = OMNI_SPEECH_MAGIC;
    req.version     = OMNI_SPEECH_VERSION;
    req.msg_type    = OMNI_MSG_REQUEST;
    req.src_id      = ctx->self_id;
    req.dst_id      = dst_id;
    req.seq_id      = expected_seq;
    req.payload_len = req_len;

    rc = ipc_send_frame(ctx->fd, &req, req_tlv, req_len);
    if (rc < 0) {
        return rc;
    }

    deadline_ms = ipc_monotonic_ms() + (long)(timeout_ms > 0 ? timeout_ms : 2000);

    for (;;) {
        long rem_ms;
        int n;

        rem_ms = deadline_ms - ipc_monotonic_ms();
        if (rem_ms <= 0L) {
            return -ETIMEDOUT;
        }

        n = omni_ipc_poll(ctx, &rx_hdr, rx_tlv, sizeof(rx_tlv), (int)rem_ms);
        if (n < 0) {
            if (n == -EINTR) {
                continue;
            }
            return n;
        }

        if (rx_hdr.seq_id != expected_seq) {
            /* Ignore interleaved async events while awaiting our RPC reply */
            continue;
        }

        if (rx_hdr.msg_type == OMNI_MSG_ERROR) {
            return ipc_extract_status_tlv(rx_tlv, rx_hdr.payload_len);
        }

        if (rx_hdr.msg_type == OMNI_MSG_REPLY) {
            if (resp_len != NULL) {
                if (resp_buf != NULL && rx_hdr.payload_len <= *resp_len) {
                    if (rx_hdr.payload_len > 0u) {
                        memcpy(resp_buf, rx_tlv, rx_hdr.payload_len);
                    }
                    *resp_len = rx_hdr.payload_len;
                } else if (rx_hdr.payload_len > *resp_len) {
                    *resp_len = rx_hdr.payload_len;
                    return -EMSGSIZE;
                }
            }
            return 0;
        }
    }
}
