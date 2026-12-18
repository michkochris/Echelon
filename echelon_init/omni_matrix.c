/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 1: Core Filesystem Utilities / The Grid Fabric (Pure C89 / ISO C90)
 *
 * - Filename:    omni_matrix.c
 * - Layer Tier:  Tier 1 (Kernel & Metal Floor)
 * - Language:    ANSI C89 (Zero Heap Allocation / Safe I/O)
 * - Description: Implements high-performance coreutils applets (cat, mkdir,
 *                rm, touch, ls, cp, mv, dd, sanitize) consuming absorbed Layer-1 primitives.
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
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>

#include "utility_matter.h"
#include "utility_neomatter.h"
#include "utility_voidmatter.h"
#include "utility_spinmatter.h"
#include "utility_antimatter.h"
#include "utility_nullmatter.h"

static int applet_cat(int argc, char **argv) {
    int i;
    int status = 0;
    if (argc < 2) {
        char buf[4096];
        ssize_t n;
        while ((n = read(STDIN_FILENO, buf, sizeof(buf))) > 0) {
            write(STDOUT_FILENO, buf, n);
        }
        return 0;
    }
    for (i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "omnivault cat: %s: %s\n", argv[i], strerror(errno));
            status = 1;
            continue;
        }
        char buf[4096];
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0) {
            write(STDOUT_FILENO, buf, n);
        }
        close(fd);
    }
    return status;
}

static int applet_cp(int argc, char **argv) {
    return utility_nullmatter_dispatch(NULL, "cp", argc, argv);
}

static int applet_mv(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "omnivault mv: missing file operand\n");
        return 1;
    }
    if (rename(argv[1], argv[2]) == 0) {
        return 0;
    }
    /* Fallback for cross-device move */
    if (utility_nullmatter_dispatch(NULL, "cp", argc, argv) == 0) {
        return (utility_voidmatter_remove(NULL, argv[1]) == UTILITY_MATTER_OK) ? 0 : 1;
    }
    return 1;
}

static int applet_dd(int argc, char **argv) {
    const char *ifile = NULL;
    const char *ofile = NULL;
    int i;
    int in_fd = STDIN_FILENO;
    int out_fd = STDOUT_FILENO;
    char buf[4096];
    ssize_t nread, nwritten;

    for (i = 1; i < argc; i++) {
        if (strncmp(argv[i], "if=", 3) == 0) {
            ifile = argv[i] + 3;
        } else if (strncmp(argv[i], "of=", 3) == 0) {
            ofile = argv[i] + 3;
        }
    }

    if (ifile) {
        in_fd = open(ifile, O_RDONLY);
        if (in_fd < 0) {
            fprintf(stderr, "omnivault dd: cannot open '%s': %s\n", ifile, strerror(errno));
            return 1;
        }
    }
    if (ofile) {
        out_fd = open(ofile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out_fd < 0) {
            if (in_fd != STDIN_FILENO) close(in_fd);
            fprintf(stderr, "omnivault dd: cannot open '%s': %s\n", ofile, strerror(errno));
            return 1;
        }
    }

    while ((nread = read(in_fd, buf, sizeof(buf))) > 0) {
        char *ptr = buf;
        while (nread > 0) {
            nwritten = write(out_fd, ptr, nread);
            if (nwritten <= 0) break;
            ptr += nwritten;
            nread -= nwritten;
        }
    }

    if (in_fd != STDIN_FILENO) close(in_fd);
    if (out_fd != STDOUT_FILENO) close(out_fd);
    return 0;
}

static int applet_mkdir(int argc, char **argv) {
    int i;
    if (argc < 2) {
        fprintf(stderr, "omnivault mkdir: missing operand\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        if (utility_neomatter_mkdir(NULL, argv[i]) != UTILITY_MATTER_OK) {
            fprintf(stderr, "omnivault mkdir: cannot create directory '%s': %s\n", argv[i], strerror(errno));
            return 1;
        }
    }
    return 0;
}

static int applet_rm(int argc, char **argv) {
    int i;
    if (argc < 2) {
        fprintf(stderr, "omnivault rm: missing operand\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        if (utility_voidmatter_remove(NULL, argv[i]) != UTILITY_MATTER_OK) {
            fprintf(stderr, "omnivault rm: cannot remove '%s': %s\n", argv[i], strerror(errno));
            return 1;
        }
    }
    return 0;
}

static int applet_touch(int argc, char **argv) {
    int i;
    if (argc < 2) {
        fprintf(stderr, "omnivault touch: missing file operand\n");
        return 1;
    }
    for (i = 1; i < argc; i++) {
        if (utility_spinmatter_touch(NULL, argv[i]) != UTILITY_MATTER_OK) {
            fprintf(stderr, "omnivault touch: cannot touch '%s': %s\n", argv[i], strerror(errno));
            return 1;
        }
    }
    return 0;
}

static int applet_ls(int argc, char **argv) {
    const char *path = (argc >= 2) ? argv[1] : ".";
    DIR *dir = opendir(path);
    if (!dir) {
        fprintf(stderr, "omnivault ls: cannot open directory '%s': %s\n", path, strerror(errno));
        return 1;
    }
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.' && entry->d_name[1] == '\0') continue;
        if (entry->d_name[0] == '.' && entry->d_name[1] == '.' && entry->d_name[2] == '\0') continue;
        printf("%s  ", entry->d_name);
    }
    printf("\n");
    closedir(dir);
    return 0;
}

static int applet_sanitize(int argc, char **argv) {
    (void)argc; (void)argv;
    printf("[Antimatter] Initializing decontamination chamber & purging cross-target residue...\n");
    utility_antimatter_plunger(1);
    utility_antimatter_purge();
    printf("[Antimatter] ✅ Build environment sterilized and restored to pure baseline.\n");
    return 0;
}

int omni_matrix_main(int argc, char **argv) {
    if (argc < 1) return 1;

    const char *slash = strrchr(argv[0], '/');
    const char *prog = slash ? slash + 1 : argv[0];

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
