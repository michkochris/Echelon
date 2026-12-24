/******************************************************************************
 * Filename:    omni_cli.c
 * Author:      <michkochris@gmail.com>
 * Date:        2025-01-04
 * Description: Command-line engine implementing stack option parsing, binary
 *              search dispatch over .rodata registry, zero-heap chain slicer,
 *              and compiled-in completion candidate generator (Pure C89).
 * LICENSE:     GPLv3
 ******************************************************************************/

#include "omni_cli.h"
#include "omni_bridge.h"
#include "utility_tri_pkg.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <limits.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* =========================================================================
 * 1. Stack-Allocated Re-entrant Option Parser (Zero Globals)
 * ========================================================================= */

void omni_getopt_init(omni_getopt_t *g) {
    g->optind = 1;
    g->optpos = 0;
    g->optopt = 0;
    g->optarg = NULL;
}

int omni_getopt_next(omni_getopt_t *g, int argc, char **argv, const char *optstring) {
    const char *arg;
    const char *spec;
    int c;

    g->optarg = NULL;

    if (g->optind >= argc || argv[g->optind] == NULL) {
        return -1;
    }

    if (g->optpos == 0) {
        arg = argv[g->optind];
        if (arg[0] != '-' || arg[1] == '\0') {
            return -1; /* Positional argument */
        }
        if (arg[1] == '-' && arg[2] == '\0') {
            g->optind++;
            return -1; /* Explicit "--" end-of-options */
        }
        g->optpos = 1;
    }

    c = (unsigned char)argv[g->optind][g->optpos++];
    spec = strchr(optstring, c);

    if (spec == NULL || c == ':') {
        g->optopt = c;
        if (argv[g->optind][g->optpos] == '\0') {
            g->optind++;
            g->optpos = 0;
        }
        return '?';
    }

    if (spec[1] == ':') {
        if (argv[g->optind][g->optpos] != '\0') {
            /* Attached argument: e.g. -C/tmp */
            g->optarg = &argv[g->optind][g->optpos];
            g->optind++;
            g->optpos = 0;
        } else if (g->optind + 1 < argc) {
            /* Separate argument: e.g. -C /tmp */
            g->optarg = argv[g->optind + 1];
            g->optind += 2;
            g->optpos = 0;
        } else {
            g->optopt = c;
            g->optind++;
            g->optpos = 0;
            return ':'; /* Missing required argument */
        }
    } else {
        if (argv[g->optind][g->optpos] == '\0') {
            g->optind++;
            g->optpos = 0;
        }
    }

    return c;
}

/* =========================================================================
 * 2. Binary Search Over Sorted .rodata Applet Registry
 * ========================================================================= */

const omni_applet_t *omni_find_applet(const char *name) {
    size_t lo;
    size_t hi;
    size_t mid;
    int cmp;

    if (name == NULL || omni_applet_count == 0) {
        return NULL;
    }

    lo = 0;
    hi = omni_applet_count;

    while (lo < hi) {
        mid = lo + (hi - lo) / 2;
        cmp = strcmp(name, omni_applets[mid].name);
        if (cmp == 0) {
            return &omni_applets[mid];
        }
        if (cmp < 0) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }

    return NULL;
}

/* =========================================================================
 * 3. Zero-Heap Chain Slicer & Pre-Flight Validator
 * ========================================================================= */

static omni_chain_op_t parse_delim(const char *tok) {
    if (tok == NULL) {
        return OMNI_OP_END;
    }
    if (strcmp(tok, "::") == 0) {
        return OMNI_OP_SEQ;
    }
    if (strcmp(tok, "++") == 0) {
        return OMNI_OP_AND;
    }
    return OMNI_OP_END;
}

