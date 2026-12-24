/*******************************************************************************
 * Omnivault / Echelon (/INIT)
 * Shared Dual-Identity Branding, Palette & Column-0 Telemetry Header
 *
 * - Filename:    omni_echelon_branding.h
 * - Layer Tier:  Tier 1 <-> Tier 2 Shared Presentation Contract
 * - Language:    ANSI C89 / C++20 Compatible (Zero Heap, Zero stdio)
 * - Description: Enforces Omnivault's cyan cube identity in master builds and
 *                Echelon's yellow/orange/gold identity under -DECHELON_STANDALONE.
 *                Guarantees the ringed-planet glyph appears ONLY at column 0 of
 *                title/header or final nominal success lines (never per-row),
 *                with automatic ASCII / NO_COLOR / non-TTY fallbacks.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#ifndef OMNIVAULT_ECHELON_BRANDING_H
#define OMNIVAULT_ECHELON_BRANDING_H

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__GNUC__) || defined(__clang__)
#define ECH_MAYBE_UNUSED __attribute__((unused))
#else
#define ECH_MAYBE_UNUSED
#endif

/* ANSI Color Grammar (256-color Gold/Orange + standard bold fallbacks) */
#define ECH_RST          "\033[0m"
#define ECH_BOLD         "\033[1m"
#define ECH_DIM          "\033[2m"
#define ECH_CYAN_BOLD    "\033[1;36m"
#define ECH_CYAN_DIM     "\033[0;36m"
#define ECH_GREEN_BOLD   "\033[1;32m"
#define ECH_BLUE_BOLD    "\033[1;34m"
#define ECH_RED_BOLD     "\033[1;31m"
#define ECH_GOLD         "\033[38;5;214m"
#define ECH_ORANGE       "\033[38;5;208m"
#define ECH_YELLOW_BOLD  "\033[1;33m"

/* UTF-8 Ringed Planet (U+1FA90): ONLY allowed at column 0 of title or final nominal line */
#define ECH_PLANET_UTF8  "\xF0\x9F\xAA\x90"

/* Per-row status severity categories (never use emoji on per-service rows) */
#define ECH_BADGE_NOMINAL  0 /* [ + ] Gold/Amber   */
#define ECH_BADGE_ACTIVE   1 /* [ * ] Warm Orange  */
#define ECH_BADGE_ALERT    2 /* [ ! ] Bright Yellow*/
#define ECH_BADGE_STOPPED  3 /* [ - ] Dim Gray     */

typedef struct ech_ui_style {
    int use_color;
    int use_utf8;
    int standalone;
} ech_ui_style_t;

static ECH_MAYBE_UNUSED int ech_env_is_set(const char *name) {
    const char *v;
    if (name == NULL) {
        return 0;
    }
    v = getenv(name);
    return (v != NULL && v[0] != '\0') ? 1 : 0;
}

static ECH_MAYBE_UNUSED int ech_locale_is_utf8(const char *val) {
    if (val == NULL || val[0] == '\0') {
        return 0;
    }
    if (strstr(val, "UTF-8") != NULL || strstr(val, "utf-8") != NULL ||
        strstr(val, "UTF8")  != NULL || strstr(val, "utf8")  != NULL) {
        return 1;
    }
    return 0;
}

static ECH_MAYBE_UNUSED ech_ui_style_t ech_detect_style(int fd) {
    ech_ui_style_t st;
    int tty;
    const char *lc;
    const char *lct;
    const char *lang;
    const char *term;

    st.standalone = 0;
#if defined(ECHELON_STANDALONE)
    st.standalone = 1;
#endif

    tty  = (fd >= 0 && isatty(fd)) ? 1 : 0;
    term = getenv("TERM");
    if (term != NULL && strcmp(term, "dumb") == 0) {
        tty = 0;
    }

    st.use_color = (tty && !ech_env_is_set("NO_COLOR")) ? 1 : 0;
    st.use_utf8  = 0;

    if (tty && !ech_env_is_set("NO_COLOR")) {
        lc   = getenv("LC_ALL");
        lct  = getenv("LC_CTYPE");
        lang = getenv("LANG");
        if (ech_locale_is_utf8(lc) || ech_locale_is_utf8(lct) || ech_locale_is_utf8(lang)) {
            st.use_utf8 = 1;
        }
    }
    return st;
}

