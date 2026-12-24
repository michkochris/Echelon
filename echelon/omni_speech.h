/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * OMNI-SPEECH: Binary IPC Wire Protocol & Static Daemon Registry
 *
 * - Filename:    omni_speech.h
 * - Language:    ISO C89 / C++20 FFI-Safe (Zero Heap, Zero <stdint.h> req)
 * - Description: 24-byte fixed wire header, 8-byte aligned TLV framing,
 *                static applet/daemon ID registry, 64-bit C89 event bitmask,
 *                and libomni_ipc client API prototypes.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#ifndef OMNI_SPEECH_H
#define OMNI_SPEECH_H

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* 1. Transport & MTU Constants                                               */
/* -------------------------------------------------------------------------- */

/* Primary early-boot abstract Unix domain socket ("\0omnivault.speech.v1") */
#define OMNI_SPEECH_ABSTRACT_NAME  "omnivault.speech.v1"
#define OMNI_SPEECH_ABSTRACT_LEN   20 /* 1 leading NUL + 19 chars */

/* Post-mount filesystem fallback socket */
#define OMNI_SPEECH_SOCK_PATH      "/run/omnivault/speech.sock"

#define OMNI_SPEECH_MAGIC          0x4F4D4E49u /* "OMNI" */
#define OMNI_SPEECH_VERSION        0x0001u

#define OMNI_SPEECH_MTU            4096u
#define OMNI_SPEECH_HDR_SIZE       24u
#define OMNI_SPEECH_MAX_PAYLOAD    (OMNI_SPEECH_MTU - OMNI_SPEECH_HDR_SIZE)

#define OMNI_MAX_CONSECUTIVE_DROPS 64u

/* -------------------------------------------------------------------------- */
/* 2. Static Applet & Daemon ID Registry                                      */
/* -------------------------------------------------------------------------- */

#define OMNI_ID_INVALID            0x00000000u
#define OMNI_ID_INIT               0x00000001u /* PID 1 / Upper Echelon (Titan) */
#define OMNI_ID_BROKER             0x00000002u /* omnid Central Router */

/* Core System Daemons (0x00000003 - 0x000000FF) */
#define OMNI_ID_UDEV               0x00000003u
#define OMNI_ID_SYSLOGD            0x00000004u
#define OMNI_ID_MOUNTD             0x00000005u

/* Network & Service Daemons (0x00000100 - 0x00000FFF) */
#define OMNI_ID_DHCPD              0x00000100u
#define OMNI_ID_NTPD               0x00000101u
#define OMNI_ID_SSHD               0x00000102u
#define OMNI_ID_HTTPD              0x00000103u

/* Package & Host Tools (0x00001000 - 0x0000FFFF) */
#define OMNI_ID_RUNEPKG            0x00001000u
#define OMNI_ID_ZYPHERUS           0x00001001u

/* Dynamic Ephemeral CLI Applet Range (assigned by omnid on HELLO) */
#define OMNI_ID_EPHEMERAL_MIN      0x00010000u
#define OMNI_ID_EPHEMERAL_MAX      0x7FFFFFFFu

/* Pub/Sub Broadcast Target */
#define OMNI_ID_BROADCAST          0xFFFFFFFFu

/* -------------------------------------------------------------------------- */
/* 3. Wire Protocol Message Types                                             */
/* -------------------------------------------------------------------------- */

#define OMNI_MSG_HELLO             0x0001u /* Initial handshake & ID reg */
#define OMNI_MSG_HELLO_ACK         0x0002u /* Broker ack & ephemeral ID */
#define OMNI_MSG_SUB               0x0003u /* Subscribe to 64-bit mask */
#define OMNI_MSG_REQUEST           0x0004u /* Directed RPC expecting REPLY */
#define OMNI_MSG_REPLY             0x0005u /* Response matching seq_id */
#define OMNI_MSG_EVENT             0x0006u /* Async pub/sub broadcast */
#define OMNI_MSG_HEARTBEAT         0x0007u /* Watchdog liveness ping/pong */
#define OMNI_MSG_ERROR             0x00FFu /* Protocol or routing error */

/* -------------------------------------------------------------------------- */
/* 4. Fixed 24-Byte Wire Header (Naturally Aligned, No Packing Needed)        */
/* -------------------------------------------------------------------------- */

typedef struct omni_msg_hdr {
    unsigned int   magic;       /* 0x00: OMNI_SPEECH_MAGIC */
    unsigned short version;     /* 0x04: OMNI_SPEECH_VERSION */
    unsigned short msg_type;    /* 0x06: OMNI_MSG_* */
    unsigned int   src_id;      /* 0x08: Sender Applet/Daemon ID */
    unsigned int   dst_id;      /* 0x0C: Target ID or OMNI_ID_BROADCAST */
    unsigned int   seq_id;      /* 0x10: Monotonic RPC sequence ID */
    unsigned int   payload_len; /* 0x14: Trailing TLV byte length */
} omni_msg_hdr_t;

/* Compile-time ABI size check (strictly 24 bytes) */
typedef char omni_msg_hdr_size_check[(sizeof(omni_msg_hdr_t) == 24) ? 1 : -1];

/* -------------------------------------------------------------------------- */
/* 5. TLV Payload Framing (8-Byte Aligned)                                    */
/* -------------------------------------------------------------------------- */

#define OMNI_TLV_FLAG_HAS_FD       0x0001u /* SCM_RIGHTS FD attached */

