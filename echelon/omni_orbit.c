/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 1: Filesystem Mount, Unmount & Virtual FS Bootstrap (Pure C89 / ISO C90)
 *
 * - Filename:    omni_orbit.c
 * - Layer Tier:  Tier 1 (Kernel & Metal Floor)
 * - Language:    ANSI C89 (Zero Heap Allocation / malloc-free)
 * - Description: Implements full POSIX/Linux 'mount' (-t, -o, -r, -w, --bind,
 *                --rbind, -a, -v, /proc/mounts listing, --stage0 bootstrap)
 *                and 'umount' (umount2 with -f, -l, -r RO fallback, -a, -v).
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <errno.h>

#ifndef MNT_FORCE
#define MNT_FORCE 1
#endif
#ifndef MNT_DETACH
#define MNT_DETACH 2
#endif
#ifndef MS_BIND
#define MS_BIND 4096UL
#endif
#ifndef MS_REC
#define MS_REC 16384UL
#endif
#ifndef MS_REMOUNT
#define MS_REMOUNT 32UL
#endif
#ifndef MS_NOATIME
#define MS_NOATIME 1024UL
#endif
#ifndef MS_NODIRATIME
#define MS_NODIRATIME 2048UL
#endif
#ifndef MS_RELATIME
#define MS_RELATIME (1UL << 21)
#endif
#ifndef MS_DIRSYNC
#define MS_DIRSYNC 128UL
#endif
#ifndef MS_SYNCHRONOUS
#define MS_SYNCHRONOUS 16UL
#endif

struct orbit_mount_spec {
    const char *source;
    const char *target;
    const char *filesystem;
    unsigned long flags;
    const char *data;
};

