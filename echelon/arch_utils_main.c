/******************************************************************************
- Filename:    arch_utils_main.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-22
- Description: Standalone multi-call Layer 0 arch-utils CLI entrypoint sharing
               the pure C89 matter core and generic tri-distro package surface
               (deb-pkg, rpm-pkg, arch-pkg).
- LICENSE:     GPLv3
 ******************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "utility_nullmatter.h"
#include "utility_config.h"
#include "utility_tri_pkg.h"
#include "utility_net.h"
#include "utility_tls13.h"

static const char *base_name(const char *path) {
    const char *slash;
    if (!path) {
        return "";
    }
    slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static int parse_distro_token(const char *tok, utility_distro_id_t *out_distro, const char **out_label) {
    if (!tok || !out_distro) return 0;
    if (strcmp(tok, "deb-pkg") == 0 || strcmp(tok, "deb") == 0 || strcmp(tok, "--deb-pkg") == 0 || strcmp(tok, "--deb") == 0) {
        *out_distro = UTILITY_DISTRO_DEBIAN;
        if (out_label) *out_label = "deb-pkg";
        return 1;
    }
    if (strcmp(tok, "rpm-pkg") == 0 || strcmp(tok, "rpm") == 0 || strcmp(tok, "--rpm-pkg") == 0 || strcmp(tok, "--rpm") == 0) {
        *out_distro = UTILITY_DISTRO_FEDORA;
        if (out_label) *out_label = "rpm-pkg";
        return 1;
    }
    if (strcmp(tok, "arch-pkg") == 0 || strcmp(tok, "arch") == 0 || strcmp(tok, "--arch-pkg") == 0 || strcmp(tok, "--arch") == 0) {
        *out_distro = UTILITY_DISTRO_ARCH;
        if (out_label) *out_label = "arch-pkg";
        return 1;
    }
    return 0;
}

typedef struct {
    const utility_ui_theme_t *theme;
    const char               *label;
} cli_progress_ctx_t;

static void cli_on_progress(uint64_t done, uint64_t total, void *ctx) {
    cli_progress_ctx_t *pctx = (cli_progress_ctx_t *)ctx;
    double pct = 0.0;
    if (!pctx) return;
    if (total > 0) {
        pct = (double)done * 100.0 / (double)total;
    } else if (done > 0) {
        pct = 50.0;
    }
    utility_ui_print_progress_line(pctx->theme, stdout, pctx->label, pct, 0);
}

static int cli_ac_print_cb(const char *name, void *ctx) {
    (void)ctx;
    printf("%s\n", name);
    return 0;
}

static void print_tri_pkg_usage(const char *distro_label) {
    const char *d = distro_label ? distro_label : "deb";
    printf("Usage: arch-utils %s [OPTIONS] <SUBCOMMAND> [ARGS...]\n\n", d);
    printf("Options:\n");
    printf("  --config=<path>             Load custom arch-utils-config file\n");
    printf("  --root=<dir>                Explicit target install root / sysroot\n");
    printf("  --sysroot=<dir>             Alias for --root=<dir>\n");
    printf("  --target=<arch>[:<triplet>] Cross-arch target (e.g. arm64:aarch64-linux-gnu)\n");
    printf("  --mirror=<url>              Override repository mirror URL\n");
    printf("  --allow-live-root           Permit live '/' writes (also requires %s=1)\n\n",
           UTILITY_LIVE_ROOT_ENV_VAR);
    printf("Subcommands:\n");
    printf("  --update | update [file]    Sync remote repo index (or index local Packages / primary.xml)\n");
    printf("  --sync   | sync             Import host installed packages into target root binary DB\n");
    printf("  --install | -i <pkg|file>   Verify & install local package file or repo package\n");
    printf("  --uninstall <pkg>           LIFO uninstall package and update installed DB\n");
    printf("  --extract <file> <dest>     Extract package payload into destination directory\n");
    printf("  --status                    Show resolved config, target arch, host sync, and DB paths\n");
}

static int run_tri_pkg_cli(
    const char *invoked_tool,
    utility_distro_id_t distro,
    const char *distro_label,
    const char *pre_config,
    const char *pre_root,
    const char *pre_target,
    int pre_allow_live,
    int argc,
    char **argv
) {
    utility_tri_cfg_t cfg;
    utility_repo_paths_t paths;
    utility_ui_theme_t theme;
    const utility_tri_repo_ops_t *ops;
    const char *config_path = pre_config;
    const char *explicit_root = pre_root;
    const char *target_spec = pre_target;
    const char *explicit_mirror = NULL;
    int allow_live = pre_allow_live;
    const char *subcmd = NULL;
    const char *pos_args[8];
    int pos_count = 0;
    int i;
    utility_error_t rc;

    utility_ui_theme_arch_utils(&theme);

    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            print_tri_pkg_usage(distro_label);
            return 0;
        } else if (strncmp(a, "--config=", 9) == 0) {
            config_path = a + 9;
        } else if (strncmp(a, "--root=", 7) == 0) {
            explicit_root = a + 7;
        } else if (strncmp(a, "--sysroot=", 10) == 0) {
            explicit_root = a + 10;
        } else if (strncmp(a, "--target=", 9) == 0) {
            target_spec = a + 9;
        } else if (strncmp(a, "--target", 8) == 0 && a[8] != '\0') {
            target_spec = a + 8;
        } else if (strncmp(a, "--mirror=", 9) == 0) {
            explicit_mirror = a + 9;
        } else if (strcmp(a, "--allow-live-root") == 0) {
            allow_live = 1;
        } else if (!subcmd) {
            subcmd = a;
        } else if (pos_count < 8) {
            pos_args[pos_count++] = a;
        }
    }

    if (!subcmd) {
        print_tri_pkg_usage(distro_label);
        return 0;
    }

    if (strcmp(subcmd, "--completion-script") == 0 || strcmp(subcmd, "completion-script") == 0) {
        utility_tri_pkg_print_completion_script(
            (invoked_tool && invoked_tool[0] != '\0') ? invoked_tool : "arch-utils",
            stdout
        );
        return 0;
    }

    if (config_path) {
        rc = utility_tri_cfg_load_file(&cfg, config_path);
    } else {
        rc = utility_tri_cfg_load_default(&cfg);
    }
    if (rc != UTILITY_SUCCESS) {
        fprintf(stderr, "%s Error: failed to load config (%d)\n", theme.banner_prefix, (int)rc);
        return 1;
    }

    if (target_spec) {
        rc = utility_tri_cfg_set_target_spec(&cfg, target_spec, explicit_root ? 0 : 1);
        if (rc != UTILITY_SUCCESS) {
            fprintf(stderr, "%s Error: invalid --target specification '%s'\n",
                    theme.banner_prefix, target_spec);
            return 1;
        }
    }
    if (explicit_root) {
        rc = utility_tri_cfg_set_kv(&cfg, "target_root", explicit_root, NULL);
        if (rc != UTILITY_SUCCESS) {
            fprintf(stderr, "%s Error: invalid --root path '%s'\n",
                    theme.banner_prefix, explicit_root);
            return 1;
        }
    }
    if (explicit_mirror) {
        const char *mkey = (distro == UTILITY_DISTRO_FEDORA) ? "fedora_mirror_url" :
                           (distro == UTILITY_DISTRO_ARCH)   ? "arch_mirror_url" :
                                                               "mirror_url";
        rc = utility_tri_cfg_set_kv(&cfg, mkey, explicit_mirror, NULL);
        if (rc != UTILITY_SUCCESS) {
            fprintf(stderr, "%s Error: invalid --mirror URL '%s'\n",
                    theme.banner_prefix, explicit_mirror);
            return 1;
        }
    }
    if (allow_live) {
        cfg.allow_live_root = 1;
    }

    rc = utility_tri_cfg_resolve_paths(&cfg, distro, &paths);
    if (rc != UTILITY_SUCCESS) {
        fprintf(stderr, "%s Error: failed to resolve distro paths (%d)\n",
                theme.banner_prefix, (int)rc);
        return 1;
    }

    ops = utility_tri_pkg_get_ops(distro);
    if (!ops) {
        fprintf(stderr, "%s Error: unknown distro backend\n", theme.banner_prefix);
        return 1;
    }

    if (strcmp(subcmd, "--status") == 0 || strcmp(subcmd, "status") == 0 ||
        strcmp(subcmd, "info") == 0) {
        printf("%s Distro:      %s (%s)\n", theme.banner_prefix, distro_label, ops->name);
        printf("%s Target Arch: %s\n", theme.banner_prefix, cfg.target_arch);
        printf("%s Target Root: %s\n", theme.banner_prefix, cfg.target_root);
        printf("%s Host Sync:   %s\n", theme.banner_prefix,
               utility_tri_cfg_host_sync_enabled(&cfg, distro) ? "yes" : "no");
        printf("%s Distro DB:   %s\n", theme.banner_prefix, paths.base_dir);
        printf("%s Repo Index:  %s\n", theme.banner_prefix, paths.pkginfo_bin);
        printf("%s Installed:   %s\n", theme.banner_prefix, paths.installed_pkg_bin);
        return 0;
    }

    if (strcmp(subcmd, "--sync") == 0 || strcmp(subcmd, "sync") == 0) {
        uint32_t pkg_count = 0;
        int is_live_root = (strcmp(cfg.target_root, "/") == 0) ? 1 : 0;

        if (is_live_root && !utility_tri_cfg_host_sync_enabled(&cfg, distro)) {
            printf("%s %s host sync disabled (*_host=no) for live root '/'.\n",
                   theme.banner_prefix, distro_label);
            return 0;
        }
        if (!ops->sync_host) {
            fprintf(stderr, "%s Error: %s host sync not implemented\n",
                    theme.banner_prefix, distro_label);
            return 1;
        }
        rc = ops->sync_host(&cfg, &pkg_count);
        if (rc != UTILITY_SUCCESS) {
            fprintf(stderr, "%s Error: %s host sync failed (code %d)\n",
                    theme.banner_prefix, distro_label, (int)rc);
            return 1;
        }
        printf("%s Synced %lu host %s package(s) into %s\n",
               theme.banner_prefix, (unsigned long)pkg_count, distro_label,
               paths.installed_pkg_bin);
        return 0;
    }

    if (strcmp(subcmd, "--update") == 0 || strcmp(subcmd, "update") == 0) {
        uint32_t pkg_count = 0;
        cli_progress_ctx_t pctx;

        utility_ui_print_update_start(&theme, stdout, distro_label, cfg.target_arch);
        pctx.theme = &theme;
        pctx.label = distro_label;

        if (pos_count >= 1) {
            utility_ui_print_progress_line(&theme, stdout, distro_label, 25.0, 0);
            rc = ops->index_from_file(&cfg, pos_args[0], &pkg_count);
            if (rc == UTILITY_SUCCESS) {
                utility_ui_print_progress_line(&theme, stdout, distro_label, 100.0, 1);
            } else {
                fprintf(stdout, "\n");
            }
        } else {
            rc = ops->sync_index(&cfg, cli_on_progress, &pctx, &pkg_count);
            if (rc == UTILITY_SUCCESS) {
                utility_ui_print_progress_line(&theme, stdout, distro_label, 100.0, 1);
            } else {
                fprintf(stdout, "\n");
            }
        }

        if (rc != UTILITY_SUCCESS) {
            fprintf(stderr, "%s Error: %s update failed (code %d)\n",
                    theme.banner_prefix, distro_label, (int)rc);
            return 1;
        }
        utility_ui_print_update_complete(&theme, stdout, pkg_count, paths.base_dir);
        return 0;
    }

    if (strcmp(subcmd, "--complete") == 0 || strcmp(subcmd, "complete") == 0) {
        const char *prefix = (pos_count >= 1) ? pos_args[0] : "";
        size_t matches = 0;
        rc = utility_ac_query(paths.autocomplete_bin, prefix, 64, cli_ac_print_cb, NULL, &matches);
        return (rc == UTILITY_SUCCESS) ? 0 : 1;
    }

    if (strcmp(subcmd, "--complete-line") == 0 || strcmp(subcmd, "complete-line") == 0) {
        const char *cline = (pos_count >= 1) ? pos_args[0] : getenv("COMP_LINE");
        const char *cpoint_s = getenv("COMP_POINT");
        size_t cpoint = cline ? strlen(cline) : 0U;
        if (cpoint_s && cpoint_s[0] != '\0') {
            cpoint = (size_t)strtoul(cpoint_s, NULL, 10);
        }
        rc = utility_tri_pkg_complete_line(
            &cfg, distro, UTILITY_COMPLETE_MODE_ARCHUTILS, cline, cpoint, 99, stdout
        );
        return (rc == UTILITY_SUCCESS) ? 0 : 1;
    }

    if (strcmp(subcmd, "--complete-installed") == 0 || strcmp(subcmd, "complete-installed") == 0) {
        const char *prefix = (pos_count >= 1) ? pos_args[0] : "";
        size_t matches = 0;
        rc = utility_ac_query(paths.installed_autocomplete_bin, prefix, 64, cli_ac_print_cb, NULL, &matches);
        return (rc == UTILITY_SUCCESS) ? 0 : 1;
    }

    if (strcmp(subcmd, "--extract") == 0 || strcmp(subcmd, "extract") == 0) {
        if (pos_count < 2) {
            fprintf(stderr, "%s Usage: arch-utils %s --extract <pkg_file> <dest_dir>\n",
                    theme.banner_prefix, distro_label);
            return 1;
        }
        rc = utility_tri_cfg_set_kv(&cfg, "target_root", pos_args[1], NULL);
        if (rc != UTILITY_SUCCESS) return 1;
        rc = ops->install_primitive(&cfg, pos_args[0], NULL, cfg.arch);
        if (rc != UTILITY_SUCCESS) {
            fprintf(stderr, "%s Error: extract failed (code %d)\n", theme.banner_prefix, (int)rc);
            return 1;
        }
        printf("%s Extracted %s into %s\n", theme.banner_prefix, pos_args[0], pos_args[1]);
        return 0;
    }

    if (strcmp(subcmd, "--install") == 0 || strcmp(subcmd, "install") == 0 ||
        strcmp(subcmd, "-i") == 0) {
        struct stat st;
        if (pos_count < 1) {
            fprintf(stderr, "%s Usage: arch-utils %s --install <pkg_name_or_file>\n",
                    theme.banner_prefix, distro_label);
            return 1;
        }
        if (stat(pos_args[0], &st) == 0 && S_ISREG(st.st_mode)) {
            rc = ops->install_primitive(&cfg, pos_args[0], NULL, cfg.arch);
            if (rc != UTILITY_SUCCESS) {
                fprintf(stderr, "%s Error: install failed for '%s' (code %d)\n",
                        theme.banner_prefix, pos_args[0], (int)rc);
                return 1;
            }
            printf("%s Installed %s into %s (arch=%s)\n",
                   theme.banner_prefix, pos_args[0], cfg.target_root, cfg.arch);
            return 0;
        } else {
            /* Resolve repo package -> download -> verify -> install */
            const char *names[1];
            utility_dl_job_t jobs[1];
            char url_bufs[1][UTILITY_CFG_URL_MAX];
            char dest_bufs[1][UTILITY_CFG_PATH_MAX];
            char sha_bufs[1][65];
            size_t job_count = 0;

            names[0] = pos_args[0];
            rc = ops->build_download_jobs(&cfg, names, 1, jobs, url_bufs, dest_bufs, sha_bufs, &job_count);
            if (rc != UTILITY_SUCCESS || job_count == 0) {
                fprintf(stderr, "%s Error: package '%s' not found in %s (code %d)\n",
                        theme.banner_prefix, pos_args[0], paths.pkginfo_bin, (int)rc);
                return 1;
            }
            rc = utility_repo_download_multiple(&cfg, jobs, job_count, NULL, NULL);
            if (rc != UTILITY_SUCCESS) {
                fprintf(stderr, "%s Error: download failed for '%s' (code %d)\n",
                        theme.banner_prefix, pos_args[0], (int)rc);
                return 1;
            }
            rc = ops->install_primitive(&cfg, dest_bufs[0],
                                        sha_bufs[0][0] ? sha_bufs[0] : NULL, cfg.arch);
            if (rc != UTILITY_SUCCESS) {
                fprintf(stderr, "%s Error: install failed for '%s' (code %d)\n",
                        theme.banner_prefix, pos_args[0], (int)rc);
                return 1;
            }
            printf("%s Installed %s into %s (arch=%s)\n",
                   theme.banner_prefix, pos_args[0], cfg.target_root, cfg.arch);
            return 0;
        }
    }

    if (strcmp(subcmd, "--uninstall") == 0 || strcmp(subcmd, "uninstall") == 0 ||
        strcmp(subcmd, "--remove") == 0 || strcmp(subcmd, "remove") == 0) {
        if (pos_count < 1) {
            fprintf(stderr, "%s Usage: arch-utils %s --uninstall <pkg_name>\n",
                    theme.banner_prefix, distro_label);
            return 1;
        }
        rc = ops->remove_primitive(&cfg, pos_args[0]);
        if (rc != UTILITY_SUCCESS) {
            fprintf(stderr, "%s Error: uninstall failed for '%s' (code %d)\n",
                    theme.banner_prefix, pos_args[0], (int)rc);
            return 1;
        }
        printf("%s Uninstalled %s from %s\n", theme.banner_prefix, pos_args[0], cfg.target_root);
        return 0;
    }

    fprintf(stderr, "%s Error: unknown %s subcommand '%s'\n",
            theme.banner_prefix, distro_label, subcmd);
    print_tri_pkg_usage(distro_label);
    return 1;
}

