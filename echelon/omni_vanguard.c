/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 1: Kernel Module Management — insmod, rmmod, modprobe, lsmod (Pure C89)
 *
 * - Filename:    omni_vanguard.c
 * - Layer Tier:  Tier 1 (Kernel & Metal Floor)
 * - Language:    ANSI C89 (Direct Linux syscalls + Layer 0 codec decompression)
 * - Description: Implements clean-room 'insmod', 'rmmod', 'modprobe', and
 *                'lsmod' using direct Linux finit_module/init_module/delete_module
 *                syscalls, /lib/modules/$(uname -r)/modules.dep dependency
 *                resolution, and transparent .ko.gz/.ko.xz/.ko.zst decompression
 *                powered by zero-dependency Layer 0 libarchutils.a codecs.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <limits.h>

#include "utility_deflate.h"
#include "utility_xz.h"
#include "utility_zstd.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifndef MODULE_INIT_IGNORE_MODVERSIONS
#define MODULE_INIT_IGNORE_MODVERSIONS 1
#endif
#ifndef MODULE_INIT_IGNORE_VERMAGIC
#define MODULE_INIT_IGNORE_VERMAGIC 2
#endif

/* ========================================================================= */
/* Module Name Normalization & Helpers                                       */
/* ========================================================================= */