int omni_parse_chain(int argc, char **argv, omni_chain_t *out, int validate_all) {
    int i;
    int slice_start;
    omni_chain_op_t op;
    omni_cmd_t *cmd;

    out->count = 0;
    slice_start = 1;

    for (i = 1; i <= argc; i++) {
        op = (i < argc) ? parse_delim(argv[i]) : OMNI_OP_END;

        if (i == argc || op != OMNI_OP_END) {
            if (i == slice_start) {
                if (validate_all) {
                    fprintf(stderr, "omnivault: empty command slice in chain\n");
                    return -1;
                }
                slice_start = i + 1;
                continue;
            }

            if (out->count >= OMNI_MAX_CHAIN) {
                fprintf(stderr, "omnivault: chain exceeds maximum limit of %d commands\n", OMNI_MAX_CHAIN);
                return -1;
            }

            cmd = &out->cmds[out->count++];
            cmd->start = slice_start;
            cmd->argc = i - slice_start;
            cmd->next_op = op;
            cmd->app = omni_find_applet(argv[slice_start]);

            if (validate_all && cmd->app == NULL) {
                fprintf(stderr, "omnivault: unknown applet '%s'\n", argv[slice_start]);
                return -1;
            }

            slice_start = i + 1;
        }
    }

    return (out->count > 0 || !validate_all) ? 0 : -1;
}

/* =========================================================================
 * 4. Sequential Chain Executor
 * ========================================================================= */

int omni_exec_chain(char **argv, const omni_chain_t *chain) {
    int i;
    int status;
    int end_idx;
    char *saved;
    const omni_cmd_t *cmd;

    status = 0;

    for (i = 0; i < chain->count; i++) {
        cmd = &chain->cmds[i];
        end_idx = cmd->start + cmd->argc;

        saved = argv[end_idx];
        argv[end_idx] = NULL;

        if (cmd->app && cmd->app->main_fn) {
            status = cmd->app->main_fn(cmd->argc, &argv[cmd->start]);
        } else {
            fprintf(stderr, "omnivault: applet main function missing for slice %d\n", i);
            status = 127;
        }

        fflush(stdout);
        fflush(stderr);
        argv[end_idx] = saved;

        if (cmd->next_op == OMNI_OP_AND && status != 0) {
            break;
        }
    }

    return status;
}

/* =========================================================================
 * 5. Compiled-In Binary Autocomplete
 * ========================================================================= */

static int has_prefix(const char *str, const char *prefix) {
    size_t len;
    if (str == NULL || prefix == NULL) {
        return 0;
    }
    len = strlen(prefix);
    return strncmp(str, prefix, len) == 0;
}

static int emit_kind_hint(omni_arg_kind_t kind, const char *cur) {
    size_t i;

    if (kind == OMNI_ARG_PATH) {
        return 2;
    }
    if (kind == OMNI_ARG_DIR) {
        return 3;
    }
    if (kind == OMNI_ARG_APPLET) {
        for (i = 0; i < omni_applet_count; i++) {
            if (has_prefix(omni_applets[i].name, cur)) {
                puts(omni_applets[i].name);
            }
        }
        return 0;
    }
    return 0;
}

static int is_flag_already_used(const char *flag, int slice_start, int cword, char **tok_argv) {
    int k;
    for (k = slice_start + 1; k < cword; k++) {
        if (tok_argv[k] && strcmp(tok_argv[k], flag) == 0) {
            return 1;
        }
    }
    return 0;
}

