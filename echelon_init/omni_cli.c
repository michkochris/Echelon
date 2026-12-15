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
#ifndef ECHELON_STANDALONE_INIT
#include "omni_completion.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

    /* Position 0 of the active slice -> complete applet name */
    if (cword == slice_start) {
        return emit_kind_hint(OMNI_ARG_APPLET, cur);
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

static int omni_cli_query_paths(const char *cur, omni_complete_cb cb, void *ctx) {
#ifndef ECHELON_STANDALONE_INIT
    return omni_completion_query_paths(cur, cb, ctx);
#else
    (void)cur; (void)cb; (void)ctx;
    return 0;
#endif
}

/* In-process completion candidate generator for omniash TAB dropdown */
int omni_cli_query_line(const char *cmdline, omni_complete_cb cb, void *ctx) {
    char buf[1024];
    char *tokens[OMNI_MAX_CHAIN * 2];
    int tok_count = 0;
    char *p;
    int i;
    int slice_start;
    const char *cur;
    const char *prev;
    const omni_applet_t *app;
    unsigned short j;
    int matched_opts = 0;

    if (!cmdline || !cb) {
        return 0;
    }

    strncpy(buf, cmdline, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    p = strtok(buf, " \t");
    while (p != NULL && tok_count < (int)(sizeof(tokens) / sizeof(tokens[0]))) {
        tokens[tok_count++] = p;
        p = strtok(NULL, " \t");
    }

    if (tok_count == 0) {
        for (j = 0; j < omni_applet_count; j++) {
            if (cb(omni_applets[j].name, OMNI_CAND_APPLET, ctx) != 0) break;
        }
        return 0;
    }

    slice_start = 0;
    for (i = 0; i < tok_count - 1; i++) {
        if (strcmp(tokens[i], "::") == 0 || strcmp(tokens[i], "++") == 0) {
            slice_start = i + 1;
        }
    }

    cur = (tok_count > 0) ? tokens[tok_count - 1] : "";
    if (cmdline[0] != '\0' && (cmdline[strlen(cmdline) - 1] == ' ' || cmdline[strlen(cmdline) - 1] == '\t')) {
        cur = "";
    }

    if (tok_count - 1 == slice_start && cur[0] != '-') {
        app = omni_find_applet(cur);
        if (!app) {
            for (j = 0; j < omni_applet_count; j++) {
                if (has_prefix(omni_applets[j].name, cur)) {
                    if (cb(omni_applets[j].name, OMNI_CAND_APPLET, ctx) != 0) break;
                }
            }
            return 0;
        }
    }

    app = omni_find_applet(tokens[slice_start]);
    if (app == NULL) {
        return omni_cli_query_paths(cur, cb, ctx);
    }

    if (tok_count - 2 >= slice_start) {
        prev = tokens[tok_count - 2];
        for (j = 0; j < app->opt_count; j++) {
            if (strcmp(prev, app->opts[j].flag) == 0 && app->opts[j].takes_arg != OMNI_ARG_NONE) {
                return omni_cli_query_paths(cur, cb, ctx);
            }
        }
    }

    if (cur[0] == '-') {
        for (j = 0; j < app->opt_count; j++) {
            if (has_prefix(app->opts[j].flag, cur) &&
                !is_flag_already_used(app->opts[j].flag, slice_start, tok_count, tokens)) {
                if (cb(app->opts[j].flag, OMNI_CAND_APPLET, ctx) != 0) break;
                matched_opts++;
            }
        }
        return 0;
    }

    if (app->opts != NULL && app->opt_count > 0) {
        for (j = 0; j < app->opt_count; j++) {
            if (app->opts[j].flag[0] != '-' && has_prefix(app->opts[j].flag, cur) &&
                !is_flag_already_used(app->opts[j].flag, slice_start, tok_count, tokens)) {
                if (cb(app->opts[j].flag, OMNI_CAND_APPLET, ctx) != 0) break;
                matched_opts++;
            }
        }
        if (matched_opts > 0) {
            return 0;
        }
    }

    if (cur[0] == '\0' && app->opts != NULL && app->opt_count > 0 && tok_count - 1 == slice_start) {
        for (j = 0; j < app->opt_count; j++) {
            if (!is_flag_already_used(app->opts[j].flag, slice_start, tok_count, tokens)) {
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
