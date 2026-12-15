/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * OMNI-SPEECH <-> Solarus HFSM Static Bridge Table & TLV Macros
 *
 * - Filename:    omni_hfsm_bridge.h
 * - Language:    ISO C89 (-std=c89 -pedantic -Wall -Wextra -Werror)
 * - Description: 8-byte aligned TLV builder/iterator macros and a flat static
 *                lookup table binding OMNI-SPEECH event bits directly to
 *                Solarus HFSM event triggers.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#ifndef OMNI_HFSM_BRIDGE_H
#define OMNI_HFSM_BRIDGE_H

#include <string.h>
#include "omni_speech.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* 1. 8-Byte Aligned TLV Builder & Iterator Macros (C89 Strict)               */
/* -------------------------------------------------------------------------- */

/* Advance byte offset `off` past the current TLV at `buf + off` */
#define OMNI_TLV_NEXT(buf, off, total_len) \
    ((off) + (unsigned int)sizeof(omni_tlv_hdr_t) + \
     OMNI_TLV_ALIGN8(((const omni_tlv_hdr_t *)((const unsigned char *)(buf) + (off)))->length))

/* Append a 32-bit unsigned integer TLV (16 bytes total: 8B hdr + 4B val + 4B pad) */
static int omni_tlv_put_u32(unsigned char *buf, unsigned int *off,
                            unsigned int max_len, unsigned short type,
                            unsigned int val) {
    omni_tlv_hdr_t th;

    if (*off + 16u > max_len) {
        return -1;
    }
    th.type   = type;
    th.flags  = 0u;
    th.length = (unsigned int)sizeof(unsigned int);

    memset(buf + *off, 0, 16u);
    memcpy(buf + *off, &th, sizeof(th));
    memcpy(buf + *off + sizeof(th), &val, sizeof(val));
    *off += 16u;
    return 0;
}

/* Append a NUL-terminated UTF-8 string TLV, zero-padded to 8-byte boundary */
static int omni_tlv_put_str(unsigned char *buf, unsigned int *off,
                            unsigned int max_len, unsigned short type,
                            const char *str) {
    omni_tlv_hdr_t th;
    unsigned int slen;
    unsigned int padded;

    if (str == NULL) {
        return -1;
    }
    slen   = (unsigned int)strlen(str) + 1u; /* include NUL */
    padded = OMNI_TLV_ALIGN8(slen);
    if (*off + (unsigned int)sizeof(th) + padded > max_len) {
        return -1;
    }

    th.type   = type;
    th.flags  = 0u;
    th.length = slen;

    memset(buf + *off, 0, sizeof(th) + padded);
    memcpy(buf + *off, &th, sizeof(th));
    memcpy(buf + *off + sizeof(th), str, slen);
    *off += (unsigned int)sizeof(th) + padded;
    return 0;
}

/* -------------------------------------------------------------------------- */
/* 2. Static OMNI-SPEECH -> HFSM Event Bridge Table                           */
/* -------------------------------------------------------------------------- */

/* Matches enum hfsm_event values in omni_solaris.c */
#define HFSM_TRIG_NONE           0
#define HFSM_TRIG_HB_VALID       3
#define HFSM_TRIG_TITAN_FAULT    4
#define HFSM_TRIG_RESCUE_EXIT    6
#define HFSM_TRIG_SHUTDOWN       8

/* Bridge action flags */
#define BRIDGE_ACT_DISPATCH      0x01u /* Feed directly into hfsm_dispatch() */
#define BRIDGE_ACT_REVERIFY_VFS  0x02u /* Trigger statfs(2) VFS check first  */
#define BRIDGE_ACT_COLDPLUG      0x04u /* Re-run /sys/devices coldplug sweep */
#define BRIDGE_ACT_BROADCAST_S2  0x08u /* Shed non-essential load on bus     */

typedef struct omni_hfsm_route {
    unsigned int evt_bit_lo;   /* OMNI_EVT_* bit from mask.lo */
    unsigned int hfsm_trigger; /* Target HFSM_TRIG_* enum     */
    unsigned int action_flags; /* BRIDGE_ACT_* bitmask        */
} omni_hfsm_route_t;

/* Flat O(N) static .rodata lookup table (zero heap, zero if/else chains) */
static const omni_hfsm_route_t g_omni_hfsm_bridge[] = {
    { OMNI_EVT_SYS_BOOT_STAGE,   HFSM_TRIG_HB_VALID,    BRIDGE_ACT_DISPATCH     },
    { OMNI_EVT_FS_MOUNTED,       HFSM_TRIG_NONE,        BRIDGE_ACT_REVERIFY_VFS },
    { OMNI_EVT_DEV_HOTPLUG,      HFSM_TRIG_NONE,        BRIDGE_ACT_COLDPLUG     },
    { OMNI_EVT_SVC_STATE_CHANGE, HFSM_TRIG_TITAN_FAULT, BRIDGE_ACT_DISPATCH     },
    { OMNI_EVT_THERMAL_POWER,    HFSM_TRIG_SHUTDOWN,    BRIDGE_ACT_DISPATCH     },
    { 0u,                        HFSM_TRIG_NONE,        0u                      }
};

/* Lookup helper: returns pointer to matching route or NULL */
static const omni_hfsm_route_t *omni_bridge_lookup(unsigned int evt_lo) {
    int i;
    for (i = 0; g_omni_hfsm_bridge[i].evt_bit_lo != 0u; i++) {
        if ((evt_lo & g_omni_hfsm_bridge[i].evt_bit_lo) != 0u) {
            return &g_omni_hfsm_bridge[i];
        }
    }
    return NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* OMNI_HFSM_BRIDGE_H */
