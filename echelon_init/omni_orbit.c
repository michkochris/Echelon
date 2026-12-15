/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 1: Filesystem Mount & Virtual FS Bootstrap (Pure C89 / ISO C90)
 *
 * - Filename:    omni_orbit.c
 * - Layer Tier:  Tier 1 (Kernel & Metal Floor)
 * - Language:    ANSI C89 (Zero Heap Allocation / malloc-free)
 * - Description: Implements mount/umount applet dispatch and Stage 0 VFS mounts
 *                (/proc, /sys, /dev, /run, /tmp).
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mount.h>
#include <errno.h>

int omni_orbit_main(int argc, char **argv) {
    int i;

    /* If invoked as 'mount' with arguments */
    if (argc >= 3) {
        const char *source = argv[1];
        const char *target = argv[2];
        const char *fstype = "auto";
        unsigned long flags = 0;
        const char *data = NULL;

        if (argc >= 4) {
            fstype = argv[3];
        }

        if (mount(source, target, fstype, flags, data) < 0) {
            fprintf(stderr, "omnivault mount: failed to mount %s on %s (type %s): %s\n",
                    source, target, fstype, strerror(errno));
            return 1;
        }
        printf("omnivault mount: successfully mounted %s -> %s [%s]\n", source, target, fstype);
        return 0;
    }

    /* Default / Stage 0 VFS bootstrap execution */
    printf("[Orbit] Executing Stage 0 Virtual Filesystem Bootstrap...\n");

    struct {
        const char *source;
        const char *target;
        const char *filesystem;
        unsigned long flags;
        const char *data;
    } stage0_mounts[] = {
        { "proc",     "/proc",  "proc",     MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL },
        { "sysfs",    "/sys",   "sysfs",    MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL },
        { "devtmpfs", "/dev",   "devtmpfs", MS_NOSUID, "mode=0755" },
        { "tmpfs",    "/run",   "tmpfs",    MS_NOSUID | MS_NODEV, "mode=0755" },
        { "tmpfs",    "/tmp",   "tmpfs",    MS_NOSUID | MS_NODEV, "mode=1777" },
        { NULL, NULL, NULL, 0, NULL }
    };

    for (i = 0; stage0_mounts[i].target != NULL; i++) {
        if (mount(stage0_mounts[i].source, stage0_mounts[i].target,
                  stage0_mounts[i].filesystem, stage0_mounts[i].flags,
                  stage0_mounts[i].data) < 0) {
            fprintf(stderr, "[Orbit] Warning: mount %s -> %s failed: %s\n",
                    stage0_mounts[i].source, stage0_mounts[i].target, strerror(errno));
        } else {
            printf("[Orbit] Mounted %s on %s (%s)\n",
                   stage0_mounts[i].source, stage0_mounts[i].target, stage0_mounts[i].filesystem);
        }
    }

    return 0;
}
