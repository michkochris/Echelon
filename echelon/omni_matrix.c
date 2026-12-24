/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 1: Core Filesystem Utilities / The Grid Fabric (Pure C89 / ISO C90)
 *
 * - Filename:    omni_matrix.c
 * - Layer Tier:  Tier 1 (Kernel & Metal Floor)
 * - Language:    ANSI C89 (Clean-Room GPLv3 POSIX/GNU Coreutils)
 * - Description: Implements full-featured coreutils applets (cat, mkdir, rm,
 *                touch, ls, cp, mv, dd, sanitize) consuming Layer-0/1 primitives.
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
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <errno.h>
#include <time.h>
#include <pwd.h>
#include <grp.h>
#include <limits.h>

#include "utility_matter.h"
#include "utility_neomatter.h"
#include "utility_voidmatter.h"
#include "utility_spinmatter.h"
#include "utility_antimatter.h"
#include "utility_nullmatter.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* ========================================================================= */
/* Helpers                                                                   */
/* ========================================================================= */

static int write_all_fd(int fd, const unsigned char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, buf + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static const char *matrix_basename(const char *path) {
    const char *p;
    size_t len;
    if (!path || !*path) return ".";
    len = strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;
    p = path + len;
    while (p > path && *(p - 1) != '/') p--;
    return p;
}

static int path_is_dir(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}

/* ========================================================================= */
/* cat: -n, -b, -v, -E, -T, -s, -u, -, multiple files                        */
/* ========================================================================= */

typedef struct {
    int opt_n;
    int opt_b;
    int opt_v;
    int opt_E;
    int opt_T;
    int opt_s;
    int opt_u;
    unsigned long line_no;
    int at_bol;
    int prev_blank;
} cat_state_t;

static void cat_emit_char(unsigned char c, const cat_state_t *st, FILE *out) {
    if (c == '\t' && st->opt_T) {
        fputs("^I", out);
        return;
    }
    if (st->opt_v && c != '\n' && c != '\t') {
        if (c >= 128) {
            fputs("M-", out);
            c = (unsigned char)(c - 128);
        }
        if (c < 32) {
            fputc('^', out);
            fputc((int)(c + 64), out);
            return;
        }
        if (c == 127) {
            fputs("^?", out);
            return;
        }
    }
    fputc((int)c, out);
}

static int cat_fd_stream(int fd, const char *name, cat_state_t *st) {
    unsigned char buf[8192];
    ssize_t n;
    int need_format = (st->opt_n || st->opt_b || st->opt_v || st->opt_E || st->opt_T || st->opt_s);

    if (!need_format) {
        while ((n = read(fd, buf, sizeof(buf))) > 0) {
            if (write_all_fd(STDOUT_FILENO, buf, (size_t)n) != 0) {
                fprintf(stderr, "omnivault cat: write error: %s\n", strerror(errno));
                return 1;
            }
        }
        if (n < 0) {
            fprintf(stderr, "omnivault cat: %s: %s\n", name, strerror(errno));
            return 1;
        }
        return 0;
    }

    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        ssize_t i;
        for (i = 0; i < n; i++) {
            unsigned char c = buf[i];
            if (st->at_bol) {
                int is_blank = (c == '\n');
                if (st->opt_s && is_blank) {
                    if (st->prev_blank) {
                        continue;
                    }
                    st->prev_blank = 1;
                } else {
                    st->prev_blank = 0;
                }
                if (st->opt_b) {
                    if (!is_blank) {
                        fprintf(stdout, "%6lu\t", ++st->line_no);
                    }
                } else if (st->opt_n) {
                    fprintf(stdout, "%6lu\t", ++st->line_no);
                }
                st->at_bol = 0;
            }
            if (c == '\n') {
                if (st->opt_E) fputc('$', stdout);
                fputc('\n', stdout);
                st->at_bol = 1;
            } else {
                cat_emit_char(c, st, stdout);
            }
        }
        if (st->opt_u) fflush(stdout);
    }

    if (n < 0) {
        fprintf(stderr, "omnivault cat: %s: %s\n", name, strerror(errno));
        return 1;
    }
    fflush(stdout);
    return 0;
}