static const char *vanguard_basename(const char *path) {
    const char *slash;
    if (!path) return "";
    slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static void normalize_modname(const char *src, char *dst, size_t dst_sz) {
    const char *base = vanguard_basename(src);
    size_t i = 0;
    size_t len;

    while (base[i] && i + 1U < dst_sz) {
        dst[i] = (base[i] == '-') ? '_' : base[i];
        i++;
    }
    dst[i] = '\0';

    /* Strip trailing .ko.gz, .ko.xz, .ko.zst, .ko */
    len = strlen(dst);
    if (len > 3 && strcmp(dst + len - 3, ".gz") == 0) {
        dst[len - 3] = '\0';
        len -= 3;
    } else if (len > 3 && strcmp(dst + len - 3, ".xz") == 0) {
        dst[len - 3] = '\0';
        len -= 3;
    } else if (len > 4 && strcmp(dst + len - 4, ".zst") == 0) {
        dst[len - 4] = '\0';
        len -= 4;
    }
    if (len > 3 && strcmp(dst + len - 3, ".ko") == 0) {
        dst[len - 3] = '\0';
    }
}

static int module_is_loaded(const char *modname) {
    FILE *fp;
    char line[512];
    char target[256];
    size_t tlen;

    normalize_modname(modname, target, sizeof(target));
    tlen = strlen(target);
    if (tlen == 0) return 0;

    fp = fopen("/proc/modules", "r");
    if (!fp) return 0;

    while (fgets(line, sizeof(line), fp) != NULL) {
        if (strncmp(line, target, tlen) == 0 &&
            (line[tlen] == ' ' || line[tlen] == '\t' || line[tlen] == '\n')) {
            fclose(fp);
            return 1;
        }
    }
    fclose(fp);
    return 0;
}

/* ========================================================================= */
/* Transparent .ko / .ko.gz / .ko.xz / .ko.zst Reader (Layer 0 Codecs)       */
/* ========================================================================= */

typedef enum {
    MOD_COMP_NONE = 0,
    MOD_COMP_GZIP = 1,
    MOD_COMP_XZ   = 2,
    MOD_COMP_ZSTD = 3
} mod_comp_t;

static mod_comp_t detect_compression(const unsigned char *buf, size_t len) {
    if (len >= 2 && buf[0] == 0x1FU && buf[1] == 0x8BU) {
        return MOD_COMP_GZIP;
    }
    if (len >= 6 &&
        buf[0] == 0xFDU && buf[1] == 0x37U && buf[2] == 0x7AU &&
        buf[3] == 0x58U && buf[4] == 0x5AU && buf[5] == 0x00U) {
        return MOD_COMP_XZ;
    }
    if (len >= 4 &&
        buf[0] == 0x28U && buf[1] == 0xB5U && buf[2] == 0x2FU && buf[3] == 0xFDU) {
        return MOD_COMP_ZSTD;
    }
    return MOD_COMP_NONE;
}

static const char *comp_label(mod_comp_t c) {
    switch (c) {
        case MOD_COMP_GZIP: return "gzip";
        case MOD_COMP_XZ:   return "xz";
        case MOD_COMP_ZSTD: return "zstd";
        default:            return "raw";
    }
}

static int read_entire_file(const char *path, unsigned char **out_buf, size_t *out_len) {
    int fd;
    unsigned char *buf = NULL;
    size_t len = 0;
    size_t cap = 65536U;
    ssize_t n;

    fd = open(path, O_RDONLY);
    if (fd < 0) return -1;

    buf = (unsigned char *)malloc(cap);
    if (!buf) {
        close(fd);
        errno = ENOMEM;
        return -1;
    }

    for (;;) {
        if (len + 16384U > cap) {
            size_t new_cap = cap * 2U;
            unsigned char *tmp = (unsigned char *)realloc(buf, new_cap);
            if (!tmp) {
                free(buf);
                close(fd);
                errno = ENOMEM;
                return -1;
            }
            buf = tmp;
            cap = new_cap;
        }
        n = read(fd, buf + len, cap - len);
        if (n < 0) {
            if (errno == EINTR) continue;
            free(buf);
            close(fd);
            return -1;
        }
        if (n == 0) break;
        len += (size_t)n;
    }

    close(fd);
    *out_buf = buf;
    *out_len = len;
    return 0;
}

static int grow_out_buf(unsigned char **out, size_t *cap, size_t used, size_t need) {
    size_t new_cap;
    unsigned char *tmp;
    if (used + need <= *cap) return 0;
    new_cap = (*cap == 0) ? 65536U : *cap;
    while (new_cap < used + need) {
        new_cap *= 2U;
    }
    tmp = (unsigned char *)realloc(*out, new_cap);
    if (!tmp) return -1;
    *out = tmp;
    *cap = new_cap;
    return 0;
}

static int decompress_gzip_buf(const unsigned char *in, size_t in_len,
                               unsigned char **out_buf, size_t *out_len) {
    utility_inflate_t *dec;
    unsigned char *out = NULL;
    size_t cap = 0;
    size_t used = 0;
    size_t in_off = 0;
    utility_deflate_status_t st;

    dec = (utility_inflate_t *)malloc(sizeof(utility_inflate_t));
    if (!dec) return -1;
    utility_inflate_init(dec, UTILITY_DEFLATE_MODE_GZIP);

    for (;;) {
        size_t consumed = 0;
        size_t produced = 0;
        if (grow_out_buf(&out, &cap, used, 32768U) != 0) {
            free(out);
            free(dec);
            return -1;
        }
        st = utility_inflate_step(dec,
                                  in + in_off, in_len - in_off, &consumed,
                                  out + used, cap - used, &produced, 1);
        in_off += consumed;
        used += produced;
        if (st == UTILITY_DEFLATE_STREAM_END) break;
        if (st == UTILITY_DEFLATE_OK || st == UTILITY_DEFLATE_OUT_FULL) continue;
        free(out);
        free(dec);
        return -1;
    }

    free(dec);
    *out_buf = out;
    *out_len = used;
    return 0;
}

static int decompress_xz_buf(const unsigned char *in, size_t in_len,
                             unsigned char **out_buf, size_t *out_len) {
    utility_xz_dec_t *dec;
    unsigned char *out = NULL;
    size_t cap = 0;
    size_t used = 0;
    size_t in_off = 0;
    utility_xz_status_t st;

    dec = (utility_xz_dec_t *)malloc(sizeof(utility_xz_dec_t));
    if (!dec) return -1;
    utility_xz_dec_init(dec, UTILITY_XZ_MAX_DICT_SIZE);

    for (;;) {
        size_t consumed = 0;
        size_t produced = 0;
        if (grow_out_buf(&out, &cap, used, 32768U) != 0) {
            utility_xz_dec_destroy(dec);
            free(dec);
            free(out);
            return -1;
        }
        st = utility_xz_dec_step(dec,
                                 in + in_off, in_len - in_off, &consumed,
                                 out + used, cap - used, &produced, 1);
        in_off += consumed;
        used += produced;
        if (st == UTILITY_XZ_STREAM_END) break;
        if (st == UTILITY_XZ_OK || st == UTILITY_XZ_OUT_FULL) continue;
        utility_xz_dec_destroy(dec);
        free(dec);
        free(out);
        return -1;
    }

    utility_xz_dec_destroy(dec);
    free(dec);
    *out_buf = out;
    *out_len = used;
    return 0;
}

static int decompress_zstd_buf(const unsigned char *in, size_t in_len,
                               unsigned char **out_buf, size_t *out_len) {
    utility_zstd_dec_t *dec;
    unsigned char *out = NULL;
    size_t cap = 0;
    size_t used = 0;
    size_t in_off = 0;
    utility_zstd_status_t st;

    dec = (utility_zstd_dec_t *)malloc(sizeof(utility_zstd_dec_t));
    if (!dec) return -1;
    utility_zstd_dec_init(dec, UTILITY_ZSTD_MAX_WINDOW);

    for (;;) {
        size_t consumed = 0;
        size_t produced = 0;
        if (grow_out_buf(&out, &cap, used, 32768U) != 0) {
            utility_zstd_dec_destroy(dec);
            free(dec);
            free(out);
            return -1;
        }
        st = utility_zstd_dec_step(dec,
                                   in + in_off, in_len - in_off, &consumed,
                                   out + used, cap - used, &produced, 1);
        in_off += consumed;
        used += produced;
        if (st == UTILITY_ZSTD_STREAM_END) break;
        if (st == UTILITY_ZSTD_OK || st == UTILITY_ZSTD_OUT_FULL) continue;
        utility_zstd_dec_destroy(dec);
        free(dec);
        free(out);
        return -1;
    }

    utility_zstd_dec_destroy(dec);
    free(dec);
    *out_buf = out;
    *out_len = used;
    return 0;
}

/* ========================================================================= */
/* Direct Kernel Module Load / Unload Syscalls                               */
/* ========================================================================= */

static int kernel_load_module_file(const char *path, const char *params,
                                   int force, int dry_run, int verbose) {
    unsigned char *raw = NULL;
    size_t raw_len = 0;
    unsigned char *img = NULL;
    size_t img_len = 0;
    mod_comp_t comp;
    int flags = 0;
    long rc;

    if (force) {
        flags = MODULE_INIT_IGNORE_MODVERSIONS | MODULE_INIT_IGNORE_VERMAGIC;
    }

    if (read_entire_file(path, &raw, &raw_len) != 0) {
        fprintf(stderr, "omnivault: cannot read module '%s': %s\n", path, strerror(errno));
        return 1;
    }

    comp = detect_compression(raw, raw_len);
    if (comp == MOD_COMP_GZIP) {
        if (decompress_gzip_buf(raw, raw_len, &img, &img_len) != 0) {
            fprintf(stderr, "omnivault: failed to decompress gzip module '%s'\n", path);
            free(raw);
            return 1;
        }
        free(raw);
    } else if (comp == MOD_COMP_XZ) {
        if (decompress_xz_buf(raw, raw_len, &img, &img_len) != 0) {
            fprintf(stderr, "omnivault: failed to decompress xz module '%s'\n", path);
            free(raw);
            return 1;
        }
        free(raw);
    } else if (comp == MOD_COMP_ZSTD) {
        if (decompress_zstd_buf(raw, raw_len, &img, &img_len) != 0) {
            fprintf(stderr, "omnivault: failed to decompress zstd module '%s'\n", path);
            free(raw);
            return 1;
        }
        free(raw);
    } else {
        img = raw;
        img_len = raw_len;
    }

    if (verbose || dry_run) {
        printf("insmod %s (%s -> %lu bytes)%s%s\n",
               path,
               comp_label(comp),
               (unsigned long)img_len,
               (params && *params) ? " " : "",
               (params && *params) ? params : "");
    }

    if (dry_run) {
        free(img);
        return 0;
    }

#ifdef SYS_finit_module
    if (comp == MOD_COMP_NONE) {
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            rc = syscall(SYS_finit_module, fd, params ? params : "", flags);
            close(fd);
            free(img);
            if (rc == 0) return 0;
            if (errno != ENOSYS) {
                fprintf(stderr, "omnivault: could not insert module '%s': %s\n", path, strerror(errno));
                return 1;
            }
            /* Re-read on ENOSYS fallback */
            if (read_entire_file(path, &img, &img_len) != 0) return 1;
        }
    }
#endif

    rc = syscall(SYS_init_module, img, (unsigned long)img_len, params ? params : "");
    free(img);
    if (rc != 0) {
        fprintf(stderr, "omnivault: could not insert module '%s': %s\n", path, strerror(errno));
        return 1;
    }
    return 0;
}

