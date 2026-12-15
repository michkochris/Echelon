/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Single Master Header for libomnivault.so
 *
 * - Filename:    omnivault.h
 * - Layer Tier:  Tier 2 (FFI Master API)
 * - Language:    ANSI C89 / C99 (C-compatible header)
 * - Description: Exposes public OMNI_API symbols for embedded shared library consumers.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#ifndef OMNIVAULT_H
#define OMNIVAULT_H

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_MSC_VER)
  #if defined(OMNIVAULT_BUILD_SHARED)
    #define OMNI_API __declspec(dllexport)
  #else
    #define OMNI_API __declspec(dllimport)
  #endif
#else
  #if defined(OMNIVAULT_BUILD_SHARED)
    #define OMNI_API __attribute__((visibility("default")))
  #else
    #define OMNI_API
  #endif
#endif

/* Applet dispatch function signature */
typedef int (*omni_applet_fn)(int argc, char **argv);

/* Library initialization and status entry points */
OMNI_API int omni_library_init(void);
OMNI_API int omni_dispatch_call(const char *applet_name, int argc, char **argv);
OMNI_API const char* omni_get_version(void);
OMNI_API void omni_print_version(void);
OMNI_API int omni_autocomplete_query(const char *prefix, char ***results_out);

#ifdef __cplusplus
}
#endif

#endif /* OMNIVAULT_H */