static int applet_cat(int argc, char **argv) {
    cat_state_t st;
    int i;
    int end_opts = 0;
    int file_count = 0;
    int status = 0;

    memset(&st, 0, sizeof(st));
    st.at_bol = 1;

    for (i = 1; i < argc; i++) {
        if (!end_opts && strcmp(argv[i], "--") == 0) {
            end_opts = 1;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "--help") == 0) {
            printf("Usage: cat [-nbvETsu] [FILE]...\n");
            return 0;
        }
        if (!end_opts && argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p = argv[i] + 1;
            while (*p) {
                if (*p == 'n') st.opt_n = 1;
                else if (*p == 'b') { st.opt_b = 1; st.opt_n = 0; }
                else if (*p == 'v') st.opt_v = 1;
                else if (*p == 'E') st.opt_E = 1;
                else if (*p == 'T') st.opt_T = 1;
                else if (*p == 'A') { st.opt_v = 1; st.opt_E = 1; st.opt_T = 1; }
                else if (*p == 'e') { st.opt_v = 1; st.opt_E = 1; }
                else if (*p == 't') { st.opt_v = 1; st.opt_T = 1; }
                else if (*p == 's') st.opt_s = 1;
                else if (*p == 'u') st.opt_u = 1;
                else {
                    fprintf(stderr, "omnivault cat: invalid option -- '%c'\n", *p);
                    return 1;
                }
                p++;
            }
        } else {
            file_count++;
        }
    }

    if (file_count == 0) {
        return cat_fd_stream(STDIN_FILENO, "-", &st);
    }

    end_opts = 0;
    for (i = 1; i < argc; i++) {
        if (!end_opts && strcmp(argv[i], "--") == 0) {
            end_opts = 1;
            continue;
        }
        if (!end_opts && argv[i][0] == '-' && argv[i][1] != '\0') {
            continue;
        }
        if (strcmp(argv[i], "-") == 0) {
            if (cat_fd_stream(STDIN_FILENO, "-", &st) != 0) status = 1;
        } else {
            int fd = open(argv[i], O_RDONLY);
            if (fd < 0) {
                fprintf(stderr, "omnivault cat: %s: %s\n", argv[i], strerror(errno));
                status = 1;
                continue;
            }
            if (cat_fd_stream(fd, argv[i], &st) != 0) status = 1;
            close(fd);
        }
    }
    return status;
}

/* ========================================================================= */
/* cp / mkdir / rm / touch -> Layer 1 nullmatter                             */
/* ========================================================================= */

static int applet_cp(int argc, char **argv) {
    return utility_nullmatter_dispatch(NULL, "cp", argc, argv);
}

static int applet_mkdir(int argc, char **argv) {
    return utility_nullmatter_dispatch(NULL, "mkdir", argc, argv);
}

static int applet_rm(int argc, char **argv) {
    return utility_nullmatter_dispatch(NULL, "rm", argc, argv);
}

static int applet_touch(int argc, char **argv) {
    return utility_nullmatter_dispatch(NULL, "touch", argc, argv);
}

/* ========================================================================= */
/* mv: -f, -n, -v, -t DIR, multi-source move into target dir, EXDEV fallback */
/* ========================================================================= */

static int mv_single(const char *src, const char *dst, int opt_f, int opt_n, int opt_v) {
    struct stat st_dst;
    int dst_exists = (lstat(dst, &st_dst) == 0);

    (void)opt_f;
    if (dst_exists && opt_n) {
        return 0;
    }

    if (rename(src, dst) == 0) {
        if (opt_v) printf("renamed '%s' -> '%s'\n", src, dst);
        return 0;
    }

    if (errno == EXDEV) {
        struct stat st_src;
        int is_dir = (lstat(src, &st_src) == 0 && S_ISDIR(st_src.st_mode));
        int cp_rc;
        if (is_dir) {
            char *cp_argv[5];
            cp_argv[0] = (char *)"cp";
            cp_argv[1] = (char *)"-r";
            cp_argv[2] = (char *)src;
            cp_argv[3] = (char *)dst;
            cp_argv[4] = NULL;
            cp_rc = utility_nullmatter_dispatch(NULL, "cp", 4, cp_argv);
        } else {
            char *cp_argv[4];
            cp_argv[0] = (char *)"cp";
            cp_argv[1] = (char *)src;
            cp_argv[2] = (char *)dst;
            cp_argv[3] = NULL;
            cp_rc = utility_nullmatter_dispatch(NULL, "cp", 3, cp_argv);
        }
        if (cp_rc != 0) {
            fprintf(stderr, "omnivault mv: failed cross-device copy '%s' -> '%s'\n", src, dst);
            return 1;
        }
        {
            char *rm_argv[4];
            rm_argv[0] = (char *)"rm";
            rm_argv[1] = (char *)"-rf";
            rm_argv[2] = (char *)src;
            rm_argv[3] = NULL;
            if (utility_nullmatter_dispatch(NULL, "rm", 3, rm_argv) != 0) {
                fprintf(stderr, "omnivault mv: copied '%s' but failed to remove source\n", src);
                return 1;
            }
        }
        if (opt_v) printf("renamed '%s' -> '%s'\n", src, dst);
        return 0;
    }

    fprintf(stderr, "omnivault mv: cannot move '%s' to '%s': %s\n", src, dst, strerror(errno));
    return 1;
}