static const char *orbit_basename(const char *path) {
    const char *slash;
    if (!path) {
        return "";
    }
    slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static void orbit_parse_mount_opts(
    const char *opt_str,
    unsigned long *flags_io,
    char *data_buf,
    size_t data_cap
) {
    char work[1024];
    char *p;
    size_t len;
    size_t dlen;

    if (!opt_str || opt_str[0] == '\0') {
        return;
    }
    len = strlen(opt_str);
    if (len >= sizeof(work)) {
        len = sizeof(work) - 1;
    }
    memcpy(work, opt_str, len);
    work[len] = '\0';

    dlen = strlen(data_buf);
    p = work;
    while (p && *p != '\0') {
        char *comma = strchr(p, ',');
        char *tok = p;
        if (comma) {
            *comma = '\0';
            p = comma + 1;
        } else {
            p = NULL;
        }
        if (tok[0] == '\0' || strcmp(tok, "defaults") == 0 ||
            strcmp(tok, "auto") == 0 || strcmp(tok, "noauto") == 0 ||
            strcmp(tok, "user") == 0 || strcmp(tok, "nouser") == 0 ||
            strcmp(tok, "nofail") == 0 || strcmp(tok, "_netdev") == 0) {
            continue;
        } else if (strcmp(tok, "ro") == 0) {
            *flags_io |= MS_RDONLY;
        } else if (strcmp(tok, "rw") == 0) {
            *flags_io &= ~(unsigned long)MS_RDONLY;
        } else if (strcmp(tok, "nosuid") == 0) {
            *flags_io |= MS_NOSUID;
        } else if (strcmp(tok, "suid") == 0) {
            *flags_io &= ~(unsigned long)MS_NOSUID;
        } else if (strcmp(tok, "nodev") == 0) {
            *flags_io |= MS_NODEV;
        } else if (strcmp(tok, "dev") == 0) {
            *flags_io &= ~(unsigned long)MS_NODEV;
        } else if (strcmp(tok, "noexec") == 0) {
            *flags_io |= MS_NOEXEC;
        } else if (strcmp(tok, "exec") == 0) {
            *flags_io &= ~(unsigned long)MS_NOEXEC;
        } else if (strcmp(tok, "sync") == 0) {
            *flags_io |= MS_SYNCHRONOUS;
        } else if (strcmp(tok, "async") == 0) {
            *flags_io &= ~(unsigned long)MS_SYNCHRONOUS;
        } else if (strcmp(tok, "dirsync") == 0) {
            *flags_io |= MS_DIRSYNC;
        } else if (strcmp(tok, "remount") == 0) {
            *flags_io |= MS_REMOUNT;
        } else if (strcmp(tok, "bind") == 0) {
            *flags_io |= MS_BIND;
        } else if (strcmp(tok, "rbind") == 0) {
            *flags_io |= (MS_BIND | MS_REC);
        } else if (strcmp(tok, "noatime") == 0) {
            *flags_io |= MS_NOATIME;
        } else if (strcmp(tok, "atime") == 0) {
            *flags_io &= ~(unsigned long)MS_NOATIME;
        } else if (strcmp(tok, "nodiratime") == 0) {
            *flags_io |= MS_NODIRATIME;
        } else if (strcmp(tok, "relatime") == 0) {
            *flags_io |= MS_RELATIME;
        } else {
            size_t tlen = strlen(tok);
            if (dlen + (dlen > 0 ? 1U : 0U) + tlen + 1U < data_cap) {
                if (dlen > 0) {
                    data_buf[dlen++] = ',';
                }
                memcpy(data_buf + dlen, tok, tlen);
                dlen += tlen;
                data_buf[dlen] = '\0';
            }
        }
    }
}

static int orbit_stage0_bootstrap(void) {
    int i;
    static const struct orbit_mount_spec stage0_mounts[] = {
        { "proc",     "/proc",          "proc",     MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL },
        { "sysfs",    "/sys",           "sysfs",    MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL },
        { "devtmpfs", "/dev",           "devtmpfs", MS_NOSUID, "mode=0755" },
        { "devpts",   "/dev/pts",       "devpts",   0UL, "gid=5,mode=0620" },
        { "tmpfs",    "/dev/shm",       "tmpfs",    MS_NOSUID | MS_NODEV, "mode=1777" },
        { "cgroup2",  "/sys/fs/cgroup", "cgroup2",  MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL },
        { "tmpfs",    "/run",           "tmpfs",    MS_NOSUID | MS_NODEV, "mode=0755" },
        { "tmpfs",    "/tmp",           "tmpfs",    MS_NOSUID | MS_NODEV, "mode=1777" },
        { NULL, NULL, NULL, 0UL, NULL }
    };

    printf("[Orbit] Executing Stage 0 Virtual Filesystem Bootstrap...\n");
    for (i = 0; stage0_mounts[i].target != NULL; i++) {
        (void)mkdir(stage0_mounts[i].target, 0755);
        if (mount(stage0_mounts[i].source, stage0_mounts[i].target,
                  stage0_mounts[i].filesystem, stage0_mounts[i].flags,
                  stage0_mounts[i].data) < 0) {
            if (errno != EBUSY) {
                fprintf(stderr, "[Orbit] Warning: mount %s -> %s failed: %s\n",
                        stage0_mounts[i].source, stage0_mounts[i].target, strerror(errno));
            }
        } else {
            printf("[Orbit] Mounted %s on %s (%s)\n",
                   stage0_mounts[i].source, stage0_mounts[i].target, stage0_mounts[i].filesystem);
        }
    }

    (void)mkdir("/sys/fs/cgroup/echelon", 0755);
    (void)mkdir("/run/echelon", 0755);
    return 0;
}

static int orbit_list_mounts(void) {
    FILE *fp;
    char line[1024];

    fp = fopen("/proc/mounts", "r");
    if (!fp) {
        fprintf(stderr, "omnivault mount: cannot open /proc/mounts: %s\n", strerror(errno));
        return 1;
    }
    while (fgets(line, (int)sizeof(line), fp) != NULL) {
        char dev[256], dir[256], fstype[64], opts[512];
        if (sscanf(line, "%255s %255s %63s %511s", dev, dir, fstype, opts) == 4) {
            printf("%s on %s type %s (%s)\n", dev, dir, fstype, opts);
        }
    }
    fclose(fp);
    return 0;
}

static int orbit_mount_fstab(int verbose) {
    FILE *fp;
    char line[1024];
    int rc = 0;

    fp = fopen("/etc/fstab", "r");
    if (!fp) {
        fprintf(stderr, "omnivault mount: cannot open /etc/fstab: %s\n", strerror(errno));
        return 1;
    }
    while (fgets(line, (int)sizeof(line), fp) != NULL) {
        char dev[256], dir[256], fstype[64], opts[512];
        char data_buf[512];
        unsigned long flags = 0UL;
        char *trim = line;

        while (*trim == ' ' || *trim == '\t') {
            trim++;
        }
        if (*trim == '\0' || *trim == '\n' || *trim == '#') {
            continue;
        }
        if (sscanf(trim, "%255s %255s %63s %511s", dev, dir, fstype, opts) != 4) {
            continue;
        }
        if (strcmp(fstype, "swap") == 0 || strcmp(dir, "none") == 0 ||
            strstr(opts, "noauto") != NULL) {
            continue;
        }
        data_buf[0] = '\0';
        orbit_parse_mount_opts(opts, &flags, data_buf, sizeof(data_buf));
        if (mount(dev, dir, (flags & MS_BIND) ? NULL : fstype, flags,
                  data_buf[0] ? data_buf : NULL) < 0) {
            if (errno != EBUSY) {
                fprintf(stderr, "omnivault mount: %s -> %s (%s): %s\n",
                        dev, dir, fstype, strerror(errno));
                rc = 1;
            }
        } else if (verbose) {
            printf("omnivault mount: %s mounted on %s (%s)\n", dev, dir, fstype);
        }
    }
    fclose(fp);
    return rc;
}

static int applet_umount(int argc, char **argv) {
    int flags = 0;
    int ro_fallback = 0;
    int verbose = 0;
    int all = 0;
    int i;
    int target_start = argc;
    int rc = 0;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            target_start = i + 1;
            break;
        }
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: umount [-a] [-f] [-l] [-r] [-v] <target>...\n");
            return 0;
        }
        if (strcmp(argv[i], "--force") == 0) {
            flags |= MNT_FORCE;
            continue;
        }
        if (strcmp(argv[i], "--lazy") == 0) {
            flags |= MNT_DETACH;
            continue;
        }
        if (strcmp(argv[i], "--read-only") == 0) {
            ro_fallback = 1;
            continue;
        }
        if (strcmp(argv[i], "--all") == 0) {
            all = 1;
            continue;
        }
        if (strcmp(argv[i], "--verbose") == 0) {
            verbose = 1;
            continue;
        }
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p;
            for (p = argv[i] + 1; *p != '\0'; p++) {
                if (*p == 'f') {
                    flags |= MNT_FORCE;
                } else if (*p == 'l') {
                    flags |= MNT_DETACH;
                } else if (*p == 'r') {
                    ro_fallback = 1;
                } else if (*p == 'v') {
                    verbose = 1;
                } else if (*p == 'a') {
                    all = 1;
                } else {
                    fprintf(stderr, "omnivault umount: invalid option -- '%c'\n", *p);
                    return 1;
                }
            }
            continue;
        }
        target_start = i;
        break;
    }

    if (all) {
        FILE *fp;
        char line[1024];
        char targets[128][256];
        int count = 0;
        int k;

        fp = fopen("/proc/mounts", "r");
        if (!fp) {
            fprintf(stderr, "omnivault umount: cannot open /proc/mounts: %s\n", strerror(errno));
            return 1;
        }
        while (count < 128 && fgets(line, (int)sizeof(line), fp) != NULL) {
            char dev[256], dir[256], fstype[64];
            if (sscanf(line, "%255s %255s %63s", dev, dir, fstype) == 3) {
                if (strcmp(dir, "/") == 0 || strcmp(dir, "/proc") == 0 ||
                    strcmp(dir, "/dev") == 0 || strcmp(dir, "/sys") == 0) {
                    continue;
                }
                snprintf(targets[count], sizeof(targets[count]), "%s", dir);
                count++;
            }
        }
        fclose(fp);

        for (k = count - 1; k >= 0; k--) {
            if (umount2(targets[k], flags) < 0) {
                if (ro_fallback && errno == EBUSY &&
                    mount(NULL, targets[k], NULL, MS_REMOUNT | MS_RDONLY, NULL) == 0) {
                    if (verbose) {
                        printf("omnivault umount: %s busy - remounted read-only\n", targets[k]);
                    }
                } else {
                    fprintf(stderr, "omnivault umount: %s: %s\n", targets[k], strerror(errno));
                    rc = 1;
                }
            } else if (verbose) {
                printf("omnivault umount: %s unmounted\n", targets[k]);
            }
        }
        return rc;
    }

    if (target_start >= argc) {
        fprintf(stderr, "omnivault umount: missing target operand\n");
        return 1;
    }

    for (i = target_start; i < argc; i++) {
        const char *target = argv[i];
        if (umount2(target, flags) < 0) {
            if (ro_fallback && errno == EBUSY) {
                if (mount(NULL, target, NULL, MS_REMOUNT | MS_RDONLY, NULL) == 0) {
                    if (verbose) {
                        printf("omnivault umount: %s busy - remounted read-only\n", target);
                    }
                    continue;
                }
            }
            fprintf(stderr, "omnivault umount: %s: %s\n", target, strerror(errno));
            rc = 1;
        } else if (verbose) {
            printf("omnivault umount: %s unmounted\n", target);
        }
    }
    return rc;
}

