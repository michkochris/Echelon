/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Internal FFI Bridge Header (C89 <-> C++20)
 *
 * - Filename:    omni_bridge.h
 * - Layer Tier:  Tier 2 (Internal ABI Bridge)
 * - Language:    ANSI C89 / C++20 Compatible
 * - Description: Declares flat extern "C" bindings connecting C89 dispatch,
 *                Echelon init, and the dual-pipeline binary autocomplete engine.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#ifndef OMNI_BRIDGE_H
#define OMNI_BRIDGE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Tier 1: C89 Core Entry Points */
int omni_solaris_main(int argc, char **argv); /* PID 1 Init */
int omni_orbit_main(int argc, char **argv);   /* Mount & FS */
int omni_vanguard_main(int argc, char **argv);/* Modules */
int omni_vector_main(int argc, char **argv);  /* Process control */
int omni_matrix_main(int argc, char **argv);  /* Coreutils */

/* Tier 2: C++20 Heavy Lifter FFI Entry Points */
int omni_nebula_main(int argc, char **argv);  /* Shell / Omniash */
int omni_pulsar_main(int argc, char **argv);  /* Tar / Archive */
int omni_quasar_main(int argc, char **argv);  /* SIMD Grep & Sed */
int omni_horizon_main(int argc, char **argv); /* Vi / Less */
int omni_ion_main(int argc, char **argv);     /* Network / Wget */
int omni_titan_main(int argc, char **argv);   /* Supervisor CLI */
int omni_titan_daemon(void);                  /* Supervisor Daemon (from Tier 1) */
int omni_tui_main(int argc, char **argv);     /* ANSI TUI & ASCII Art */

/* Dual-Pipeline Binary Autocomplete FFI (Zero-Ownership Callback Sink) */
#define OMNI_CAND_APPLET 1  /* Built-in Omnivault applet (.rodata, omni_index.cc) */
#define OMNI_CAND_BIN    2  /* External host $PATH binary (omni_completion.c)   */
#define OMNI_CAND_PATH   3  /* Filesystem path (omni_completion.c)              */

/* Return 0 to continue receiving candidates, non-zero to stop early */
typedef int (*omni_complete_cb)(const char *candidate, unsigned char kind, void *ctx);

/* Pipeline 1: C++20 .rodata built-in applets */
int omni_index_complete(const char *prefix, omni_complete_cb cb, void *ctx);

/* Pipeline 2: C89 external $PATH binaries & filesystem paths */
int omni_completion_query_bins(const char *prefix, omni_complete_cb cb, void *ctx);
int omni_completion_query_paths(const char *partial, omni_complete_cb cb, void *ctx);
void omni_completion_set_callback(omni_complete_cb cb, void *ctx, unsigned char kind);

#ifdef __cplusplus
}
#endif

#endif /* OMNI_BRIDGE_H */