static int applet_mv(int argc, char **argv) {
    int opt_f = 0;
    int opt_n = 0;
    int opt_v = 0;
    const char *target_dir = NULL;
    const char **operands = NULL;
    int n_ops = 0;
    int i;
    int end_opts = 0;
    int status = 0;

    operands = (const char **)malloc((size_t)(argc + 1) * sizeof(const char *));
    if (!operands) return 1;

    for (i = 1; i < argc; i++) {
        if (!end_opts && strcmp(argv[i], "--") == 0) {
            end_opts = 1;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "--help") == 0) {
            printf("Usage: mv [-fnv] [-t DIR] SOURCE... DEST\n");
            free(operands);
            return 0;
        }
        if (!end_opts && strcmp(argv[i], "-t") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "omnivault mv: option '-t' requires an argument\n");
                free(operands);
                return 1;
            }
            target_dir = argv[++i];
            continue;
        }
        if (!end_opts && argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p = argv[i] + 1;
            while (*p) {
                if (*p == 'f') { opt_f = 1; opt_n = 0; }
                else if (*p == 'n') { opt_n = 1; opt_f = 0; }
                else if (*p == 'v') opt_v = 1;
                else if (*p == 'i') { /* non-interactive rescue mode: no-op */ }
                else {
                    fprintf(stderr, "omnivault mv: invalid option -- '%c'\n", *p);
                    free(operands);
                    return 1;
                }
                p++;
            }
        } else {
            operands[n_ops++] = argv[i];
        }
    }

    if (target_dir) {
        if (n_ops < 1) {
            fprintf(stderr, "omnivault mv: missing file operand\n");
            free(operands);
            return 1;
        }
        if (!path_is_dir(target_dir)) {
            fprintf(stderr, "omnivault mv: target '%s' is not a directory\n", target_dir);
            free(operands);
            return 1;
        }
        for (i = 0; i < n_ops; i++) {
            char dst_buf[PATH_MAX];
            const char *base = matrix_basename(operands[i]);
            size_t tlen = strlen(target_dir);
            if (tlen > 0 && target_dir[tlen - 1] == '/') {
                snprintf(dst_buf, sizeof(dst_buf), "%s%s", target_dir, base);
            } else {
                snprintf(dst_buf, sizeof(dst_buf), "%s/%s", target_dir, base);
            }
            if (mv_single(operands[i], dst_buf, opt_f, opt_n, opt_v) != 0) status = 1;
        }
    } else {
        const char *dst;
        int dst_is_dir;
        if (n_ops < 2) {
            fprintf(stderr, "omnivault mv: missing file operand\n");
            free(operands);
            return 1;
        }
        dst = operands[n_ops - 1];
        dst_is_dir = path_is_dir(dst);
        if (n_ops > 2 && !dst_is_dir) {
            fprintf(stderr, "omnivault mv: target '%s' is not a directory\n", dst);
            free(operands);
            return 1;
        }
        if (dst_is_dir) {
            size_t dlen = strlen(dst);
            for (i = 0; i < n_ops - 1; i++) {
                char dst_buf[PATH_MAX];
                const char *base = matrix_basename(operands[i]);
                if (dlen > 0 && dst[dlen - 1] == '/') {
                    snprintf(dst_buf, sizeof(dst_buf), "%s%s", dst, base);
                } else {
                    snprintf(dst_buf, sizeof(dst_buf), "%s/%s", dst, base);
                }
                if (mv_single(operands[i], dst_buf, opt_f, opt_n, opt_v) != 0) status = 1;
            }
        } else {
            status = mv_single(operands[0], dst, opt_f, opt_n, opt_v);
        }
    }

    free(operands);
    return status;
}

/* ========================================================================= */
/* dd: if=, of=, bs=, ibs=, obs=, count=, skip=, seek=, status=, conv=       */
/* ========================================================================= */

static int dd_parse_size(const char *s, unsigned long *out_val) {
    char *end = NULL;
    unsigned long val;
    unsigned long mult = 1UL;

    if (!s || !*s) return -1;
    errno = 0;
    val = strtoul(s, &end, 10);
    if (errno != 0 || end == s) return -1;

    if (*end == '\0') {
        mult = 1UL;
    } else if (strcmp(end, "c") == 0) {
        mult = 1UL;
    } else if (strcmp(end, "w") == 0) {
        mult = 2UL;
    } else if (strcmp(end, "b") == 0) {
        mult = 512UL;
    } else if (strcmp(end, "kB") == 0) {
        mult = 1000UL;
    } else if (strcmp(end, "K") == 0 || strcmp(end, "KiB") == 0 || strcmp(end, "k") == 0) {
        mult = 1024UL;
    } else if (strcmp(end, "MB") == 0) {
        mult = 1000UL * 1000UL;
    } else if (strcmp(end, "M") == 0 || strcmp(end, "MiB") == 0 || strcmp(end, "m") == 0) {
        mult = 1024UL * 1024UL;
    } else if (strcmp(end, "GB") == 0) {
        mult = 1000UL * 1000UL * 1000UL;
    } else if (strcmp(end, "G") == 0 || strcmp(end, "GiB") == 0 || strcmp(end, "g") == 0) {
        mult = 1024UL * 1024UL * 1024UL;
    } else {
        return -1;
    }

    if (mult > 1UL && val > (ULONG_MAX / mult)) return -1;
    *out_val = val * mult;
    return 0;
}

static double dd_now_sec(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
    }
    return (double)time(NULL);
}