static int kernel_unload_module(const char *name_in, int force, int wait_mod,
                                int dry_run, int verbose) {
    char name[256];
    int flags = 0;
    long rc;

    normalize_modname(name_in, name, sizeof(name));
    if (!wait_mod) flags |= O_NONBLOCK;
    if (force)     flags |= O_TRUNC;

    if (verbose || dry_run) {
        printf("rmmod %s\n", name);
    }
    if (dry_run) return 0;

    rc = syscall(SYS_delete_module, name, flags);
    if (rc != 0) {
        fprintf(stderr, "omnivault rmmod: ERROR: could not remove '%s': %s\n", name, strerror(errno));
        return 1;
    }
    return 0;
}

/* ========================================================================= */
/* modules.dep Graph Loader for modprobe                                     */
/* ========================================================================= */

typedef struct {
    char  *modname;
    char  *rel_path;
    char **deps;
    size_t n_deps;
} dep_entry_t;

typedef struct {
    dep_entry_t *items;
    size_t       count;
    size_t       cap;
} dep_table_t;

static void dep_table_free(dep_table_t *t) {
    size_t i, j;
    for (i = 0; i < t->count; i++) {
        free(t->items[i].modname);
        free(t->items[i].rel_path);
        for (j = 0; j < t->items[i].n_deps; j++) {
            free(t->items[i].deps[j]);
        }
        free(t->items[i].deps);
    }
    free(t->items);
    t->items = NULL;
    t->count = 0;
    t->cap = 0;
}