/* Zero-heap, zero-stdio bounded string appender (returns new buffer offset) */
static ECH_MAYBE_UNUSED size_t ech_buf_append(char *dst, size_t cap, size_t pos, const char *s) {
    size_t slen;
    size_t avail;

    if (dst == NULL || cap == 0u) {
        return 0u;
    }
    if (pos >= cap - 1u) {
        dst[cap - 1u] = '\0';
        return cap - 1u;
    }
    if (s == NULL) {
        dst[pos] = '\0';
        return pos;
    }
    slen  = strlen(s);
    avail = (cap - 1u) - pos;
    if (slen > avail) {
        slen = avail;
    }
    if (slen > 0u) {
        memcpy(dst + pos, s, slen);
        pos += slen;
    }
    dst[pos] = '\0';
    return pos;
}

/*
 * Column-0 Title/Header Line:
 *   - Alert mode:           [ ! ] <text>   (Bright Yellow)
 *   - Standalone + UTF-8:   🪐 <text>      (column 0, Gold)
 *   - Standalone ASCII:     [OK] <text>    (column 0, Gold)
 *   - Omnivault default:    + <text>       (column 0, Cyan)
 */
static ECH_MAYBE_UNUSED size_t ech_fmt_title_line(
    char *dst,
    size_t cap,
    const ech_ui_style_t *st,
    const char *text,
    int alert_mode
) {
    size_t pos;

    if (dst == NULL || cap == 0u) {
        return 0u;
    }
    dst[0] = '\0';
    pos = 0u;
    if (text == NULL) {
        text = "";
    }

    if (alert_mode) {
        if (st != NULL && st->use_color) {
            pos = ech_buf_append(dst, cap, pos, ECH_YELLOW_BOLD);
            pos = ech_buf_append(dst, cap, pos, "[ ! ] ");
            pos = ech_buf_append(dst, cap, pos, text);
            pos = ech_buf_append(dst, cap, pos, ECH_RST);
        } else {
            pos = ech_buf_append(dst, cap, pos, "[ ! ] ");
            pos = ech_buf_append(dst, cap, pos, text);
        }
        return pos;
    }

    if (st != NULL && st->standalone && st->use_utf8) {
        pos = ech_buf_append(dst, cap, pos, ECH_PLANET_UTF8);
        pos = ech_buf_append(dst, cap, pos, " ");
        if (st->use_color) {
            pos = ech_buf_append(dst, cap, pos, ECH_GOLD);
            pos = ech_buf_append(dst, cap, pos, text);
            pos = ech_buf_append(dst, cap, pos, ECH_RST);
        } else {
            pos = ech_buf_append(dst, cap, pos, text);
        }
        return pos;
    }

    if (st != NULL && st->standalone) {
        if (st->use_color) {
            pos = ech_buf_append(dst, cap, pos, ECH_GOLD);
            pos = ech_buf_append(dst, cap, pos, "[OK] ");
            pos = ech_buf_append(dst, cap, pos, text);
            pos = ech_buf_append(dst, cap, pos, ECH_RST);
        } else {
            pos = ech_buf_append(dst, cap, pos, "[OK] ");
            pos = ech_buf_append(dst, cap, pos, text);
        }
        return pos;
    }

    if (st != NULL && st->use_color) {
        pos = ech_buf_append(dst, cap, pos, ECH_CYAN_BOLD);
        pos = ech_buf_append(dst, cap, pos, "+ ");
        pos = ech_buf_append(dst, cap, pos, text);
        pos = ech_buf_append(dst, cap, pos, ECH_RST);
    } else {
        pos = ech_buf_append(dst, cap, pos, "+ ");
        pos = ech_buf_append(dst, cap, pos, text);
    }
    return pos;
}

/*
 * Column-0 Echelon Supervisor Header Line (used by echctl hud / pulse / list):
 * Always starts at column 0 with 🪐 (UTF-8) or [OK] (ASCII) when nominal,
 * or [ ! ] in Bright Yellow when alert_mode != 0.
 */