static int applet_dd(int argc, char **argv) {
    const char *ifile = NULL;
    const char *ofile = NULL;
    unsigned long ibs = 512UL;
    unsigned long obs = 512UL;
    int has_bs = 0;
    int has_count = 0;
    unsigned long count_limit = 0UL;
    unsigned long skip_blocks = 0UL;
    unsigned long seek_blocks = 0UL;
    int status_none = 0;
    int status_noxfer = 0;
    int conv_notrunc = 0;
    int conv_sync = 0;
    int conv_fsync = 0;
    int conv_noerror = 0;
    int in_fd = STDIN_FILENO;
    int out_fd = STDOUT_FILENO;
    unsigned char *in_buf = NULL;
    unsigned char *out_buf = NULL;
    size_t out_fill = 0;
    unsigned long full_in = 0UL, part_in = 0UL;
    unsigned long full_out = 0UL, part_out = 0UL;
    unsigned long total_bytes = 0UL;
    unsigned long blocks_read = 0UL;
    double t_start, t_elapsed;
    int i;
    int rc = 0;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: dd [if=FILE] [of=FILE] [bs=N] [ibs=N] [obs=N] [count=N] [skip=N] [seek=N] [conv=notrunc,sync,fsync,noerror] [status=none|noxfer]\n");
            return 0;
        } else if (strncmp(argv[i], "if=", 3) == 0) {
            ifile = argv[i] + 3;
        } else if (strncmp(argv[i], "of=", 3) == 0) {
            ofile = argv[i] + 3;
        } else if (strncmp(argv[i], "bs=", 3) == 0) {
            unsigned long v = 0;
            if (dd_parse_size(argv[i] + 3, &v) != 0 || v == 0) {
                fprintf(stderr, "omnivault dd: invalid number '%s'\n", argv[i] + 3);
                return 1;
            }
            ibs = v;
            obs = v;
            has_bs = 1;
        } else if (strncmp(argv[i], "ibs=", 4) == 0) {
            unsigned long v = 0;
            if (dd_parse_size(argv[i] + 4, &v) != 0 || v == 0) {
                fprintf(stderr, "omnivault dd: invalid number '%s'\n", argv[i] + 4);
                return 1;
            }
            ibs = v;
        } else if (strncmp(argv[i], "obs=", 4) == 0) {
            unsigned long v = 0;
            if (dd_parse_size(argv[i] + 4, &v) != 0 || v == 0) {
                fprintf(stderr, "omnivault dd: invalid number '%s'\n", argv[i] + 4);
                return 1;
            }
            obs = v;
        } else if (strncmp(argv[i], "count=", 6) == 0) {
            if (dd_parse_size(argv[i] + 6, &count_limit) != 0) {
                fprintf(stderr, "omnivault dd: invalid count '%s'\n", argv[i] + 6);
                return 1;
            }
            has_count = 1;
        } else if (strncmp(argv[i], "skip=", 5) == 0) {
            if (dd_parse_size(argv[i] + 5, &skip_blocks) != 0) {
                fprintf(stderr, "omnivault dd: invalid skip '%s'\n", argv[i] + 5);
                return 1;
            }
        } else if (strncmp(argv[i], "seek=", 5) == 0) {
            if (dd_parse_size(argv[i] + 5, &seek_blocks) != 0) {
                fprintf(stderr, "omnivault dd: invalid seek '%s'\n", argv[i] + 5);
                return 1;
            }
        } else if (strncmp(argv[i], "status=", 7) == 0) {
            const char *sv = argv[i] + 7;
            if (strcmp(sv, "none") == 0) status_none = 1;
            else if (strcmp(sv, "noxfer") == 0) status_noxfer = 1;
            else if (strcmp(sv, "progress") == 0) { /* default summary */ }
            else {
                fprintf(stderr, "omnivault dd: invalid status level '%s'\n", sv);
                return 1;
            }
        } else if (strncmp(argv[i], "conv=", 5) == 0) {
            char tmp[256];
            char *tok;
            strncpy(tmp, argv[i] + 5, sizeof(tmp) - 1);
            tmp[sizeof(tmp) - 1] = '\0';
            tok = strtok(tmp, ",");
            while (tok) {
                if (strcmp(tok, "notrunc") == 0) conv_notrunc = 1;
                else if (strcmp(tok, "sync") == 0) conv_sync = 1;
                else if (strcmp(tok, "fsync") == 0) conv_fsync = 1;
                else if (strcmp(tok, "noerror") == 0) conv_noerror = 1;
                else {
                    fprintf(stderr, "omnivault dd: invalid conversion '%s'\n", tok);
                    return 1;
                }
                tok = strtok(NULL, ",");
            }
        } else {
            fprintf(stderr, "omnivault dd: unrecognized operand '%s'\n", argv[i]);
            return 1;
        }
    }

    if (ifile) {
        in_fd = open(ifile, O_RDONLY);
        if (in_fd < 0) {
            fprintf(stderr, "omnivault dd: failed to open '%s': %s\n", ifile, strerror(errno));
            return 1;
        }
    }
    if (ofile) {
        int oflags = O_WRONLY | O_CREAT;
        if (!conv_notrunc && seek_blocks == 0UL) {
            oflags |= O_TRUNC;
        }
        out_fd = open(ofile, oflags, 0644);
        if (out_fd < 0) {
            if (in_fd != STDIN_FILENO) close(in_fd);
            fprintf(stderr, "omnivault dd: failed to open '%s': %s\n", ofile, strerror(errno));
            return 1;
        }
    }

    in_buf = (unsigned char *)malloc((size_t)ibs);
    out_buf = (!has_bs) ? (unsigned char *)malloc((size_t)obs) : NULL;
    if (!in_buf || (!has_bs && !out_buf)) {
        fprintf(stderr, "omnivault dd: memory exhausted\n");
        free(in_buf);
        free(out_buf);
        if (in_fd != STDIN_FILENO) close(in_fd);
        if (out_fd != STDOUT_FILENO) close(out_fd);
        return 1;
    }

    t_start = dd_now_sec();

    /* Handle skip= */
    if (skip_blocks > 0UL) {
        off_t target = (off_t)skip_blocks * (off_t)ibs;
        if (lseek(in_fd, target, SEEK_CUR) < 0) {
            unsigned long skipped = 0UL;
            while (skipped < skip_blocks) {
                ssize_t nr = read(in_fd, in_buf, (size_t)ibs);
                if (nr <= 0) break;
                skipped++;
            }
        }
    }

    /* Handle seek= */
    if (seek_blocks > 0UL) {
        off_t target = (off_t)seek_blocks * (off_t)obs;
        if (lseek(out_fd, target, SEEK_CUR) < 0) {
            unsigned char *zbuf = (unsigned char *)calloc(1, (size_t)obs);
            unsigned long s = 0UL;
            if (zbuf) {
                while (s < seek_blocks) {
                    if (write_all_fd(out_fd, zbuf, (size_t)obs) != 0) break;
                    s++;
                }
                free(zbuf);
            }
        }
    }

    /* Main transfer loop */
    while (!has_count || blocks_read < count_limit) {
        ssize_t nread = read(in_fd, in_buf, (size_t)ibs);
        size_t got;

        if (nread == 0) {
            break;
        }
        if (nread < 0) {
            if (errno == EINTR) continue;
            fprintf(stderr, "omnivault dd: error reading '%s': %s\n",
                    ifile ? ifile : "standard input", strerror(errno));
            rc = 1;
            if (!conv_noerror) break;
            if (conv_sync) {
                memset(in_buf, 0, (size_t)ibs);
                nread = (ssize_t)ibs;
            } else {
                blocks_read++;
                continue;
            }
        }

        blocks_read++;
        got = (size_t)nread;
        if (got == (size_t)ibs) {
            full_in++;
        } else {
            part_in++;
            if (conv_sync) {
                memset(in_buf + got, 0, (size_t)ibs - got);
                got = (size_t)ibs;
            }
        }

        if (has_bs) {
            if (write_all_fd(out_fd, in_buf, got) != 0) {
                fprintf(stderr, "omnivault dd: error writing '%s': %s\n",
                        ofile ? ofile : "standard output", strerror(errno));
                rc = 1;
                break;
            }
            if (got == (size_t)obs) full_out++;
            else part_out++;
            total_bytes += (unsigned long)got;
        } else {
            size_t off = 0;
            while (off < got) {
                size_t room = (size_t)obs - out_fill;
                size_t take = (got - off < room) ? (got - off) : room;
                memcpy(out_buf + out_fill, in_buf + off, take);
                out_fill += take;
                off += take;
                if (out_fill == (size_t)obs) {
                    if (write_all_fd(out_fd, out_buf, out_fill) != 0) {
                        fprintf(stderr, "omnivault dd: error writing '%s': %s\n",
                                ofile ? ofile : "standard output", strerror(errno));
                        rc = 1;
                        break;
                    }
                    full_out++;
                    total_bytes += (unsigned long)out_fill;
                    out_fill = 0;
                }
            }
            if (rc != 0) break;
        }
    }

    if (rc == 0 && !has_bs && out_fill > 0) {
        if (write_all_fd(out_fd, out_buf, out_fill) != 0) {
            fprintf(stderr, "omnivault dd: error writing '%s': %s\n",
                    ofile ? ofile : "standard output", strerror(errno));
            rc = 1;
        } else {
            part_out++;
            total_bytes += (unsigned long)out_fill;
        }
    }

    if (conv_fsync && out_fd != STDOUT_FILENO) {
        (void)fsync(out_fd);
    }

    t_elapsed = dd_now_sec() - t_start;
    if (t_elapsed <= 0.000001) t_elapsed = 0.000001;

    if (!status_none) {
        fprintf(stderr, "%lu+%lu records in\n%lu+%lu records out\n",
                full_in, part_in, full_out, part_out);
        if (!status_noxfer) {
            double rate = (double)total_bytes / t_elapsed;
            if (rate >= 1000000.0) {
                fprintf(stderr, "%lu bytes copied, %.6f s, %.1f MB/s\n",
                        total_bytes, t_elapsed, rate / 1000000.0);
            } else if (rate >= 1000.0) {
                fprintf(stderr, "%lu bytes copied, %.6f s, %.1f kB/s\n",
                        total_bytes, t_elapsed, rate / 1000.0);
            } else {
                fprintf(stderr, "%lu bytes copied, %.6f s, %.1f B/s\n",
                        total_bytes, t_elapsed, rate);
            }
        }
    }

    free(in_buf);
    free(out_buf);
    if (in_fd != STDIN_FILENO) close(in_fd);
    if (out_fd != STDOUT_FILENO) close(out_fd);
    return rc;
}