static const char *omni_base_name(const char *path) {
    const char *slash;
    if (!path) return "";
    slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static int omni_is_tri_pkg_tool(const char *name) {
    const char *b = omni_base_name(name);
    return (
        strcmp(b, "arch-utils") == 0 ||
        strcmp(b, "deb-pkg") == 0 ||
        strcmp(b, "rpm-pkg") == 0 ||
        strcmp(b, "arch-pkg") == 0 ||
        strcmp(b, "runepkg") == 0 ||
        strcmp(b, "runas") == 0 ||
        strcmp(b, "util_dvf") == 0 ||
        strcmp(b, "dvf") == 0 ||
        strcmp(b, "pacfiend") == 0 ||
        strcmp(b, "crackpkg") == 0
    );
}

static const char *const g_omni_pkg_tools[] = {
    "arch-pkg", "arch-utils", "crackpkg", "deb-pkg",
    "dvf", "pacfiend", "rpm-pkg", "runepkg", "util_dvf",
    NULL
};

int omni_complete(int argc, char **argv) {
    int cword;
    int i;
    int slice_start;
    int tok_argc;
    char **tok_argv;
    const char *cur;
    const char *prev;
    const omni_applet_t *app;
    unsigned short j;
    int matched_opts = 0;

    if (argc < 3) {
        return 0;
    }

    cword = atoi(argv[2]);
    if (cword < 1) {
        cword = 1;
    }

    tok_argc = argc - 2;
    tok_argv = &argv[2];

    slice_start = 1;
    for (i = 1; i < cword && i < tok_argc; i++) {
        if (parse_delim(tok_argv[i]) != OMNI_OP_END) {
            slice_start = i + 1;
        }
    }

    cur = (cword < tok_argc) ? tok_argv[cword] : "";

    /* Position 0 of the active slice -> complete applet & package tool names */
    if (cword == slice_start) {
        int k;
        for (k = 0; g_omni_pkg_tools[k] != NULL; k++) {
            if (has_prefix(g_omni_pkg_tools[k], cur)) {
                puts(g_omni_pkg_tools[k]);
            }
        }
        return emit_kind_hint(OMNI_ARG_APPLET, cur);
    }

    /* Delegate Layer 0/2 package manager slices directly to Layer 0 engine */
    if (slice_start < tok_argc && omni_is_tri_pkg_tool(tok_argv[slice_start])) {
        char slice_line[4096];
        size_t pos = 0;
        int k;
        slice_line[0] = '\0';
        for (k = slice_start; k <= cword && k < tok_argc; k++) {
            const char *w = tok_argv[k] ? tok_argv[k] : "";
            size_t wl = strlen(w);
            if (pos > 0 && pos + 1U < sizeof(slice_line)) {
                slice_line[pos++] = ' ';
            }
            if (pos + wl + 1U < sizeof(slice_line)) {
                memcpy(slice_line + pos, w, wl);
                pos += wl;
            }
        }
        if (cword >= tok_argc && pos + 1U < sizeof(slice_line)) {
            slice_line[pos++] = ' ';
        }
        slice_line[pos] = '\0';
        (void)utility_tri_pkg_complete_line(
            NULL,
            UTILITY_DISTRO_DEBIAN,
            UTILITY_COMPLETE_MODE_AUTO,
            slice_line,
            pos,
            99U,
            stdout
        );
        return 0;
    }

    app = omni_find_applet(tok_argv[slice_start]);
    if (app == NULL) {
        return 0;
    }

    /* Check if the previous token is a flag expecting a specific arg kind */
    if (cword - 1 > slice_start && (cword - 1) < tok_argc) {
        prev = tok_argv[cword - 1];
        for (j = 0; j < app->opt_count; j++) {
            if (strcmp(prev, app->opts[j].flag) == 0 &&
                app->opts[j].takes_arg != OMNI_ARG_NONE) {
                return emit_kind_hint(app->opts[j].takes_arg, cur);
            }
        }
    }

    /* 1. Dashed option matching (-v, --decompress, etc.) */
    if (cur[0] == '-') {
        for (j = 0; j < app->opt_count; j++) {
            if (has_prefix(app->opts[j].flag, cur) &&
                !is_flag_already_used(app->opts[j].flag, slice_start, cword, tok_argv)) {
                puts(app->opts[j].flag);
                matched_opts++;
            }
        }
        return 0;
    }

    /* 2. Non-dashed option matching (ar x, tar x, service start) */
    if (app->opts != NULL && app->opt_count > 0) {
        for (j = 0; j < app->opt_count; j++) {
            if (app->opts[j].flag[0] != '-' && has_prefix(app->opts[j].flag, cur) &&
                !is_flag_already_used(app->opts[j].flag, slice_start, cword, tok_argv)) {
                puts(app->opts[j].flag);
                matched_opts++;
            }
        }
        if (matched_opts > 0) {
            return 0;
        }
    }

    /* 3. sub_div_smart: When cur is empty ("") and applet has options defined,
     * suggest available options first to prevent flooding 200 random files */
    if (cur[0] == '\0' && app->opts != NULL && app->opt_count > 0 && cword == slice_start + 1) {
        for (j = 0; j < app->opt_count; j++) {
            if (!is_flag_already_used(app->opts[j].flag, slice_start, cword, tok_argv)) {
                puts(app->opts[j].flag);
                matched_opts++;
            }
        }
        if (matched_opts > 0) {
            return 0;
        }
    }

    /* 4. sub_div_stop: If pos_kind is OMNI_ARG_NONE (e.g. halt, reboot, kill),
     * return 0 immediately so bash/omniash does NOT flood with file completion! */
    if (app->pos_kind == OMNI_ARG_NONE) {
        return 0;
    }

    /* Fallback to positional argument kind (OMNI_ARG_PATH, OMNI_ARG_DIR, etc.) */
    return emit_kind_hint(app->pos_kind, cur);
}

int omni_cli_query_bins(const char *prefix, omni_complete_cb cb, void *ctx) {
    const char *path_env;
    char path_copy[4096];
    char *dir_tok;
    size_t plen;
    int count = 0;

    if (!prefix || !cb) return -1;
    path_env = getenv("PATH");
    if (!path_env || path_env[0] == '\0') return 0;

    plen = strlen(prefix);
    strncpy(path_copy, path_env, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';

    dir_tok = strtok(path_copy, ":");
    while (dir_tok != NULL) {
        DIR *d = opendir(dir_tok);
        if (d != NULL) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                char full[PATH_MAX];
                if (ent->d_name[0] == '.') continue;
                if (plen > 0 && strncmp(ent->d_name, prefix, plen) != 0) continue;

                snprintf(full, sizeof(full), "%s/%s", dir_tok, ent->d_name);
                if (access(full, X_OK) == 0) {
                    count++;
                    if (cb(ent->d_name, OMNI_CAND_BIN, ctx) != 0) {
                        closedir(d);
                        return count;
                    }
                }
            }
            closedir(d);
        }
        dir_tok = strtok(NULL, ":");
    }
    return count;
}

