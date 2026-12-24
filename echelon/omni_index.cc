/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 2: Binary Autocomplete Engine (Pure C++20, Zero-Allocation .rodata)
 *
 * - Filename:    omni_index.cc
 * - Layer Tier:  Tier 2 (High-Level Heavy Lifters)
 * - Language:    C++20 (-fno-exceptions -fno-rtti, zero <iostream>, zero malloc)
 * - Description: Sorted constexpr .rodata applet registry with O(log N) prefix
 *                matching via std::lower_bound + callback sink FFI.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#include <algorithm>
#include <array>
#include <string_view>
#include "omni_bridge.h"

namespace {

/* Strictly sorted compile-time .rodata table (zero heap, zero static ctors) */
constexpr std::array<std::string_view, 65> k_applet_registry = {
    "ar",         "arch-pkg",  "arch-utils", "cat",       "chmod",
    "chown",      "cp",        "crackpkg",   "dd",        "deb-pkg",
    "dvf",        "echctl",    "echelon",    "echelond",  "egrep",
    "fgrep",      "grep",      "gunzip",     "gzip",      "halt",
    "httpd",      "init",      "insmod",     "kill",      "less",
    "linuxrc",    "ln",        "ls",         "md5sum",    "mkdir",
    "modprobe",   "more",      "mount",      "mv",        "nice",
    "omniash",    "pacfiend",  "ping",       "poweroff",  "readlink",
    "reboot",     "rm",        "rmmod",      "rpm-pkg",   "runepkg",
    "sanitize",   "sed",       "service",    "sh",        "sha256sum",
    "tar",        "tictactoe", "touch",      "tui",       "umount",
    "unxz",       "unzstd",    "util_dvf",   "vi",        "wget",
    "xz",         "xzcat",     "zcat",       "zstd",      "zstdcat"
};

} /* namespace */

extern "C" int omni_index_complete(const char *prefix, omni_complete_cb cb, void *ctx) {
    if (!prefix || !cb) {
        return -1;
    }

    std::string_view pref(prefix);
    auto it = std::lower_bound(k_applet_registry.begin(), k_applet_registry.end(), pref);

    int count = 0;
    for (; it != k_applet_registry.end(); ++it) {
        if (!pref.empty() && !it->starts_with(pref)) {
            break;
        }
        ++count;
        /* .rodata string_view elements come from null-terminated string literals */
        if (cb(it->data(), OMNI_CAND_APPLET, ctx) != 0) {
            break;
        }
    }
    return count;
}