/* ========================================================================= */
/* ls: -l, -a, -A, -h, -1, -r, -t, -S, -F, -d, -i, multi-path                */
/* ========================================================================= */

typedef struct {
    char       *name;
    char       *full_path;
    struct stat st;
    int         has_stat;
} ls_entry_t;

typedef struct {
    int opt_l;
    int opt_a;
    int opt_A;
    int opt_h;
    int opt_1;
    int opt_r;
    int opt_t;
    int opt_S;
    int opt_F;
    int opt_d;
    int opt_i;
} ls_opts_t;

static ls_opts_t g_ls_sort_opts;

static int ls_cmp_entry(const void *a, const void *b) {
    const ls_entry_t *ea = (const ls_entry_t *)a;
    const ls_entry_t *eb = (const ls_entry_t *)b;
    int cmp = 0;

    if (g_ls_sort_opts.opt_t && ea->has_stat && eb->has_stat) {
        if (ea->st.st_mtime != eb->st.st_mtime) {
            cmp = (ea->st.st_mtime < eb->st.st_mtime) ? 1 : -1;
        }
    } else if (g_ls_sort_opts.opt_S && ea->has_stat && eb->has_stat) {
        if (ea->st.st_size != eb->st.st_size) {
            cmp = (ea->st.st_size < eb->st.st_size) ? 1 : -1;
        }
    }

    if (cmp == 0) {
        cmp = strcmp(ea->name, eb->name);
    }

    return g_ls_sort_opts.opt_r ? -cmp : cmp;
}