int main(int argc, char **argv) {
    utility_nullmatter_ctx_t ctx;
    const char *prog;
    const char *pre_config = NULL;
    const char *pre_root = NULL;
    const char *pre_target = NULL;
    int pre_allow_live = 0;
    utility_distro_id_t distro;
    const char *distro_label = NULL;
    int arg_idx = 1;

    memset(&ctx, 0, sizeof(ctx));
    utility_tls13_register_default();

    /* Support busybox-style symlink multi-call invocation (e.g. argv[0] == "mkdir" or "deb-pkg") */
    prog = base_name((argc > 0 && argv[0]) ? argv[0] : "arch-utils");
    if (parse_distro_token(prog, &distro, &distro_label)) {
        return run_tri_pkg_cli(prog, distro, distro_label, NULL, NULL, NULL, 0, argc - 1, argv + 1);
    }
    if (strcmp(prog, "arch-utils") != 0 && utility_nullmatter_is_applet(prog)) {
        return utility_nullmatter_dispatch(&ctx, prog, argc, argv);
    }

    /* Optional global flags before utility or tri-distro package subcommand */
    while (arg_idx < argc) {
        const char *a = argv[arg_idx];
        if (strncmp(a, "--sysroot=", 10) == 0) {
            ctx.sysroot = a + 10;
            pre_root = a + 10;
            arg_idx++;
        } else if (strncmp(a, "--root=", 7) == 0) {
            ctx.sysroot = a + 7;
            pre_root = a + 7;
            arg_idx++;
        } else if (strncmp(a, "--config=", 9) == 0) {
            pre_config = a + 9;
            arg_idx++;
        } else if (strncmp(a, "--target=", 9) == 0) {
            pre_target = a + 9;
            arg_idx++;
        } else if (strncmp(a, "--target", 8) == 0 && a[8] != '\0') {
            pre_target = a + 8;
            arg_idx++;
        } else if (strcmp(a, "--allow-live-root") == 0) {
            pre_allow_live = 1;
            arg_idx++;
        } else {
            break;
        }
    }

    if (arg_idx < argc && strcmp(argv[arg_idx], "--completion-script") == 0) {
        utility_tri_pkg_print_completion_script("arch-utils", stdout);
        return 0;
    }
    if (arg_idx < argc && strcmp(argv[arg_idx], "--complete-line") == 0) {
        utility_tri_cfg_t cfg;
        const char *cline = (arg_idx + 1 < argc) ? argv[arg_idx + 1] : getenv("COMP_LINE");
        const char *cpoint_s = getenv("COMP_POINT");
        size_t cpoint = cline ? strlen(cline) : 0U;
        if (cpoint_s && cpoint_s[0] != '\0') {
            cpoint = (size_t)strtoul(cpoint_s, NULL, 10);
        }
        if (pre_config) {
            (void)utility_tri_cfg_load_file(&cfg, pre_config);
        } else {
            (void)utility_tri_cfg_load_default(&cfg);
        }
        if (pre_root) {
            (void)utility_tri_cfg_set_kv(&cfg, "target_root", pre_root, NULL);
        }
        if (pre_target) {
            (void)utility_tri_cfg_set_target_spec(&cfg, pre_target, pre_root ? 0 : 1);
        }
        return (utility_tri_pkg_complete_line(
            &cfg, UTILITY_DISTRO_DEBIAN, UTILITY_COMPLETE_MODE_ARCHUTILS,
            cline, cpoint, 99, stdout
        ) == UTILITY_SUCCESS) ? 0 : 1;
    }

    if (arg_idx >= argc ||
        strcmp(argv[arg_idx], "-h") == 0 ||
        strcmp(argv[arg_idx], "--help") == 0 ||
        strcmp(argv[arg_idx], "--list") == 0) {
        printf("arch-utils: Layer 0 Pure C89 Universal Archive, Coreutils & Tri-Distro Package Engine\n\n");
        printf("Usage:\n");
        printf("  arch-utils [GLOBAL_OPTS] <deb-pkg|rpm-pkg|arch-pkg> [SUBCMD] [ARGS...]\n");
        printf("  arch-utils [--sysroot=<dir>] <utility> [ARGS...]\n");
        printf("  eval \"$(arch-utils --completion-script)\"\n\n");
        printf("Tri-Distro Package Engines:\n");
        printf("  deb-pkg   Debian/Ubuntu (.deb)    [Priority 1 - Active]\n");
        printf("  rpm-pkg   Fedora/RHEL (.rpm)      [Priority 2 - Active]\n");
        printf("  arch-pkg  Arch Linux (.pkg.tar.*) [Priority 3 - Active]\n\n");
        printf("Core Utilities & Applets:\n");
        printf("  ar tx | tar -xtzJvfC | gzip -dc | xz -dc | zstd -dc | mkdir -pm | rm -rRf | cp -arRpf | ln -sfn | chmod | chown -hH | touch -ctr | md5sum -c | sha256sum -c | readlink -fn\n\n");
        printf("Registered utilities & applets:\n");
        utility_nullmatter_print_applets();
        return 0;
    }

    if (parse_distro_token(argv[arg_idx], &distro, &distro_label)) {
        return run_tri_pkg_cli(
            "arch-utils",
            distro,
            distro_label,
            pre_config,
            pre_root,
            pre_target,
            pre_allow_live,
            argc - arg_idx - 1,
            argv + arg_idx + 1
        );
    }

    return utility_nullmatter_dispatch(&ctx, argv[arg_idx], argc - arg_idx, argv + arg_idx);
}