static int omni_cli_query_paths(const char *cur, omni_complete_cb cb, void *ctx) {
    const char *prefix;
    const char *last_slash;
    char disp_dir[PATH_MAX];
    char search_dir[PATH_MAX];
    const char *match_prefix;
    const char *home_env;
    DIR *d;
    int count = 0;

    if (!cur || !cb) return -1;
    prefix = cur;

    if (strcmp(prefix, "~") == 0) {
        (void)cb("~/", OMNI_CAND_PATH, ctx);
        return 1;
    }

    last_slash = strrchr(prefix, '/');
    if (last_slash) {
        size_t dirlen = (size_t)(last_slash - prefix) + 1U;
        if (dirlen >= sizeof(disp_dir)) dirlen = sizeof(disp_dir) - 1U;
        memcpy(disp_dir, prefix, dirlen);
        disp_dir[dirlen] = '\0';
        match_prefix = last_slash + 1;
    } else {
        disp_dir[0] = '\0';
        match_prefix = prefix;
    }

    if (disp_dir[0] == '~' && disp_dir[1] == '/') {
        home_env = getenv("HOME");
        if (!home_env || home_env[0] == '\0') return 0;
        snprintf(search_dir, sizeof(search_dir), "%s/%s", home_env, disp_dir + 2);
    } else if (disp_dir[0] == '\0') {
        strcpy(search_dir, ".");
    } else {
        snprintf(search_dir, sizeof(search_dir), "%s", disp_dir);
    }

    d = opendir(search_dir);
    if (!d) return 0;

    {
        struct dirent *ent;
        size_t mlen = strlen(match_prefix);
        while ((ent = readdir(d)) != NULL) {
            char full[PATH_MAX];
            char cand[PATH_MAX];
            struct stat st;
            int is_dir = 0;
            size_t sd_len;
            const char *sep;

            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            if (ent->d_name[0] == '.' && match_prefix[0] != '.') continue;
            if (mlen > 0 && strncmp(ent->d_name, match_prefix, mlen) != 0) continue;

            sd_len = strlen(search_dir);
            sep = (sd_len > 0 && search_dir[sd_len - 1] == '/') ? "" : "/";
            snprintf(full, sizeof(full), "%s%s%s", search_dir, sep, ent->d_name);
            if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
                is_dir = 1;
            }

            snprintf(cand, sizeof(cand), "%s%s%s", disp_dir, ent->d_name, is_dir ? "/" : "");

            count++;
            if (cb(cand, OMNI_CAND_PATH, ctx) != 0) {
                break;
            }
        }
    }
    closedir(d);
    return count;
}

typedef struct {
    omni_complete_cb cb;
    void            *ctx;
} omni_tri_cb_adapter_t;