static void ls_format_mode(mode_t m, char out[11]) {
    if (S_ISDIR(m))       out[0] = 'd';
    else if (S_ISLNK(m))  out[0] = 'l';
    else if (S_ISCHR(m))  out[0] = 'c';
    else if (S_ISBLK(m))  out[0] = 'b';
    else if (S_ISFIFO(m)) out[0] = 'p';
    else if (S_ISSOCK(m)) out[0] = 's';
    else                  out[0] = '-';

    out[1] = (m & S_IRUSR) ? 'r' : '-';
    out[2] = (m & S_IWUSR) ? 'w' : '-';
    out[3] = (m & S_ISUID) ? ((m & S_IXUSR) ? 's' : 'S') : ((m & S_IXUSR) ? 'x' : '-');
    out[4] = (m & S_IRGRP) ? 'r' : '-';
    out[5] = (m & S_IWGRP) ? 'w' : '-';
    out[6] = (m & S_ISGID) ? ((m & S_IXGRP) ? 's' : 'S') : ((m & S_IXGRP) ? 'x' : '-');
    out[7] = (m & S_IROTH) ? 'r' : '-';
    out[8] = (m & S_IWOTH) ? 'w' : '-';
    out[9] = (m & S_ISVTX) ? ((m & S_IXOTH) ? 't' : 'T') : ((m & S_IXOTH) ? 'x' : '-');
    out[10] = '\0';
}

static void ls_format_size(off_t sz, int human, char *buf, size_t bufsz) {
    if (!human) {
        snprintf(buf, bufsz, "%8lu", (unsigned long)sz);
        return;
    }
    if (sz < 1024) {
        snprintf(buf, bufsz, "%4lu", (unsigned long)sz);
    } else {
        static const char units[] = "KMGTPE";
        double val = (double)sz;
        int u = -1;
        while (val >= 1024.0 && u < 5) {
            val /= 1024.0;
            u++;
        }
        if (val < 10.0) {
            snprintf(buf, bufsz, "%3.1f%c", val, units[u]);
        } else {
            snprintf(buf, bufsz, "%3.0f%c", val, units[u]);
        }
    }
}

static char ls_classify_char(const ls_entry_t *e) {
    mode_t m;
    if (!e->has_stat) return '\0';
    m = e->st.st_mode;
    if (S_ISDIR(m))  return '/';
    if (S_ISLNK(m))  return '@';
    if (S_ISFIFO(m)) return '|';
    if (S_ISSOCK(m)) return '=';
    if (S_ISREG(m) && (m & (S_IXUSR | S_IXGRP | S_IXOTH))) return '*';
    return '\0';
}