static int applet_mount(int argc, char **argv) {
    const char *fstype = NULL;
    unsigned long flags = 0UL;
    char data_buf[1024];
    const char *pos[4];
    int pos_cnt = 0;
    int verbose = 0;
    int all = 0;
    int stage0 = 0;
    int end_opts = 0;
    int i;

    data_buf[0] = '\0';

    if (argc <= 1) {
        return orbit_list_mounts();
    }

    for (i = 1; i < argc; i++) {
        if (!end_opts && strcmp(argv[i], "--") == 0) {
            end_opts = 1;
            continue;
        }
        if (!end_opts && (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)) {
            printf("Usage: mount [-a] [-r|-w] [-v] [-t fstype] [-o opts] [--bind|--rbind] <source> <target>\n");
            printf("       mount              (list mounted filesystems)\n");
            printf("       mount --stage0     (run Stage 0 VFS bootstrap)\n");
            return 0;
        }
        if (!end_opts && strcmp(argv[i], "--stage0") == 0) {
            stage0 = 1;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "--bind") == 0) {
            flags |= MS_BIND;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "--rbind") == 0) {
            flags |= (MS_BIND | MS_REC);
            continue;
        }
        if (!end_opts && strcmp(argv[i], "--read-only") == 0) {
            flags |= MS_RDONLY;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "--read-write") == 0) {
            flags &= ~(unsigned long)MS_RDONLY;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "--all") == 0) {
            all = 1;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "--verbose") == 0) {
            verbose = 1;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "-t") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "omnivault mount: option '-t' requires an argument\n");
                return 1;
            }
            fstype = argv[++i];
            continue;
        }
        if (!end_opts && strncmp(argv[i], "-t", 2) == 0 && argv[i][2] != '\0') {
            fstype = argv[i] + 2;
            continue;
        }
        if (!end_opts && strcmp(argv[i], "-o") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "omnivault mount: option '-o' requires an argument\n");
                return 1;
            }
            orbit_parse_mount_opts(argv[++i], &flags, data_buf, sizeof(data_buf));
            continue;
        }
        if (!end_opts && strncmp(argv[i], "-o", 2) == 0 && argv[i][2] != '\0') {
            orbit_parse_mount_opts(argv[i] + 2, &flags, data_buf, sizeof(data_buf));
            continue;
        }
        if (!end_opts && argv[i][0] == '-' && argv[i][1] != '\0') {
            const char *p;
            for (p = argv[i] + 1; *p != '\0'; p++) {
                if (*p == 'r') {
                    flags |= MS_RDONLY;
                } else if (*p == 'w') {
                    flags &= ~(unsigned long)MS_RDONLY;
                } else if (*p == 'v') {
                    verbose = 1;
                } else if (*p == 'a') {
                    all = 1;
                } else if (*p == 'B') {
                    flags |= MS_BIND;
                } else if (*p == 'R') {
                    flags |= (MS_BIND | MS_REC);
                } else {
                    fprintf(stderr, "omnivault mount: invalid option -- '%c'\n", *p);
                    return 1;
                }
            }
            continue;
        }
        if (pos_cnt < 4) {
            pos[pos_cnt++] = argv[i];
        }
    }

    if (stage0) {
        return orbit_stage0_bootstrap();
    }
    if (all) {
        return orbit_mount_fstab(verbose);
    }

    if (pos_cnt == 1 && (flags & MS_REMOUNT)) {
        /* mount -o remount,ro /target */
        if (mount(NULL, pos[0], fstype, flags, data_buf[0] ? data_buf : NULL) < 0) {
            fprintf(stderr, "omnivault mount: failed to remount %s: %s\n", pos[0], strerror(errno));
            return 1;
        }
        if (verbose) {
            printf("omnivault mount: remounted %s\n", pos[0]);
        }
        return 0;
    }

    if (pos_cnt < 2) {
        fprintf(stderr, "omnivault mount: expected <source> <target>\n");
        return 1;
    }

    if (pos_cnt >= 3 && !fstype) {
        fstype = pos[2];
    }

    if ((flags & MS_BIND) != 0UL) {
        fstype = NULL;
    } else if (!fstype) {
        fstype = "auto";
    }

    if (mount(pos[0], pos[1], fstype, flags, data_buf[0] ? data_buf : NULL) < 0) {
        fprintf(stderr, "omnivault mount: failed to mount %s on %s (type %s): %s\n",
                pos[0], pos[1], fstype ? fstype : "bind", strerror(errno));
        return 1;
    }
    if (verbose) {
        printf("omnivault mount: %s mounted on %s (%s)\n",
               pos[0], pos[1], fstype ? fstype : "bind");
    }
    return 0;
}

int omni_orbit_main(int argc, char **argv) {
    const char *prog;

    if (argc < 1) {
        return orbit_stage0_bootstrap();
    }

    prog = orbit_basename(argv[0]);
    if (strcmp(prog, "umount") == 0) {
        return applet_umount(argc, argv);
    }
    if (strcmp(prog, "mount") == 0) {
        return applet_mount(argc, argv);
    }

    if (argc > 1) {
        if (strcmp(argv[1], "umount") == 0) {
            return applet_umount(argc - 1, argv + 1);
        }
        if (strcmp(argv[1], "mount") == 0) {
            return applet_mount(argc - 1, argv + 1);
        }
    }

    return orbit_stage0_bootstrap();
}