static ECH_MAYBE_UNUSED size_t ech_fmt_echctl_title(
    char *dst,
    size_t cap,
    const ech_ui_style_t *st,
    const char *text,
    int alert_mode
) {
    ech_ui_style_t forced;
    if (st != NULL) {
        forced = *st;
    } else {
        forced.use_color  = 0;
        forced.use_utf8   = 0;
        forced.standalone = 1;
    }
    forced.standalone = 1;
    return ech_fmt_title_line(dst, cap, &forced, text, alert_mode);
}

/*
 * Column-0 Final Nominal Success Sign-Off (never used on per-service rows):
 *   - UTF-8: 🪐 <text> (column 0, Gold if color enabled)
 *   - ASCII: [OK] <text>
 */
static ECH_MAYBE_UNUSED size_t ech_fmt_nominal_footer(
    char *dst,
    size_t cap,
    const ech_ui_style_t *st,
    const char *text
) {
    size_t pos;

    if (dst == NULL || cap == 0u) {
        return 0u;
    }
    dst[0] = '\0';
    pos = 0u;
    if (text == NULL) {
        text = "";
    }

    if (st != NULL && st->use_utf8) {
        pos = ech_buf_append(dst, cap, pos, ECH_PLANET_UTF8);
        pos = ech_buf_append(dst, cap, pos, " ");
        if (st->use_color) {
            pos = ech_buf_append(dst, cap, pos, ECH_GOLD);
            pos = ech_buf_append(dst, cap, pos, text);
            pos = ech_buf_append(dst, cap, pos, ECH_RST);
        } else {
            pos = ech_buf_append(dst, cap, pos, text);
        }
    } else if (st != NULL && st->use_color) {
        pos = ech_buf_append(dst, cap, pos, ECH_GOLD);
        pos = ech_buf_append(dst, cap, pos, "[OK] ");
        pos = ech_buf_append(dst, cap, pos, text);
        pos = ech_buf_append(dst, cap, pos, ECH_RST);
    } else {
        pos = ech_buf_append(dst, cap, pos, "[OK] ");
        pos = ech_buf_append(dst, cap, pos, text);
    }
    return pos;
}

/*
 * Column-0 Alert Footer Line (Bright Yellow [ ! ]):
 */
static ECH_MAYBE_UNUSED size_t ech_fmt_alert_footer(
    char *dst,
    size_t cap,
    const ech_ui_style_t *st,
    const char *text
) {
    return ech_fmt_title_line(dst, cap, st, text, 1);
}

/*
 * Per-Service Row Badge (strictly uniform ASCII — zero emoji spam):
 *   - ECH_BADGE_NOMINAL -> [ + ] (Gold/Amber)
 *   - ECH_BADGE_ACTIVE  -> [ * ] (Warm Orange)
 *   - ECH_BADGE_ALERT   -> [ ! ] (Bright Yellow)
 *   - ECH_BADGE_STOPPED -> [ - ] (Dim Gray)
 */
static ECH_MAYBE_UNUSED size_t ech_fmt_row_badge(
    char *dst,
    size_t cap,
    const ech_ui_style_t *st,
    int badge_kind
) {
    const char *color;
    const char *glyph;
    size_t pos;

    if (dst == NULL || cap == 0u) {
        return 0u;
    }
    dst[0] = '\0';
    pos = 0u;

    if (badge_kind == ECH_BADGE_NOMINAL) {
        color = ECH_GOLD;
        glyph = "[ + ]";
    } else if (badge_kind == ECH_BADGE_ACTIVE) {
        color = ECH_ORANGE;
        glyph = "[ * ]";
    } else if (badge_kind == ECH_BADGE_ALERT) {
        color = ECH_YELLOW_BOLD;
        glyph = "[ ! ]";
    } else {
        color = ECH_DIM;
        glyph = "[ - ]";
    }

    if (st != NULL && st->use_color) {
        pos = ech_buf_append(dst, cap, pos, color);
        pos = ech_buf_append(dst, cap, pos, glyph);
        pos = ech_buf_append(dst, cap, pos, ECH_RST);
    } else {
        pos = ech_buf_append(dst, cap, pos, glyph);
    }
    return pos;
}

#ifdef __cplusplus
}
#endif

#endif /* OMNIVAULT_ECHELON_BRANDING_H */