static void ls_print_entry(const ls_entry_t *e, const ls_opts_t *opts, int is_last) {
    char ind = opts->opt_F ? ls_classify_char(e) : '\0';

    if (opts->opt_l && e->has_stat) {
        char mode_str[11];
        char size_str[32];
        char time_str[32];
        struct passwd *pw = getpwuid(e->st.st_uid);
        struct group *gr = getgrgid(e->st.st_gid);
        struct tm *tm_p = localtime(&e->st.st_mtime);
        char user_buf[32];
        char grp_buf[32];

        ls_format_mode(e->st.st_mode, mode_str);
        ls_format_size(e->st.st_size, opts->opt_h, size_str, sizeof(size_str));

        if (pw && pw->pw_name) {
            strncpy(user_buf, pw->pw_name, sizeof(user_buf) - 1);
            user_buf[sizeof(user_buf) - 1] = '\0';
        } else {
            snprintf(user_buf, sizeof(user_buf), "%u", (unsigned int)e->st.st_uid);
        }
        if (gr && gr->gr_name) {
            strncpy(grp_buf, gr->gr_name, sizeof(grp_buf) - 1);
            grp_buf[sizeof(grp_buf) - 1] = '\0';
        } else {
            snprintf(grp_buf, sizeof(grp_buf), "%u", (unsigned int)e->st.st_gid);
        }

        if (tm_p) {
            strftime(time_str, sizeof(time_str), "%b %e %H:%M", tm_p);
        } else {
            strncpy(time_str, "Jan  1 00:00", sizeof(time_str) - 1);
            time_str[sizeof(time_str) - 1] = '\0';
        }

        if (opts->opt_i) {
            printf("%8lu ", (unsigned long)e->st.st_ino);
        }
        printf("%s %3lu %-8s %-8s %s %s %s",
               mode_str,
               (unsigned long)e->st.st_nlink,
               user_buf,
               grp_buf,
               size_str,
               time_str,
               e->name);

        if (S_ISLNK(e->st.st_mode)) {
            char link_target[PATH_MAX];
            ssize_t rlen = readlink(e->full_path, link_target, sizeof(link_target) - 1);
            if (rlen >= 0) {
                link_target[rlen] = '\0';
                printf(" -> %s", link_target);
            }
        } else if (ind) {
            putchar(ind);
        }
        putchar('\n');
        return;
    }

    if (opts->opt_i && e->has_stat) {
        printf("%lu ", (unsigned long)e->st.st_ino);
    }
    fputs(e->name, stdout);
    if (ind) putchar(ind);

    if (opts->opt_1 || !isatty(STDOUT_FILENO)) {
        putchar('\n');
    } else if (!is_last) {
        fputs("  ", stdout);
    } else {
        putchar('\n');
    }
}

static void ls_free_entries(ls_entry_t *arr, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        free(arr[i].name);
        free(arr[i].full_path);
    }
    free(arr);
}

static int ls_list_dir(const char *path, const ls_opts_t *opts, int show_header) {
    DIR *dir;
    struct dirent *de;
    ls_entry_t *entries = NULL;
    size_t count = 0;
    size_t cap = 0;
    size_t i;
    unsigned long total_blocks = 0UL;
    int need_stat = (opts->opt_l || opts->opt_t || opts->opt_S || opts->opt_F || opts->opt_i);

    dir = opendir(path);
    if (!dir) {
        fprintf(stderr, "omnivault ls: cannot open directory '%s': %s\n", path, strerror(errno));
        return 1;
    }

    if (show_header) {
        printf("%s:\n", path);
    }

    while ((de = readdir(dir)) != NULL) {
        size_t plen, nlen;
        char *fp;
        ls_entry_t *ent;

        if (de->d_name[0] == '.') {
            if (!opts->opt_a && !opts->opt_A) continue;
            if (opts->opt_A && !opts->opt_a) {
                if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            }
        }

        if (count == cap) {
            size_t new_cap = (cap == 0) ? 64U : (cap * 2U);
            ls_entry_t *tmp = (ls_entry_t *)realloc(entries, new_cap * sizeof(ls_entry_t));
            if (!tmp) {
                closedir(dir);
                ls_free_entries(entries, count);
                return 1;
            }
            entries = tmp;
            cap = new_cap;
        }

        ent = &entries[count];
        memset(ent, 0, sizeof(*ent));
        nlen = strlen(de->d_name);
        ent->name = (char *)malloc(nlen + 1U);
        if (!ent->name) {
            closedir(dir);
            ls_free_entries(entries, count);
            return 1;
        }
        memcpy(ent->name, de->d_name, nlen + 1U);

        plen = strlen(path);
        fp = (char *)malloc(plen + nlen + 2U);
        if (!fp) {
            free(ent->name);
            closedir(dir);
            ls_free_entries(entries, count);
            return 1;
        }
        if (plen > 0 && path[plen - 1] == '/') {
            sprintf(fp, "%s%s", path, de->d_name);
        } else {
            sprintf(fp, "%s/%s", path, de->d_name);
        }
        ent->full_path = fp;

        if (need_stat && lstat(fp, &ent->st) == 0) {
            ent->has_stat = 1;
            total_blocks += (unsigned long)ent->st.st_blocks;
        }
        count++;
    }
    closedir(dir);

    if (count > 1) {
        g_ls_sort_opts = *opts;
        qsort(entries, count, sizeof(ls_entry_t), ls_cmp_entry);
    }

    if (opts->opt_l) {
        printf("total %lu\n", total_blocks / 2UL);
    }

    for (i = 0; i < count; i++) {
        ls_print_entry(&entries[i], opts, (i + 1U == count));
    }

    ls_free_entries(entries, count);
    return 0;
}