static char *vanguard_strdup(const char *s) {
    size_t n = strlen(s) + 1U;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static int dep_table_load(dep_table_t *t, const char *dep_file) {
    FILE *fp;
    char line[4096];

    memset(t, 0, sizeof(*t));
    fp = fopen(dep_file, "r");
    if (!fp) return -1;

    while (fgets(line, sizeof(line), fp) != NULL) {
        char *colon;
        char *p;
        char norm[256];
        dep_entry_t *ent;

        /* Strip newline */
        p = strchr(line, '\n');
        if (p) *p = '\0';
        p = strchr(line, '\r');
        if (p) *p = '\0';

        if (line[0] == '\0' || line[0] == '#') continue;
        colon = strchr(line, ':');
        if (!colon) continue;
        *colon = '\0';

        if (t->count == t->cap) {
            size_t ncap = (t->cap == 0) ? 64U : (t->cap * 2U);
            dep_entry_t *tmp = (dep_entry_t *)realloc(t->items, ncap * sizeof(dep_entry_t));
            if (!tmp) {
                fclose(fp);
                dep_table_free(t);
                return -1;
            }
            t->items = tmp;
            t->cap = ncap;
        }

        ent = &t->items[t->count++];
        memset(ent, 0, sizeof(*ent));
        normalize_modname(line, norm, sizeof(norm));
        ent->modname = vanguard_strdup(norm);
        ent->rel_path = vanguard_strdup(line);

        p = colon + 1;
        while (*p) {
            char *tok_start;
            char saved;
            char **dtmp;
            while (*p && isspace((unsigned char)*p)) p++;
            if (!*p) break;
            tok_start = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            saved = *p;
            *p = '\0';

            dtmp = (char **)realloc(ent->deps, (ent->n_deps + 1U) * sizeof(char *));
            if (dtmp) {
                ent->deps = dtmp;
                ent->deps[ent->n_deps++] = vanguard_strdup(tok_start);
            }
            if (saved) p++;
        }
    }

    fclose(fp);
    return 0;
}

static const dep_entry_t *dep_find_by_name(const dep_table_t *t, const char *name_or_path) {
    char norm[256];
    size_t i;
    normalize_modname(name_or_path, norm, sizeof(norm));
    for (i = 0; i < t->count; i++) {
        if (strcmp(t->items[i].modname, norm) == 0 ||
            strcmp(t->items[i].rel_path, name_or_path) == 0) {
            return &t->items[i];
        }
    }
    return NULL;
}

static void build_full_mod_path(const char *mod_dir, const char *rel_path, char *out, size_t out_sz) {
    if (rel_path[0] == '/') {
        snprintf(out, out_sz, "%s", rel_path);
    } else {
        snprintf(out, out_sz, "%s/%s", mod_dir, rel_path);
    }
}

static int modprobe_load_recursive(const dep_table_t *t, const char *mod_dir,
                                   const dep_entry_t *ent, const char *params,
                                   int force, int dry_run, int verbose, int depth) {
    size_t i;
    char full_path[PATH_MAX];

    if (!ent || depth > 32) return 1;

    /* Load dependencies first (bottom-up order: modules.dep lists deepest last) */
    for (i = ent->n_deps; i > 0; i--) {
        const dep_entry_t *dep_ent = dep_find_by_name(t, ent->deps[i - 1U]);
        if (dep_ent) {
            if (!force && !dry_run && module_is_loaded(dep_ent->modname)) continue;
            if (modprobe_load_recursive(t, mod_dir, dep_ent, "", force, dry_run, verbose, depth + 1) != 0) {
                return 1;
            }
        } else {
            char dep_full[PATH_MAX];
            char dep_norm[256];
            normalize_modname(ent->deps[i - 1U], dep_norm, sizeof(dep_norm));
            if (!force && !dry_run && module_is_loaded(dep_norm)) continue;
            build_full_mod_path(mod_dir, ent->deps[i - 1U], dep_full, sizeof(dep_full));
            if (kernel_load_module_file(dep_full, "", force, dry_run, verbose) != 0) {
                return 1;
            }
        }
    }

    if (!force && !dry_run && module_is_loaded(ent->modname)) {
        return 0;
    }

    build_full_mod_path(mod_dir, ent->rel_path, full_path, sizeof(full_path));
    return kernel_load_module_file(full_path, params, force, dry_run, verbose);
}

/* ========================================================================= */
/* Applets: insmod, rmmod, modprobe, lsmod                                   */
/* ========================================================================= */

static int applet_insmod(int argc, char **argv) {
    int force = 0;
    int verbose = 0;
    int dry_run = 0;
    int i = 1;
    const char *path = NULL;
    char params[2048];
    size_t plen = 0;

    params[0] = '\0';
    while (i < argc && argv[i][0] == '-') {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: insmod [-f] [-v] [-n] <module.ko[.gz|.xz|.zst]> [param=val ...]\n");
            return 0;
        } else if (strcmp(argv[i], "-f") == 0) {
            force = 1;
        } else if (strcmp(argv[i], "-v") == 0) {
            verbose = 1;
        } else if (strcmp(argv[i], "-n") == 0) {
            dry_run = 1;
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else {
            fprintf(stderr, "omnivault insmod: unrecognized option '%s'\n", argv[i]);
            return 1;
        }
        i++;
    }

    if (i >= argc) {
        fprintf(stderr, "omnivault insmod: missing module filename\n");
        return 1;
    }
    path = argv[i++];

    for (; i < argc; i++) {
        size_t alen = strlen(argv[i]);
        if (plen + alen + 2U < sizeof(params)) {
            if (plen > 0) params[plen++] = ' ';
            memcpy(params + plen, argv[i], alen);
            plen += alen;
            params[plen] = '\0';
        }
    }

    return kernel_load_module_file(path, params, force, dry_run, verbose);
}

static int applet_rmmod(int argc, char **argv) {
    int force = 0;
    int wait_mod = 0;
    int verbose = 0;
    int dry_run = 0;
    int i = 1;
    int status = 0;

    while (i < argc && argv[i][0] == '-') {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: rmmod [-f] [-w] [-v] [-n] <module_name>...\n");
            return 0;
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else {
            const char *p = argv[i] + 1;
            while (*p) {
                if (*p == 'f') force = 1;
                else if (*p == 'w') wait_mod = 1;
                else if (*p == 'v') verbose = 1;
                else if (*p == 'n') dry_run = 1;
                else {
                    fprintf(stderr, "omnivault rmmod: invalid option -- '%c'\n", *p);
                    return 1;
                }
                p++;
            }
        }
        i++;
    }

    if (i >= argc) {
        fprintf(stderr, "omnivault rmmod: missing module name\n");
        return 1;
    }

    for (; i < argc; i++) {
        if (kernel_unload_module(argv[i], force, wait_mod, dry_run, verbose) != 0) {
            status = 1;
        }
    }
    return status;
}

static int applet_modprobe(int argc, char **argv) {
    int remove_mode = 0;
    int force = 0;
    int dry_run = 0;
    int verbose = 0;
    int quiet = 0;
    const char *base_root = "";
    const char *kver_override = NULL;
    char kver[128];
    char mod_dir[PATH_MAX];
    char dep_file[PATH_MAX];
    dep_table_t deps;
    int i = 1;
    const char *target_mod = NULL;
    char params[2048];
    size_t plen = 0;
    const dep_entry_t *ent;
    int rc = 0;

    params[0] = '\0';
    while (i < argc && argv[i][0] == '-') {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: modprobe [-r] [-f] [-n] [-v] [-q] [-d ROOT] [-S KVER] <module> [params...]\n");
            return 0;
        } else if (strcmp(argv[i], "--dry-run") == 0) {
            dry_run = 1;
        } else if (strcmp(argv[i], "--remove") == 0) {
            remove_mode = 1;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            verbose = 1;
        } else if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "--force") == 0) {
            force = 1;
        } else if (strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--dirname") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "omnivault modprobe: option '%s' requires an argument\n", argv[i]);
                return 1;
            }
            base_root = argv[++i];
        } else if (strcmp(argv[i], "-S") == 0 || strcmp(argv[i], "--set-version") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "omnivault modprobe: option '%s' requires an argument\n", argv[i]);
                return 1;
            }
            kver_override = argv[++i];
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else {
            const char *p = argv[i] + 1;
            while (*p) {
                if (*p == 'r') remove_mode = 1;
                else if (*p == 'f') force = 1;
                else if (*p == 'n') dry_run = 1;
                else if (*p == 'v') verbose = 1;
                else if (*p == 'q') quiet = 1;
                else if (*p == 'a' || *p == 'b') { /* accepted */ }
                else {
                    fprintf(stderr, "omnivault modprobe: invalid option -- '%c'\n", *p);
                    return 1;
                }
                p++;
            }
        }
        i++;
    }

    if (i >= argc) {
        fprintf(stderr, "omnivault modprobe: missing module name\n");
        return 1;
    }

    if (kver_override) {
        strncpy(kver, kver_override, sizeof(kver) - 1);
        kver[sizeof(kver) - 1] = '\0';
    } else {
        struct utsname uts;
        if (uname(&uts) == 0) {
            strncpy(kver, uts.release, sizeof(kver) - 1);
            kver[sizeof(kver) - 1] = '\0';
        } else {
            strcpy(kver, "unknown");
        }
    }

    snprintf(mod_dir, sizeof(mod_dir), "%s/lib/modules/%s", base_root, kver);
    snprintf(dep_file, sizeof(dep_file), "%s/modules.dep", mod_dir);

    if (dep_table_load(&deps, dep_file) != 0) {
        if (remove_mode) {
            /* Allow direct rmmod fallback even without modules.dep */
            for (; i < argc; i++) {
                if (kernel_unload_module(argv[i], force, 0, dry_run, verbose) != 0) rc = 1;
            }
            return rc;
        }
        if (!quiet) {
            fprintf(stderr, "omnivault modprobe: cannot open '%s': %s\n", dep_file, strerror(errno));
        }
        return 1;
    }

    if (remove_mode) {
        for (; i < argc; i++) {
            ent = dep_find_by_name(&deps, argv[i]);
            if (kernel_unload_module(argv[i], force, 0, dry_run, verbose) != 0) {
                rc = 1;
            } else if (ent) {
                size_t d;
                for (d = 0; d < ent->n_deps; d++) {
                    /* Best-effort unload of unused dependencies */
                    (void)kernel_unload_module(ent->deps[d], 0, 0, dry_run, verbose);
                }
            }
        }
        dep_table_free(&deps);
        return rc;
    }

    target_mod = argv[i++];
    for (; i < argc; i++) {
        size_t alen = strlen(argv[i]);
        if (plen + alen + 2U < sizeof(params)) {
            if (plen > 0) params[plen++] = ' ';
            memcpy(params + plen, argv[i], alen);
            plen += alen;
            params[plen] = '\0';
        }
    }

    ent = dep_find_by_name(&deps, target_mod);
    if (!ent) {
        if (!quiet) {
            fprintf(stderr, "omnivault modprobe: FATAL: Module %s not found in directory %s\n",
                    target_mod, mod_dir);
        }
        dep_table_free(&deps);
        return 1;
    }

    rc = modprobe_load_recursive(&deps, mod_dir, ent, params, force, dry_run, verbose, 0);
    dep_table_free(&deps);
    return rc;
}

