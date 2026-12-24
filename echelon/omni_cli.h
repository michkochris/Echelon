/******************************************************************************
 * Filename:    omni_cli.h
 * Author:      <michkochris@gmail.com>
 * Date:        2025-01-04
 * Description: Command-line interface definitions, re-entrant option parser,
 *              interleaved command chain slicer, and compiled-in binary
 *              autocomplete engine (Pure C89).
 * LICENSE:     GPLv3
 ******************************************************************************/

#ifndef OMNI_CLI_H
#define OMNI_CLI_H

#include "utility_portable.h"
#include "omni_bridge.h"
#include <stddef.h>

#define OMNI_MAX_CHAIN 32

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OMNI_ARG_NONE = 0,
    OMNI_ARG_PATH,
    OMNI_ARG_DIR,
    OMNI_ARG_APPLET,
    OMNI_ARG_SERVICE
} omni_arg_kind_t;

typedef struct {
    const char *flag;          /* e.g. "-p", "-v", "--parents" */
    omni_arg_kind_t takes_arg; /* OMNI_ARG_NONE if boolean flag */
} omni_opt_t;

typedef struct {
    const char *name;
    int (*main_fn)(int argc, char **argv);
    const omni_opt_t *opts;
    unsigned short opt_count;
    omni_arg_kind_t pos_kind;
} omni_applet_t;

/* Re-entrant stack option parser (replaces libc getopt) */
typedef struct {
    int optind;
    int optpos;
    int optopt;
    const char *optarg;
} omni_getopt_t;

/* Chained command representation */
typedef enum {
    OMNI_OP_END = 0, /* Last command in chain */
    OMNI_OP_SEQ,     /* "::" -> always run next */
    OMNI_OP_AND      /* "++" -> run next only if status == 0 */
} omni_chain_op_t;

typedef struct {
    int start;                 /* Index into original argv */
    int argc;                  /* Token count for this slice */
    omni_chain_op_t next_op;   /* Delimiter following this slice */
    const omni_applet_t *app;  /* Resolved during pre-flight */
} omni_cmd_t;

typedef struct {
    omni_cmd_t cmds[OMNI_MAX_CHAIN];
    int count;
} omni_chain_t;

/* Applet registry (must be kept alphabetically sorted in .rodata) */
extern const omni_applet_t omni_applets[];
extern const size_t omni_applet_count;

/* API Functions */
void omni_getopt_init(omni_getopt_t *g);
int  omni_getopt_next(omni_getopt_t *g, int argc, char **argv, const char *optstring);

const omni_applet_t *omni_find_applet(const char *name);
int  omni_parse_chain(int argc, char **argv, omni_chain_t *out, int validate_all);
int  omni_exec_chain(char **argv, const omni_chain_t *chain);
int  omni_complete(int argc, char **argv);
int  omni_complete_line(const char *comp_line, size_t comp_point, FILE *out);
void omni_print_completion_script(const char *tool_name, FILE *out);
int  omni_cli_query_line(const char *cmdline, omni_complete_cb cb, void *ctx);
int  omni_cli_query_bins(const char *prefix, omni_complete_cb cb, void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* OMNI_CLI_H */