static int applet_ls(int argc, char **argv) {
    ls_opts_t opts;
    const char **paths = NULL;
    int n_paths = 0;
    int i;
    int end_opts = 0;
    int status = 0;
    int printed_any = 0;

    memset(&opts, 0, sizeof(opts));
    paths = (const char **)malloc((size_t)(argc + 2) * sizeof(const char *));
    if (!paths) return 1;

    for (i = 1; i < argc; i++) {
        if (!end_opts && strcmp(argv[i], "--") == 0) {
            end_opts = 1;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "--help") == 0) {
            printf("Usage: ls [-laAh1rtSFdi] [FILE]...\n");
            free(paths);
            return 0;
        }
        if (!end_opts && argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p = argv[i] + 1;
            while (*p) {
                if (*p == 'l') opts.opt_l = 1;
                else if (*p == 'a') opts.opt_a = 1;
                else if (*p == 'A') opts.opt_A = 1;
                else if (*p == 'h') opts.opt_h = 1;
                else if (*p == '1') { opts.opt_1 = 1; opts.opt_l = 0; }
                else if (*p == 'r') opts.opt_r = 1;
                else if (*p == 't') opts.opt_t = 1;
                else if (*p == 'S') opts.opt_S = 1;
                else if (*p == 'F') opts.opt_F = 1;
                else if (*p == 'd') opts.opt_d = 1;
                else if (*p == 'i') opts.opt_i = 1;
                else {
                    fprintf(stderr, "omnivault ls: invalid option -- '%c'\n", *p);
                    free(paths);
                    return 1;
                }
                p++;
            }
        } else {
            paths[n_paths++] = argv[i];
        }
    }

    if (n_paths == 0) {
        paths[n_paths++] = ".";
    }

    for (i = 0; i < n_paths; i++) {
        struct stat st;
        if (lstat(paths[i], &st) != 0) {
            fprintf(stderr, "omnivault ls: cannot access '%s': %s\n", paths[i], strerror(errno));
            status = 1;
            continue;
        }
        if (!S_ISDIR(st.st_mode) || opts.opt_d) {
            ls_entry_t single;
            memset(&single, 0, sizeof(single));
            single.name = (char *)paths[i];
            single.full_path = (char *)paths[i];
            single.st = st;
            single.has_stat = 1;
            ls_print_entry(&single, &opts, 1);
            printed_any = 1;
        } else {
            if (printed_any) putchar('\n');
            if (ls_list_dir(paths[i], &opts, (n_paths > 1)) != 0) status = 1;
            printed_any = 1;
        }
    }

    free(paths);
    return status;
}

static int applet_sanitize(int argc, char **argv) {
    (void)argc; (void)argv;
    printf("[Antimatter] Initializing decontamination chamber & purging cross-target residue...\n");
    utility_antimatter_plunger(1);
    utility_antimatter_purge();
    printf("[Antimatter] Build environment sterilized and restored to pure baseline.\n");
    return 0;
}

int omni_matrix_main(int argc, char **argv) {
    const char *slash;
    const char *prog;

    if (argc < 1) return 1;

    slash = strrchr(argv[0], '/');
    prog = slash ? slash + 1 : argv[0];

    if (strcmp(prog, "cat") == 0)      return applet_cat(argc, argv);
    if (strcmp(prog, "cp") == 0)       return applet_cp(argc, argv);
    if (strcmp(prog, "mv") == 0)       return applet_mv(argc, argv);
    if (strcmp(prog, "mkdir") == 0)    return applet_mkdir(argc, argv);
    if (strcmp(prog, "rm") == 0)       return applet_rm(argc, argv);
    if (strcmp(prog, "touch") == 0)    return applet_touch(argc, argv);
    if (strcmp(prog, "ls") == 0)       return applet_ls(argc, argv);
    if (strcmp(prog, "dd") == 0)       return applet_dd(argc, argv);
    if (strcmp(prog, "sanitize") == 0) return applet_sanitize(argc, argv);

    if (argc > 1) {
        if (strcmp(argv[1], "cat") == 0)      return applet_cat(argc - 1, argv + 1);
        if (strcmp(argv[1], "cp") == 0)       return applet_cp(argc - 1, argv + 1);
        if (strcmp(argv[1], "mv") == 0)       return applet_mv(argc - 1, argv + 1);
        if (strcmp(argv[1], "mkdir") == 0)    return applet_mkdir(argc - 1, argv + 1);
        if (strcmp(argv[1], "rm") == 0)       return applet_rm(argc - 1, argv + 1);
        if (strcmp(argv[1], "touch") == 0)    return applet_touch(argc - 1, argv + 1);
        if (strcmp(argv[1], "ls") == 0)       return applet_ls(argc - 1, argv + 1);
        if (strcmp(argv[1], "dd") == 0)       return applet_dd(argc - 1, argv + 1);
        if (strcmp(argv[1], "sanitize") == 0) return applet_sanitize(argc - 1, argv + 1);
    }

    return applet_ls(argc, argv);
}