#define OMNI_TLV_OPCODE            0x0001u /* unsigned int: action verb */
#define OMNI_TLV_STATUS_CODE       0x0002u /* int: 0 OK, -errno on fail */
#define OMNI_TLV_EVENT_MASK        0x0003u /* omni_mask64_t: event bits */
#define OMNI_TLV_SVC_ID            0x0004u /* unsigned int: target ID */
#define OMNI_TLV_STRING_UTF8       0x0005u /* char[]: NUL-terminated */
#define OMNI_TLV_UCRED_INFO        0x0006u /* omni_ucred_t: peer creds */

/* Upper Echelon Telemetry & Resource Policy TLVs (0x0007 - 0x000B) */
#define OMNI_TLV_SVC_CLASS         0x0007u /* unsigned int: 0=CRITICAL, 1=FOREGROUND, 2=BACKGROUND */
#define OMNI_TLV_CPU_MASK          0x0008u /* omni_mask64_t: requested CPU affinity bitmask */
#define OMNI_TLV_NICE_LEVEL        0x0009u /* int: target niceness (-20 to +19) */
#define OMNI_TLV_SHED_LEVEL        0x000Au /* unsigned int: 0=NONE, 1=PAUSE_BG, 2=MINIMAL_CORE */
#define OMNI_TLV_TELEMETRY         0x000Bu /* omni_telemetry_frame_t payload */

/* Round byte length up to 8-byte alignment */
#define OMNI_TLV_ALIGN8(n)         (((unsigned int)(n) + 7u) & ~7u)

typedef struct omni_tlv_hdr {
    unsigned short type;        /* 0x00: OMNI_TLV_* */
    unsigned short flags;       /* 0x02: OMNI_TLV_FLAG_* */
    unsigned int   length;      /* 0x04: Unpadded value byte length */
} omni_tlv_hdr_t;

typedef char omni_tlv_hdr_size_check[(sizeof(omni_tlv_hdr_t) == 8) ? 1 : -1];

typedef struct omni_ucred_info {
    int          pid;
    unsigned int uid;
    unsigned int gid;
    unsigned int reserved;
} omni_ucred_info_t;

typedef char omni_ucred_size_check[(sizeof(omni_ucred_info_t) == 16) ? 1 : -1];

typedef struct omni_telemetry_frame {
    unsigned int magic;        /* 0x4F4D544C ("OMTL") */
    unsigned int load_factor;  /* Fixed-point 0..1000 */
    unsigned int mem_available;/* KiB available memory */
    unsigned int mem_total;    /* KiB total memory */
    unsigned int cpu_usage_pct;/* 0..100 CPU percentage */
    unsigned int gov_state;    /* 0=BASELINE, 1=ENGAGED, 2=PEAK, 3=PROTECTIVE */
} omni_telemetry_frame_t;

typedef char omni_telemetry_frame_size_check[(sizeof(omni_telemetry_frame_t) == 24) ? 1 : -1];

/* -------------------------------------------------------------------------- */
/* 6. Strict C89 64-Bit Event Topic Bitmask (Avoids -Wlong-long)              */
/* -------------------------------------------------------------------------- */

typedef struct omni_mask64 {
    unsigned int lo; /* Bits 0..31  */
    unsigned int hi; /* Bits 32..63 */
} omni_mask64_t;

typedef char omni_mask64_size_check[(sizeof(omni_mask64_t) == 8) ? 1 : -1];

/* Low-word event topic bits (mask.lo) */
#define OMNI_EVT_SYS_BOOT_STAGE    0x00000001u /* Bit 0: Stage transitions */
#define OMNI_EVT_FS_MOUNTED        0x00000002u /* Bit 1: Mount/unmount */
#define OMNI_EVT_DEV_HOTPLUG       0x00000004u /* Bit 2: Device add/remove */
#define OMNI_EVT_NET_LINK_STATE    0x00000008u /* Bit 3: Link up/down, IP */
#define OMNI_EVT_SVC_STATE_CHANGE  0x00000010u /* Bit 4: Service state */
#define OMNI_EVT_PKG_TRANSACTION   0x00000020u /* Bit 5: runepkg actions */
#define OMNI_EVT_THERMAL_POWER     0x00000040u /* Bit 6: Power/thermal */

/* High-word flags (mask.hi) */
#define OMNI_EVT_HI_OVERFLOW       0x80000000u /* Bit 63: Broker dropped msgs */

/* -------------------------------------------------------------------------- */
/* 7. C89 Client Library Context & Interface (omni_ipc.c)                     */
/* -------------------------------------------------------------------------- */

typedef struct omni_ctx {
    int           fd;
    unsigned int  self_id;
    unsigned int  seq_id;
    omni_mask64_t sub_mask;
} omni_ctx_t;

int  omni_ipc_open(omni_ctx_t *ctx, unsigned int self_id);
void omni_ipc_close(omni_ctx_t *ctx);

int  omni_ipc_subscribe(omni_ctx_t *ctx, omni_mask64_t event_mask);
int  omni_ipc_emit(omni_ctx_t *ctx, omni_mask64_t event_bit,
                   const void *tlv_buf, unsigned int tlv_len);

int  omni_ipc_call(omni_ctx_t *ctx, unsigned int dst_id,
                   const void *req_tlv, unsigned int req_len,
                   void *resp_buf, unsigned int *resp_len,
                   int timeout_ms);

int  omni_ipc_poll(omni_ctx_t *ctx, omni_msg_hdr_t *out_hdr,
                   void *out_tlv, unsigned int max_len, int timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* OMNI_SPEECH_H */