static int omni_tri_cb_bridge(const char *name, void *ctx) {
    omni_tri_cb_adapter_t *ad = (omni_tri_cb_adapter_t *)ctx;
    unsigned char kind = OMNI_CAND_APPLET;
    size_t nlen;
    if (!ad || !ad->cb || !name) return 1;
    nlen = strlen(name);
    if (nlen > 0U && name[nlen - 1U] == '/') {
        kind = OMNI_CAND_PATH;
    }
    return ad->cb(name, kind, ad->ctx);
}

/* In-process completion candidate generator for omniash TAB dropdown & --complete-line */
int omni_cli_query_line(const char *cmdline, omni_complete_cb cb, void *ctx) {
    char buf[4096];
    char *tokens[OMNI_MAX_CHAIN * 2];
    int tok_count = 0;
    int i;
    int slice_start;
    int ends_with_space = 0;
    size_t clen;
    const char *cur;
    const char *prev;
    const omni_applet_t *app;
    unsigned short j;
    int matched_opts = 0;

    if (!cmdline || !cb) {
        return 0;
    }

    clen = strlen(cmdline);
    if (clen >= sizeof(buf)) {
        clen = sizeof(buf) - 1U;
    }
    memcpy(buf, cmdline, clen);
    buf[clen] = '\0';

    if (clen > 0U && isspace((unsigned char)buf[clen - 1U])) {
        ends_with_space = 1;
    }

    {
        char *p = buf;
        while (*p != '\0' && tok_count < (int)(sizeof(tokens) / sizeof(tokens[0]))) {
            while (*p != '\0' && isspace((unsigned char)*p)) p++;
            if (*p == '\0') break;
            tokens[tok_count++] = p;
            while (*p != '\0' && !isspace((unsigned char)*p)) p++;
            if (*p != '\0') *p++ = '\0';
        }
    }

    if (tok_count == 0) {
        int k;
        for (k = 0; g_omni_pkg_tools[k] != NULL; k++) {
            if (cb(g_omni_pkg_tools[k], OMNI_CAND_APPLET, ctx) != 0) return 0;
        }
        for (j = 0; j < omni_applet_count; j++) {
            if (cb(omni_applets[j].name, OMNI_CAND_APPLET, ctx) != 0) break;
        }
        return 0;
    }

    slice_start = 0;
    /* Strip leading "omnivault" / "omni" wrapper if present */
    {
        const char *b0 = omni_base_name(tokens[0]);
        if ((strcmp(b0, "omnivault") == 0 || strcmp(b0, "omni") == 0) &&
            (tok_count > 1 || ends_with_space)) {
            slice_start = 1;
        }
    }

    for (i = slice_start; i < tok_count; i++) {
        if (strcmp(tokens[i], "::") == 0 || strcmp(tokens[i], "++") == 0) {
            if (i + 1 < tok_count || ends_with_space) {
                slice_start = i + 1;
            }
        }
    }

    if (ends_with_space) {
        cur = "";
    } else if (tok_count > slice_start) {
        cur = tokens[tok_count - 1];
    } else {
        cur = "";
    }

    /* Completing the command/applet name at the start of the active slice */
    if ((ends_with_space && slice_start >= tok_count) ||
        (!ends_with_space && tok_count - 1 == slice_start)) {
        int k;
        if (cur[0] != '-') {
            for (k = 0; g_omni_pkg_tools[k] != NULL; k++) {
                if (has_prefix(g_omni_pkg_tools[k], cur)) {
                    if (cb(g_omni_pkg_tools[k], OMNI_CAND_APPLET, ctx) != 0) return 0;
                }
            }
            for (j = 0; j < omni_applet_count; j++) {
                if (has_prefix(omni_applets[j].name, cur)) {
                    if (cb(omni_applets[j].name, OMNI_CAND_APPLET, ctx) != 0) break;
                }
            }
            return 0;
        }
    }

    /* Route Layer 0/2 package manager slices directly into Layer 0 callback engine */
    if (slice_start < tok_count && omni_is_tri_pkg_tool(tokens[slice_start])) {
        char slice_line[4096];
        size_t spos = 0;
        omni_tri_cb_adapter_t ad;
        for (i = slice_start; i < tok_count; i++) {
            size_t tl = strlen(tokens[i]);
            if (spos > 0U && spos + 1U < sizeof(slice_line)) {
                slice_line[spos++] = ' ';
            }
            if (spos + tl + 1U < sizeof(slice_line)) {
                memcpy(slice_line + spos, tokens[i], tl);
                spos += tl;
            }
        }
        if (ends_with_space && spos + 1U < sizeof(slice_line)) {
            slice_line[spos++] = ' ';
        }
        slice_line[spos] = '\0';
        ad.cb = cb;
        ad.ctx = ctx;
        (void)utility_tri_pkg_complete_line_cb(
            NULL,
            UTILITY_DISTRO_DEBIAN,
            UTILITY_COMPLETE_MODE_AUTO,
            slice_line,
            spos,
            99U,
            omni_tri_cb_bridge,
            &ad
        );
        return 0;
    }

    app = (slice_start < tok_count) ? omni_find_applet(tokens[slice_start]) : NULL;
    if (app == NULL) {
        return omni_cli_query_paths(cur, cb, ctx);
    }

    {
        int prev_idx = ends_with_space ? (tok_count - 1) : (tok_count - 2);
        if (prev_idx > slice_start && prev_idx < tok_count) {
            prev = tokens[prev_idx];
            for (j = 0; j < app->opt_count; j++) {
                if (strcmp(prev, app->opts[j].flag) == 0 && app->opts[j].takes_arg != OMNI_ARG_NONE) {
                    return omni_cli_query_paths(cur, cb, ctx);
                }
            }
        }
    }

    if (cur[0] == '-') {
        int limit = ends_with_space ? tok_count : (tok_count - 1);
        for (j = 0; j < app->opt_count; j++) {
            if (has_prefix(app->opts[j].flag, cur) &&
                !is_flag_already_used(app->opts[j].flag, slice_start, limit, tokens)) {
                if (cb(app->opts[j].flag, OMNI_CAND_APPLET, ctx) != 0) break;
                matched_opts++;
            }
        }
        return 0;
    }

    if (app->opts != NULL && app->opt_count > 0) {
        int limit = ends_with_space ? tok_count : (tok_count - 1);
        for (j = 0; j < app->opt_count; j++) {
            if (app->opts[j].flag[0] != '-' && has_prefix(app->opts[j].flag, cur) &&
                !is_flag_already_used(app->opts[j].flag, slice_start, limit, tokens)) {
                if (cb(app->opts[j].flag, OMNI_CAND_APPLET, ctx) != 0) break;
                matched_opts++;
            }
        }
        if (matched_opts > 0) {
            return 0;
        }
    }

    if (cur[0] == '\0' && app->opts != NULL && app->opt_count > 0 &&
        ((ends_with_space && tok_count - 1 == slice_start) || (!ends_with_space && tok_count - 1 == slice_start))) {
        int limit = ends_with_space ? tok_count : (tok_count - 1);
        for (j = 0; j < app->opt_count; j++) {
            if (!is_flag_already_used(app->opts[j].flag, slice_start, limit, tokens)) {
                if (cb(app->opts[j].flag, OMNI_CAND_APPLET, ctx) != 0) break;
                matched_opts++;
            }
        }
        if (matched_opts > 0) {
            return 0;
        }
    }

    if (app->pos_kind == OMNI_ARG_NONE) {
        return 0;
    }

    return omni_cli_query_paths(cur, cb, ctx);
}

static int omni_line_file_cb(const char *candidate, unsigned char kind, void *ctx) {
    FILE *out = (FILE *)ctx;
    (void)kind;
    if (!out || !candidate) return 1;
    fprintf(out, "%s\n", candidate);
    return 0;
}

int omni_complete_line(const char *comp_line, size_t comp_point, FILE *out) {
    char sliced[4096];
    size_t len;
    if (!out) return 1;
    if (!comp_line) comp_line = "";
    len = strlen(comp_line);
    if (comp_point < len) len = comp_point;
    if (len >= sizeof(sliced)) len = sizeof(sliced) - 1U;
    memcpy(sliced, comp_line, len);
    sliced[len] = '\0';
    (void)omni_cli_query_line(sliced, omni_line_file_cb, out);
    return 0;
}

void omni_print_completion_script(const char *tool_name, FILE *out) {
    const char *t = (tool_name && tool_name[0] != '\0') ? tool_name : "omnivault";
    utility_tri_pkg_print_completion_script(t, out);
}
