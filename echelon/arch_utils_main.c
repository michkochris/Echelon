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

#define CLI_MAX_BATCH_PKGS 64

typedef struct {
    const utility_repo_paths_t *paths;
    utility_distro_id_t         distro;
    char                        names[CLI_MAX_BATCH_PKGS][UTILITY_PKG_NAME_MAX];
    char                        cur_vers[CLI_MAX_BATCH_PKGS][UTILITY_PKG_VER_MAX];
    char                        new_vers[CLI_MAX_BATCH_PKGS][UTILITY_PKG_VER_MAX];
    size_t                      count;
} cli_upgrade_scan_ctx_t;

static int cli_upgrade_scan_cb(const char *name, void *ctx) {
    cli_upgrade_scan_ctx_t *u = (cli_upgrade_scan_ctx_t *)ctx;
    utility_installed_record_t irec;
    utility_pkg_record_t prec;

    if (!u || !name || u->count >= CLI_MAX_BATCH_PKGS) {
        return 0;
    }
    if (utility_installed_pkg_lookup(u->paths->installed_pkg_bin, name, &irec) != UTILITY_SUCCESS) {
        return 0;
    }
    if (utility_pkginfo_lookup(u->paths->pkginfo_bin, name, &prec) != UTILITY_SUCCESS) {
        return 0;
    }
    if (utility_tri_vercmp(u->distro, irec.version, prec.version) < 0) {
        size_t nlen = strlen(name);
        size_t clen = strlen(irec.version);
        size_t plen = strlen(prec.version);
        if (nlen >= UTILITY_PKG_NAME_MAX) nlen = UTILITY_PKG_NAME_MAX - 1U;
        if (clen >= UTILITY_PKG_VER_MAX)  clen = UTILITY_PKG_VER_MAX - 1U;
        if (plen >= UTILITY_PKG_VER_MAX)  plen = UTILITY_PKG_VER_MAX - 1U;
        memcpy(u->names[u->count], name, nlen);
        u->names[u->count][nlen] = '\0';
        memcpy(u->cur_vers[u->count], irec.version, clen);
        u->cur_vers[u->count][clen] = '\0';
        memcpy(u->new_vers[u->count], prec.version, plen);
        u->new_vers[u->count][plen] = '\0';
        u->count++;
    }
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
    printf("  --dry-run                   Preview --upgrade transaction without installing\n");
    printf("  --allow-live-root           Permit live '/' writes (also requires %s=1)\n\n",
           UTILITY_LIVE_ROOT_ENV_VAR);
    printf("Subcommands:\n");
    printf("  --update | update [file]    Sync remote repo index (or index local Packages / primary.xml)\n");
    printf("  --sync   | sync             Import host installed packages into target root binary DB\n");
    printf("  --install | -i <pkg...>     Batch verify & install one or more local files or repo packages\n");
    printf("  --upgrade [--dry-run]       Compare installed DB against repo index and upgrade outdated pkgs\n");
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
    int dry_run = 0;
    const char *subcmd = NULL;
    const char *pos_args[CLI_MAX_BATCH_PKGS];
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
        } else if (strcmp(a, "--dry-run") == 0) {
            dry_run = 1;
        } else if (!subcmd) {
            subcmd = a;
        } else if (pos_count < CLI_MAX_BATCH_PKGS) {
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

    if (strcmp(subcmd, "--upgrade") == 0 || strcmp(subcmd, "upgrade") == 0) {
        cli_upgrade_scan_ctx_t *uctx;
        size_t matches = 0;
        size_t k;
        char stage_buf[128];

        uctx = (cli_upgrade_scan_ctx_t *)calloc(1U, sizeof(*uctx));
        if (!uctx) {
            return 1;
        }
        uctx->paths = &paths;
        uctx->distro = distro;

        utility_ui_print_batch_header(&theme, stdout, distro_label,
                                      dry_run ? "upgrade dry-run" : "batch upgrade",
                                      cfg.target_root);
        utility_ui_print_batch_stage(&theme, stdout, "Scanning installed DB against repo index ...");
        (void)utility_ac_query(paths.installed_autocomplete_bin, "", 50000U,
                               cli_upgrade_scan_cb, uctx, &matches);

        if (uctx->count == 0U) {
            utility_ui_print_batch_complete(&theme, stdout, 0U, 0U);
            free(uctx);
            return 0;
        }

        for (k = 0U; k < uctx->count; k++) {
            utility_ui_print_batch_row(&theme, stdout, uctx->names[k],
                                       uctx->cur_vers[k], uctx->new_vers[k], "UPGRADE");
        }
        if (dry_run) {
            sprintf(stage_buf, "Dry-run complete: %lu upgrade(s) available.",
                    (unsigned long)uctx->count);
            utility_ui_print_batch_stage(&theme, stdout, stage_buf);
            free(uctx);
            return 0;
        }

        /* Execute batch upgrade via download + install pipeline */
        {
            const char *names[CLI_MAX_BATCH_PKGS];
            utility_dl_job_t *jobs = (utility_dl_job_t *)calloc(uctx->count, sizeof(utility_dl_job_t));
            char (*url_bufs)[UTILITY_CFG_URL_MAX] = (char (*)[UTILITY_CFG_URL_MAX])calloc(uctx->count, UTILITY_CFG_URL_MAX);
            char (*dest_bufs)[UTILITY_CFG_PATH_MAX] = (char (*)[UTILITY_CFG_PATH_MAX])calloc(uctx->count, UTILITY_CFG_PATH_MAX);
            char (*sha_bufs)[65] = (char (*)[65])calloc(uctx->count, 65U);
            size_t job_count = 0U;
            uint32_t ok_cnt = 0U;
            uint32_t err_cnt = 0U;

            if (!jobs || !url_bufs || !dest_bufs || !sha_bufs) {
                free(jobs); free(url_bufs); free(dest_bufs); free(sha_bufs); free(uctx);
                return 1;
            }
            for (k = 0U; k < uctx->count; k++) {
                names[k] = uctx->names[k];
            }
            rc = ops->build_download_jobs(&cfg, names, uctx->count, jobs, url_bufs, dest_bufs, sha_bufs, &job_count);
            if (rc != UTILITY_SUCCESS || job_count == 0U) {
                uint32_t ucnt = (uint32_t)uctx->count;
                free(jobs); free(url_bufs); free(dest_bufs); free(sha_bufs); free(uctx);
                utility_ui_print_batch_complete(&theme, stdout, 0U, ucnt);
                return 1;
            }
            sprintf(stage_buf, "Fetching %lu package(s) ...", (unsigned long)job_count);
            utility_ui_print_batch_stage(&theme, stdout, stage_buf);
            rc = utility_repo_download_multiple(&cfg, jobs, job_count, NULL, NULL);
            if (rc != UTILITY_SUCCESS) {
                free(jobs); free(url_bufs); free(dest_bufs); free(sha_bufs); free(uctx);
                utility_ui_print_batch_complete(&theme, stdout, 0U, (uint32_t)job_count);
                return 1;
            }
            utility_ui_print_batch_stage(&theme, stdout, "Verifying SHA-256 / signatures ...");
            utility_ui_print_batch_stage(&theme, stdout, "Extracting to target root ...");
            for (k = 0U; k < job_count; k++) {
                rc = ops->install_primitive(&cfg, dest_bufs[k],
                                            sha_bufs[k][0] ? sha_bufs[k] : NULL, cfg.arch);
                if (rc == UTILITY_SUCCESS) ok_cnt++; else err_cnt++;
            }
            utility_ui_print_batch_stage(&theme, stdout, "Updating isolated installed_pkg.bin ...");
            utility_ui_print_batch_complete(&theme, stdout, ok_cnt, err_cnt);
            free(jobs); free(url_bufs); free(dest_bufs); free(sha_bufs); free(uctx);
            return (err_cnt == 0U) ? 0 : 1;
        }
    }

    if (strcmp(subcmd, "--install") == 0 || strcmp(subcmd, "install") == 0 ||
        strcmp(subcmd, "-i") == 0) {
        int is_local[CLI_MAX_BATCH_PKGS];
        int skip_item[CLI_MAX_BATCH_PKGS];
        const char *remote_names[CLI_MAX_BATCH_PKGS];
        size_t remote_count = 0U;
        size_t local_count = 0U;
        uint32_t ok_cnt = 0U;
        uint32_t err_cnt = 0U;
        char stage_buf[128];
        int k;

        if (pos_count < 1) {
            fprintf(stderr, "%s Usage: arch-utils %s --install <pkg_or_file> [pkg2 ...]\n",
                    theme.banner_prefix, distro_label);
            return 1;
        }

        utility_ui_print_batch_header(&theme, stdout, distro_label, "batch install", cfg.target_root);
        sprintf(stage_buf, "Resolving batch (%d requested) ...", pos_count);
        utility_ui_print_batch_stage(&theme, stdout, stage_buf);

        /* Phase 1: Resolve all requested items and classify INSTALL / UPGRADE / DOWNGRADE / SAME */
        for (k = 0; k < pos_count; k++) {
            struct stat st;
            is_local[k] = 0;
            skip_item[k] = 0;
            if (stat(pos_args[k], &st) == 0 && S_ISREG(st.st_mode)) {
                is_local[k] = 1;
                local_count++;
                utility_ui_print_batch_row(&theme, stdout, base_name(pos_args[k]),
                                           "(local)", "(file)", "INSTALL");
            } else {
                utility_pkg_record_t prec;
                utility_installed_record_t irec;
                const char *cur_v = "(none)";
                const char *act = "INSTALL";

                rc = utility_pkginfo_lookup(paths.pkginfo_bin, pos_args[k], &prec);
                if (rc != UTILITY_SUCCESS) {
                    fprintf(stderr, "%s Error: package '%s' not found in %s (code %d)\n",
                            theme.banner_prefix, pos_args[k], paths.pkginfo_bin, (int)rc);
                    return 1;
                }
                if (utility_installed_pkg_lookup(paths.installed_pkg_bin, pos_args[k], &irec) == UTILITY_SUCCESS) {
                    int cmp = utility_tri_vercmp(distro, irec.version, prec.version);
                    cur_v = irec.version;
                    if (cmp < 0) {
                        act = "UPGRADE";
                    } else if (cmp > 0) {
                        act = "DOWNGRADE";
                    } else {
                        act = "SAME";
                        skip_item[k] = 1; /* Skip [SAME] during download & extraction */
                    }
                }
                utility_ui_print_batch_row(&theme, stdout, pos_args[k], cur_v, prec.version, act);
                if (!skip_item[k]) {
                    remote_names[remote_count++] = pos_args[k];
                }
            }
        }

        /* Phase 2: Batch-fetch all non-[SAME] remote packages in one pass */
        if (remote_count > 0U) {
            utility_dl_job_t *jobs = (utility_dl_job_t *)calloc(remote_count, sizeof(utility_dl_job_t));
            char (*url_bufs)[UTILITY_CFG_URL_MAX] = (char (*)[UTILITY_CFG_URL_MAX])calloc(remote_count, UTILITY_CFG_URL_MAX);
            char (*dest_bufs)[UTILITY_CFG_PATH_MAX] = (char (*)[UTILITY_CFG_PATH_MAX])calloc(remote_count, UTILITY_CFG_PATH_MAX);
            char (*sha_bufs)[65] = (char (*)[65])calloc(remote_count, 65U);
            size_t job_count = 0U;
            size_t j;

            if (!jobs || !url_bufs || !dest_bufs || !sha_bufs) {
                free(jobs); free(url_bufs); free(dest_bufs); free(sha_bufs);
                return 1;
            }
            rc = ops->build_download_jobs(&cfg, remote_names, remote_count,
                                          jobs, url_bufs, dest_bufs, sha_bufs, &job_count);
            if (rc != UTILITY_SUCCESS || job_count == 0U) {
                fprintf(stderr, "%s Error: failed to build download jobs (code %d)\n",
                        theme.banner_prefix, (int)rc);
                free(jobs); free(url_bufs); free(dest_bufs); free(sha_bufs);
                return 1;
            }
            sprintf(stage_buf, "Fetching %lu package(s) ...", (unsigned long)job_count);
            utility_ui_print_batch_stage(&theme, stdout, stage_buf);
            rc = utility_repo_download_multiple(&cfg, jobs, job_count, NULL, NULL);
            if (rc != UTILITY_SUCCESS) {
                fprintf(stderr, "%s Error: batch download failed (code %d)\n",
                        theme.banner_prefix, (int)rc);
                free(jobs); free(url_bufs); free(dest_bufs); free(sha_bufs);
                return 1;
            }
            utility_ui_print_batch_stage(&theme, stdout, "Verifying SHA-256 / signatures ...");
            utility_ui_print_batch_stage(&theme, stdout, "Extracting to target root ...");
            for (j = 0U; j < job_count; j++) {
                rc = ops->install_primitive(&cfg, dest_bufs[j],
                                            sha_bufs[j][0] ? sha_bufs[j] : NULL, cfg.arch);
                if (rc == UTILITY_SUCCESS) {
                    ok_cnt++;
                } else {
                    fprintf(stderr, "%s Error: install failed for '%s' (code %d)\n",
                            theme.banner_prefix, dest_bufs[j], (int)rc);
                    err_cnt++;
                }
            }
            free(jobs); free(url_bufs); free(dest_bufs); free(sha_bufs);
        }

        /* Phase 3: Verify & extract any local package files in the batch */
        if (local_count > 0U) {
            if (remote_count == 0U) {
                utility_ui_print_batch_stage(&theme, stdout, "Verifying SHA-256 / signatures ...");
                utility_ui_print_batch_stage(&theme, stdout, "Extracting to target root ...");
            }
            for (k = 0; k < pos_count; k++) {
                if (!is_local[k] || skip_item[k]) continue;
                rc = ops->install_primitive(&cfg, pos_args[k], NULL, cfg.arch);
                if (rc == UTILITY_SUCCESS) {
                    ok_cnt++;
                } else {
                    fprintf(stderr, "%s Error: install failed for '%s' (code %d)\n",
                            theme.banner_prefix, pos_args[k], (int)rc);
                    err_cnt++;
                }
            }
        }

        if (ok_cnt > 0U) {
            utility_ui_print_batch_stage(&theme, stdout, "Updating isolated installed_pkg.bin ...");
        }
        utility_ui_print_batch_complete(&theme, stdout, ok_cnt, err_cnt);
        return (err_cnt == 0U) ? 0 : 1;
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