static int applet_lsmod(int argc, char **argv) {
    FILE *fp;
    char line[512];
    (void)argc; (void)argv;

    fp = fopen("/proc/modules", "r");
    if (!fp) {
        fprintf(stderr, "omnivault lsmod: cannot open /proc/modules: %s\n", strerror(errno));
        return 1;
    }
    printf("%-24s %10s  %s\n", "Module", "Size", "Used by");
    while (fgets(line, sizeof(line), fp) != NULL) {
        char name[128], size[32], used[32], deps[256];
        int n;
        deps[0] = '\0';
        n = sscanf(line, "%127s %31s %31s %255s", name, size, used, deps);
        if (n >= 3) {
            if (n >= 4 && strcmp(deps, "-") != 0) {
                size_t dlen = strlen(deps);
                if (dlen > 0 && deps[dlen - 1] == ',') deps[dlen - 1] = '\0';
                printf("%-24s %10s  %s %s\n", name, size, used, deps);
            } else {
                printf("%-24s %10s  %s\n", name, size, used);
            }
        }
    }
    fclose(fp);
    return 0;
}

int omni_vanguard_main(int argc, char **argv) {
    const char *prog;
    if (argc < 1) return 1;

    prog = vanguard_basename(argv[0]);
    if (strcmp(prog, "insmod") == 0)   return applet_insmod(argc, argv);
    if (strcmp(prog, "rmmod") == 0)    return applet_rmmod(argc, argv);
    if (strcmp(prog, "modprobe") == 0) return applet_modprobe(argc, argv);
    if (strcmp(prog, "lsmod") == 0)    return applet_lsmod(argc, argv);

    if (argc > 1) {
        if (strcmp(argv[1], "insmod") == 0)   return applet_insmod(argc - 1, argv + 1);
        if (strcmp(argv[1], "rmmod") == 0)    return applet_rmmod(argc - 1, argv + 1);
        if (strcmp(argv[1], "modprobe") == 0) return applet_modprobe(argc - 1, argv + 1);
        if (strcmp(argv[1], "lsmod") == 0)    return applet_lsmod(argc - 1, argv + 1);
    }

    return applet_lsmod(argc, argv);
}
