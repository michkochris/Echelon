/******************************************************************************
- Filename:    test_layer0.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Standalone Layer 0 arch-utils C89 Verification Suite
               (Steps 1-6: Config Inheritance, Live-Root Latch, State Core,
                Streaming Sinks, HTTP/1.1 FSM, Multithreaded POSIX Net + Tier 3
                VTable Seam, Debian Binary Store, Zero-Disk-Touch Gate 4 ELF
                Cross-Arch Shield, and RPM/ALPM Stubs).
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_config.h"
#include "utility_state.h"
#include "utility_stream.h"
#include "utility_http_fsm.h"
#include "utility_net.h"
#include "utility_h2.h"
#include "utility_h3.h"
#include "utility_tri_pkg.h"
#include "utility_digestion.h"
#include "utility_deflate.h"
#include "utility_xz.h"
#include "utility_zstd.h"
#include "utility_fluxmatter.h"
#include "utility_rawmatter.h"

#undef NDEBUG
#include <assert.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>

/* --- Minimal Pure-C89 Synthetic .deb Builder (ar + ustar, zero shellouts) --- */

static void ustar_write_octal(char *dst, size_t width, unsigned long val) {
    size_t i;
    memset(dst, '0', width - 1);
    dst[width - 1] = '\0';
    i = width - 1;
    while (i > 0) {
        i--;
        dst[i] = (char)('0' + (val & 7UL));
        val >>= 3;
    }
}

static size_t append_ustar_entry(
    unsigned char *out,
    size_t out_pos,
    const char *name,
    const void *payload,
    size_t payload_len
) {
    unsigned char hdr[512];
    unsigned int sum = 0;
    size_t i;
    size_t pad;

    memset(hdr, 0, sizeof(hdr));
    strncpy((char *)hdr, name, 99);
    ustar_write_octal((char *)(hdr + 100), 8, 0755UL);
    ustar_write_octal((char *)(hdr + 108), 8, 0UL);
    ustar_write_octal((char *)(hdr + 116), 8, 0UL);
    ustar_write_octal((char *)(hdr + 124), 12, (unsigned long)payload_len);
    ustar_write_octal((char *)(hdr + 136), 12, 1700000000UL);
    memset(hdr + 148, ' ', 8);
    hdr[156] = '0'; /* REGTYPE */
    memcpy(hdr + 257, "ustar", 6);
    hdr[263] = '0';
    hdr[264] = '0';

    for (i = 0; i < 512; i++) {
        sum += (unsigned int)hdr[i];
    }
    ustar_write_octal((char *)(hdr + 148), 7, (unsigned long)sum);
    hdr[155] = ' ';

    memcpy(out + out_pos, hdr, 512);
    out_pos += 512;
    if (payload_len > 0) {
        memcpy(out + out_pos, payload, payload_len);
        out_pos += payload_len;
        pad = (512 - (payload_len % 512)) % 512;
        if (pad > 0) {
            memset(out + out_pos, 0, pad);
            out_pos += pad;
        }
    }
    return out_pos;
}

static size_t finish_ustar(unsigned char *out, size_t out_pos) {
    memset(out + out_pos, 0, 1024);
    return out_pos + 1024;
}

static void write_ar_member(FILE *fp, const char *name, const void *data, size_t len) {
    char hdr[61];
    sprintf(hdr, "%-16s%-12lu%-6u%-6u%-8o%-10lu`\n",
            name, 1700000000UL, 0U, 0U, 0100644U, (unsigned long)len);
    fwrite(hdr, 1, 60, fp);
    fwrite(data, 1, len, fp);
    if (len & 1U) {
        fputc('\n', fp);
    }
}

static void build_synthetic_deb(
    const char *deb_path,
    const char *control_text,
    const char *data_entry_path,
    const unsigned char *data_payload,
    size_t data_len
) {
    unsigned char ctrl_tar[4096];
    unsigned char data_tar[4096];
    size_t ctrl_len = 0;
    size_t dtar_len = 0;
    const char *deb_ver = "2.0\n";
    FILE *fp;

    ctrl_len = append_ustar_entry(ctrl_tar, 0, "./control", control_text, strlen(control_text));
    ctrl_len = finish_ustar(ctrl_tar, ctrl_len);

    dtar_len = append_ustar_entry(data_tar, 0, data_entry_path, data_payload, data_len);
    dtar_len = finish_ustar(data_tar, dtar_len);

    fp = fopen(deb_path, "wb");
    assert(fp != NULL);
    fwrite("!<arch>\n", 1, 8, fp);
    write_ar_member(fp, "debian-binary", deb_ver, strlen(deb_ver));
    write_ar_member(fp, "control.tar", ctrl_tar, ctrl_len);
    write_ar_member(fp, "data.tar", data_tar, dtar_len);
    fclose(fp);
}

static void make_elf64_le_hdr(unsigned char out[64], unsigned short e_machine) {
    memset(out, 0, 64);
    out[0] = 0x7FU;
    out[1] = 'E';
    out[2] = 'L';
    out[3] = 'F';
    out[4] = 2U; /* ELFCLASS64 */
    out[5] = 1U; /* ELFDATA2LSB */
    out[6] = 1U; /* EV_CURRENT */
    out[16] = 2U; /* ET_EXEC */
    out[18] = (unsigned char)(e_machine & 0xFFU);
    out[19] = (unsigned char)((e_machine >> 8) & 0xFFU);
}

/* --- Minimal Pure-C89 Synthetic SVR4 newc CPIO & .rpm Builder (zero shellouts) --- */

static void rpm_put_be32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)((v >> 24) & 0xFFU);
    p[1] = (unsigned char)((v >> 16) & 0xFFU);
    p[2] = (unsigned char)((v >> 8) & 0xFFU);
    p[3] = (unsigned char)(v & 0xFFU);
}

static size_t append_cpio_newc_entry(
    unsigned char *out,
    size_t out_pos,
    const char *name,
    uint32_t ino,
    uint32_t mode,
    uint32_t nlink,
    const void *payload,
    size_t payload_len
) {
    size_t namesize = strlen(name) + 1U;
    size_t pad;
    char hdr[112];

    sprintf(hdr,
        "070701%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X",
        (unsigned int)ino,
        (unsigned int)mode,
        0U,
        0U,
        (unsigned int)nlink,
        1700000000U,
        (unsigned int)payload_len,
        3U,
        1U,
        0U,
        0U,
        (unsigned int)namesize,
        0U);

    memcpy(out + out_pos, hdr, 110U);
    out_pos += 110U;
    memcpy(out + out_pos, name, namesize);
    out_pos += namesize;
    pad = (4U - ((110U + namesize) & 3U)) & 3U;
    if (pad > 0U) {
        memset(out + out_pos, 0, pad);
        out_pos += pad;
    }
    if (payload_len > 0U && payload != NULL) {
        memcpy(out + out_pos, payload, payload_len);
        out_pos += payload_len;
        pad = (4U - (payload_len & 3U)) & 3U;
        if (pad > 0U) {
            memset(out + out_pos, 0, pad);
            out_pos += pad;
        }
    }
    return out_pos;
}

static size_t finish_cpio_newc(unsigned char *out, size_t out_pos) {
    return append_cpio_newc_entry(out, out_pos, "TRAILER!!!", 0U, 0U, 1U, NULL, 0U);
}

static size_t compress_gzip_mem(
    const unsigned char *in_buf,
    size_t in_len,
    unsigned char *out_buf,
    size_t out_cap
) {
    utility_deflate_t *def = (utility_deflate_t *)malloc(sizeof(*def));
    size_t in_off = 0U;
    size_t out_len = 0U;
    assert(def != NULL);
    utility_deflate_init(def, UTILITY_DEFLATE_MODE_GZIP);
    for (;;) {
        size_t iu = 0U, ou = 0U;
        int fin = (in_off >= in_len) ? 1 : 0;
        size_t chunk = (in_len - in_off > 4096U) ? 4096U : (in_len - in_off);
        utility_deflate_status_t st = utility_deflate_step(
            def, in_buf + in_off, chunk, &iu,
            out_buf + out_len, out_cap - out_len, &ou, fin);
        in_off += iu;
        out_len += ou;
        if (st == UTILITY_DEFLATE_STREAM_END) break;
        assert(st == UTILITY_DEFLATE_NEED_INPUT || st == UTILITY_DEFLATE_OUT_FULL || st == UTILITY_DEFLATE_OK);
    }
    free(def);
    return out_len;
}

static size_t compress_zstd_mem(
    const unsigned char *in_buf,
    size_t in_len,
    unsigned char *out_buf,
    size_t out_cap
) {
    utility_zstd_enc_t *enc = (utility_zstd_enc_t *)malloc(sizeof(*enc));
    size_t in_off = 0U;
    size_t out_len = 0U;
    assert(enc != NULL);
    utility_zstd_enc_init(enc);
    for (;;) {
        size_t iu = 0U, ou = 0U;
        int fin = (in_off >= in_len) ? 1 : 0;
        size_t chunk = (in_len - in_off > 4096U) ? 4096U : (in_len - in_off);
        utility_zstd_status_t st = utility_zstd_enc_step(
            enc, in_buf + in_off, chunk, &iu,
            out_buf + out_len, out_cap - out_len, &ou, fin);
        in_off += iu;
        out_len += ou;
        if (st == UTILITY_ZSTD_STREAM_END) break;
        assert(st == UTILITY_ZSTD_NEED_INPUT || st == UTILITY_ZSTD_OUT_FULL || st == UTILITY_ZSTD_OK);
    }
    free(enc);
    return out_len;
}

static void write_synthetic_rpm(
    const char *rpm_path,
    const char *name,
    const char *version,
    const char *release,
    const char *arch,
    const unsigned char *cpio_buf,
    size_t cpio_len,
    int use_zstd,
    int omit_compressor_tag,
    uint32_t sig_store_bytes
) {
    unsigned char lead[96];
    unsigned char sig_intro[16];
    unsigned char sig_idx[16];
    unsigned char *sig_store;
    unsigned char hdr_intro[16];
    unsigned char hdr_idx[7 * 16];
    unsigned char hdr_store[1024];
    unsigned char *comp_buf;
    size_t comp_len;
    size_t sig_pad;
    uint32_t idx_cnt = 0U;
    uint32_t store_pos = 0U;
    uint32_t tags[7];
    const char *vals[7];
    uint32_t i;
    FILE *fp;

    memset(lead, 0, sizeof(lead));
    lead[0] = 0xEDU;
    lead[1] = 0xABU;
    lead[2] = 0xEEU;
    lead[3] = 0xDBU;
    lead[4] = 3U;
    lead[5] = 0U;
    lead[7] = 0U;
    lead[9] = 1U;
    strncpy((char *)(lead + 10), name, 65U);
    lead[77] = 1U;
    lead[79] = 5U;

    if (sig_store_bytes < 16U) sig_store_bytes = 16U;
    sig_store = (unsigned char *)calloc(1U, sig_store_bytes);
    assert(sig_store != NULL);
    memset(sig_store, 0xA5, sig_store_bytes);

    sig_intro[0] = 0x8EU;
    sig_intro[1] = 0xADU;
    sig_intro[2] = 0xE8U;
    sig_intro[3] = 0x01U;
    memset(sig_intro + 4, 0, 4);
    rpm_put_be32(sig_intro + 8, 1U);
    rpm_put_be32(sig_intro + 12, sig_store_bytes);

    /* Tag 1002 = RPMSIGTAG_PGP, type 7 = BIN */
    rpm_put_be32(sig_idx + 0, 1002U);
    rpm_put_be32(sig_idx + 4, 7U);
    rpm_put_be32(sig_idx + 8, 0U);
    rpm_put_be32(sig_idx + 12, sig_store_bytes);
    sig_pad = (8U - (sig_store_bytes & 7U)) & 7U;

    tags[idx_cnt] = 1000U; vals[idx_cnt++] = name;
    tags[idx_cnt] = 1001U; vals[idx_cnt++] = version;
    tags[idx_cnt] = 1002U; vals[idx_cnt++] = release;
    tags[idx_cnt] = 1022U; vals[idx_cnt++] = arch;
    tags[idx_cnt] = 1124U; vals[idx_cnt++] = "cpio";
    if (!omit_compressor_tag) {
        tags[idx_cnt] = 1125U;
        vals[idx_cnt++] = use_zstd ? "zstd" : "gzip";
    }

    memset(hdr_store, 0, sizeof(hdr_store));
    for (i = 0U; i < idx_cnt; i++) {
        size_t slen = strlen(vals[i]) + 1U;
        rpm_put_be32(hdr_idx + i * 16U + 0U, tags[i]);
        rpm_put_be32(hdr_idx + i * 16U + 4U, 6U); /* RPM_STRING_TYPE */
        rpm_put_be32(hdr_idx + i * 16U + 8U, store_pos);
        rpm_put_be32(hdr_idx + i * 16U + 12U, 1U);
        memcpy(hdr_store + store_pos, vals[i], slen);
        store_pos += (uint32_t)slen;
    }

    hdr_intro[0] = 0x8EU;
    hdr_intro[1] = 0xADU;
    hdr_intro[2] = 0xE8U;
    hdr_intro[3] = 0x01U;
    memset(hdr_intro + 4, 0, 4);
    rpm_put_be32(hdr_intro + 8, idx_cnt);
    rpm_put_be32(hdr_intro + 12, store_pos);

    comp_buf = (unsigned char *)malloc(cpio_len + 4096U);
    assert(comp_buf != NULL);
    if (use_zstd) {
        comp_len = compress_zstd_mem(cpio_buf, cpio_len, comp_buf, cpio_len + 4096U);
    } else {
        comp_len = compress_gzip_mem(cpio_buf, cpio_len, comp_buf, cpio_len + 4096U);
    }
    assert(comp_len > 8U);

    fp = fopen(rpm_path, "wb");
    assert(fp != NULL);
    fwrite(lead, 1U, sizeof(lead), fp);
    fwrite(sig_intro, 1U, sizeof(sig_intro), fp);
    fwrite(sig_idx, 1U, sizeof(sig_idx), fp);
    fwrite(sig_store, 1U, sig_store_bytes, fp);
    if (sig_pad > 0U) {
        unsigned char zpad[8];
        memset(zpad, 0, sizeof(zpad));
        fwrite(zpad, 1U, sig_pad, fp);
    }
    fwrite(hdr_intro, 1U, sizeof(hdr_intro), fp);
    fwrite(hdr_idx, 1U, (size_t)idx_cnt * 16U, fp);
    fwrite(hdr_store, 1U, store_pos, fp);
    fwrite(comp_buf, 1U, comp_len, fp);
    fclose(fp);

    free(sig_store);
    free(comp_buf);
}

typedef struct {
    int listen_fd;
    const unsigned char *primary_gz;
    size_t primary_gz_len;
} rpm_repo_srv_t;

static void *rpm_repo_loopback_worker(void *arg) {
    rpm_repo_srv_t *srv = (rpm_repo_srv_t *)arg;
    int i;
    static const char repomd_xml[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<repomd xmlns=\"http://linux.duke.edu/metadata/repo\">\n"
        "  <data type=\"primary\">\n"
        "    <checksum type=\"sha256\">0000000000000000000000000000000000000000000000000000000000000000</checksum>\n"
        "    <location href=\"repodata/test-primary.xml.gz\"/>\n"
        "  </data>\n"
        "  <data type=\"filelists\">\n"
        "    <checksum type=\"sha256\">1111111111111111111111111111111111111111111111111111111111111111</checksum>\n"
        "    <location href=\"repodata/test-filelists.xml.gz\"/>\n"
        "  </data>\n"
        "</repomd>\n";

    for (i = 0; i < 2; i++) {
        int cfd = accept(srv->listen_fd, NULL, NULL);
        char req_buf[1024];
        ssize_t n;
        if (cfd < 0) break;
        n = recv(cfd, req_buf, sizeof(req_buf) - 1U, 0);
        if (n > 0) {
            char hdr[256];
            req_buf[n] = '\0';
            if (strstr(req_buf, "repomd.xml") != NULL) {
                sprintf(hdr,
                    "HTTP/1.1 200 OK\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
                    (unsigned long)strlen(repomd_xml));
                (void)send(cfd, hdr, strlen(hdr), 0);
                (void)send(cfd, repomd_xml, strlen(repomd_xml), 0);
            } else {
                sprintf(hdr,
                    "HTTP/1.1 200 OK\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
                    (unsigned long)srv->primary_gz_len);
                (void)send(cfd, hdr, strlen(hdr), 0);
                (void)send(cfd, srv->primary_gz, srv->primary_gz_len, 0);
            }
        }
        close(cfd);
    }
    return NULL;
}

typedef struct {
    int sig_calls;
    int saw_pgp;
    uint32_t last_sig_aligned;
    int policy_calls;
    int repodata_calls;
    char last_repodata_type[64];
} rpm_hook_obs_t;

static utility_error_t on_test_rpm_sig(
    const char *rpm_path,
    const utility_rpm_sig_info_t *info,
    void *ctx
) {
    rpm_hook_obs_t *obs = (rpm_hook_obs_t *)ctx;
    (void)rpm_path;
    if (obs && info) {
        obs->sig_calls++;
        obs->saw_pgp = info->has_pgp_sig;
        obs->last_sig_aligned = info->sig_aligned_size;
    }
    return UTILITY_SUCCESS;
}

static utility_error_t on_test_rpm_policy(
    const char *pkg_name,
    const char *stage,
    const char *detail,
    void *ctx
) {
    rpm_hook_obs_t *obs = (rpm_hook_obs_t *)ctx;
    (void)pkg_name;
    (void)stage;
    (void)detail;
    if (obs) obs->policy_calls++;
    return UTILITY_SUCCESS;
}

static utility_error_t on_test_rpm_repodata(
    const char *data_type,
    const char *href,
    const char *checksum,
    void *ctx
) {
    rpm_hook_obs_t *obs = (rpm_hook_obs_t *)ctx;
    (void)href;
    (void)checksum;
    if (obs && data_type) {
        obs->repodata_calls++;
        strncpy(obs->last_repodata_type, data_type, sizeof(obs->last_repodata_type) - 1U);
        obs->last_repodata_type[sizeof(obs->last_repodata_type) - 1U] = '\0';
    }
    return UTILITY_SUCCESS;
}

typedef struct {
    int listen_fd;
    const unsigned char *db_gz;
    size_t db_gz_len;
} alpm_repo_srv_t;

static void *alpm_repo_loopback_worker(void *arg) {
    alpm_repo_srv_t *srv = (alpm_repo_srv_t *)arg;
    int cfd = accept(srv->listen_fd, NULL, NULL);
    char req_buf[1024];
    ssize_t n;
    if (cfd >= 0) {
        n = recv(cfd, req_buf, sizeof(req_buf) - 1U, 0);
        if (n > 0) {
            char hdr[256];
            sprintf(hdr,
                "HTTP/1.1 200 OK\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
                (unsigned long)srv->db_gz_len);
            (void)send(cfd, hdr, strlen(hdr), 0);
            (void)send(cfd, srv->db_gz, srv->db_gz_len, 0);
        }
        close(cfd);
    }
    return NULL;
}

typedef struct {
    int sig_calls;
    int policy_calls;
    int db_calls;
} alpm_hook_obs_t;

static utility_error_t on_test_alpm_sig(
    const char *pkg_path,
    const char *pkg_name,
    const char *pkg_ver,
    void *ctx
) {
    alpm_hook_obs_t *obs = (alpm_hook_obs_t *)ctx;
    (void)pkg_path;
    (void)pkg_name;
    (void)pkg_ver;
    if (obs) obs->sig_calls++;
    return UTILITY_SUCCESS;
}

static utility_error_t on_test_alpm_policy(
    const char *pkg_name,
    const char *stage,
    const char *detail,
    void *ctx
) {
    alpm_hook_obs_t *obs = (alpm_hook_obs_t *)ctx;
    (void)pkg_name;
    (void)stage;
    (void)detail;
    if (obs) obs->policy_calls++;
    return UTILITY_SUCCESS;
}

static utility_error_t on_test_alpm_db(
    const char *repo_name,
    const char *entry_name,
    const char *pkg_ver,
    void *ctx
) {
    alpm_hook_obs_t *obs = (alpm_hook_obs_t *)ctx;
    (void)repo_name;
    (void)entry_name;
    (void)pkg_ver;
    if (obs) obs->db_calls++;
    return UTILITY_SUCCESS;
}

static void build_synthetic_alpm_pkg(
    const char *pkg_path,
    const char *pkginfo_txt,
    const char *payload_path,
    const unsigned char *payload_bytes,
    size_t payload_len,
    const char *ld_path,
    const unsigned char *ld_bytes,
    size_t ld_len,
    int use_zstd
) {
    unsigned char *tar_buf = (unsigned char *)malloc(32768U);
    unsigned char *comp_buf = (unsigned char *)malloc(32768U);
    unsigned char mtree_gz[512];
    size_t mtree_gz_len;
    size_t tlen = 0U;
    size_t clen;
    const char *buildinfo_txt = "format = 2\nbuildtool = crackpkg\n";
    const char *mtree_txt = "#mtree\n/set type=file uid=0 gid=0 mode=644\n./.PKGINFO mode=644\n";
    const char *install_txt = "post_install() { :; }\n";
    FILE *fp;

    assert(tar_buf != NULL && comp_buf != NULL);
    mtree_gz_len = compress_gzip_mem((const unsigned char *)mtree_txt, strlen(mtree_txt), mtree_gz, sizeof(mtree_gz));
    assert(mtree_gz_len > 10U);

    /* Dot-metadata entries FIRST in USTAR (matching upstream pacman) */
    tlen = append_ustar_entry(tar_buf, tlen, ".PKGINFO", pkginfo_txt, strlen(pkginfo_txt));
    tlen = append_ustar_entry(tar_buf, tlen, ".BUILDINFO", buildinfo_txt, strlen(buildinfo_txt));
    tlen = append_ustar_entry(tar_buf, tlen, ".MTREE", mtree_gz, mtree_gz_len);
    tlen = append_ustar_entry(tar_buf, tlen, ".INSTALL", install_txt, strlen(install_txt));
    tlen = append_ustar_entry(tar_buf, tlen, payload_path, payload_bytes, payload_len);
    if (ld_path && ld_bytes && ld_len > 0U) {
        tlen = append_ustar_entry(tar_buf, tlen, ld_path, ld_bytes, ld_len);
    }
    tlen = finish_ustar(tar_buf, tlen);

    if (use_zstd) {
        clen = compress_zstd_mem(tar_buf, tlen, comp_buf, 32768U);
    } else {
        clen = compress_gzip_mem(tar_buf, tlen, comp_buf, 32768U);
    }
    assert(clen > 10U);

    fp = fopen(pkg_path, "wb");
    assert(fp != NULL);
    fwrite(comp_buf, 1U, clen, fp);
    fclose(fp);

    free(tar_buf);
    free(comp_buf);
}

/* --- Test Helpers --- */

typedef struct {
    int extra_count;
} overlay_ctx_t;

static int on_overlay_extra(const char *k, const char *v, void *ctx) {
    overlay_ctx_t *oc = (overlay_ctx_t *)ctx;
    (void)k;
    (void)v;
    if (oc) oc->extra_count++;
    return 0;
}

static int g_tier3_calls = 0;

static utility_error_t mock_tier3_execute(
    utility_net_session_t *session,
    const utility_net_req_t *req,
    utility_net_resp_t *resp
) {
    const char *msg = "tier3-h2-ok";
    (void)session;
    g_tier3_calls++;
    if (req->body_sink) {
        req->body_sink(msg, strlen(msg), req->body_sink_ctx);
        utility_sink_flush(req->body_sink, req->body_sink_ctx);
    }
    if (resp) {
        resp->status_code = 200;
        resp->negotiated_proto = UTILITY_PROTO_HTTP2;
        resp->bytes_received = (uint64_t)strlen(msg);
        resp->error = UTILITY_SUCCESS;
    }
    return UTILITY_SUCCESS;
}

static const utility_net_driver_t g_mock_tier3_driver = {
    "omni_horizon_tier3_mock",
    1, 1, 1,
    mock_tier3_execute,
    NULL
};

typedef struct {
    int listen_fd;
    int max_conns;
} loopback_srv_t;

static void *loopback_worker(void *arg) {
    loopback_srv_t *srv = (loopback_srv_t *)arg;
    int i;
    static const char *const stanzas[3] = {
        "Package: busybox\n"
        "Version: 1.36.1-1\n"
        "Architecture: amd64\n"
        "Filename: pool/main/b/busybox/busybox_1.36.1_amd64.deb\n"
        "Size: 11\n"
        "SHA256: afa27b44d43b02a9fea41d13cedc2e4016cfcf87c5dbf990e593669aa8ce286d\n\n",
        "Package: bash\n"
        "Version: 5.2-2\n"
        "Architecture: amd64\n"
        "Filename: pool/main/b/bash/bash_5.2_amd64.deb\n"
        "Size: 11\n"
        "SHA256: afa27b44d43b02a9fea41d13cedc2e4016cfcf87c5dbf990e593669aa8ce286d\n\n",
        "Package: zlib1g\n"
        "Version: 1.3.1-1\n"
        "Architecture: amd64\n"
        "Filename: pool/main/z/zlib/zlib1g_1.3.1_amd64.deb\n"
        "Size: 11\n"
        "SHA256: afa27b44d43b02a9fea41d13cedc2e4016cfcf87c5dbf990e593669aa8ce286d\n\n"
    };

    for (i = 0; i < srv->max_conns; i++) {
        int cfd = accept(srv->listen_fd, NULL, NULL);
        char req_buf[1024];
        ssize_t n;
        if (cfd < 0) break;
        n = recv(cfd, req_buf, sizeof(req_buf) - 1, 0);
        if (n > 0) {
            req_buf[n] = '\0';
            if (strstr(req_buf, "/dists/") != NULL) {
                char hdr[256];
                size_t total = strlen(stanzas[0]) + strlen(stanzas[1]) + strlen(stanzas[2]);
                int s;
                sprintf(hdr,
                    "HTTP/1.1 200 OK\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
                    (unsigned long)total);
                (void)send(cfd, hdr, strlen(hdr), 0);
                for (s = 0; s < 3; s++) {
                    (void)send(cfd, stanzas[s], strlen(stanzas[s]), 0);
                }
            } else {
                const char *chunked =
                    "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
                    "5;ext=a\r\nhello\r\n6\r\n-world\r\n0\r\nX-End: 1\r\n\r\n";
                (void)send(cfd, chunked, strlen(chunked), 0);
            }
        }
        close(cfd);
    }
    return NULL;
}

static const utility_sm_rule_t g_test_sm_rules[] = {
    { 0, 1, 1, NULL },
    { 1, 2, 2, NULL }
};

/* --- Helpers for Tests 13-17 (Keep-Alive, Alt-Svc, HTTP/2, HTTP/3, TLS VTable) --- */

static int l0_bind_loopback_tcp(uint16_t *out_port) {
    int lfd;
    struct sockaddr_in addr;
    socklen_t alen = (socklen_t)sizeof(addr);
    int opt = 1;

    lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(lfd >= 0);
    (void)setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, (socklen_t)sizeof(opt));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    assert(listen(lfd, 8) == 0);
    assert(getsockname(lfd, (struct sockaddr *)&addr, &alen) == 0);
    *out_port = ntohs(addr.sin_port);
    return lfd;
}

static int l0_read_http_req(int fd, char *buf, size_t cap) {
    size_t used = 0;
    while (used + 1 < cap) {
        ssize_t n = recv(fd, buf + used, cap - 1 - used, 0);
        if (n <= 0) {
            return (int)used;
        }
        used += (size_t)n;
        buf[used] = '\0';
        if (strstr(buf, "\r\n\r\n") != NULL) {
            return (int)used;
        }
    }
    return (int)used;
}

static int l0_read_exact(int fd, unsigned char *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, buf + got, len - got, 0);
        if (n <= 0) {
            return -1;
        }
        got += (size_t)n;
    }
    return 0;
}

static int l0_write_all(int fd, const void *buf, size_t len) {
    const unsigned char *p = (const unsigned char *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

/* TEST 13 Keep-Alive + Stale-FIN Loopback Server */
typedef struct {
    int listen_fd;
    int accepted_conns;
} ka_srv_t;

static void *ka_loopback_worker(void *arg) {
    ka_srv_t *srv = (ka_srv_t *)arg;
    char req_buf[1024];
    int cfd;

    /* Connection 1: serve 3 keep-alive requests, then drop 4th with FIN (0-byte EOF) */
    cfd = accept(srv->listen_fd, NULL, NULL);
    if (cfd >= 0) {
        int r;
        srv->accepted_conns++;
        for (r = 1; r <= 3; r++) {
            char resp[256];
            if (l0_read_http_req(cfd, req_buf, sizeof(req_buf)) <= 0) break;
            sprintf(resp,
                "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: keep-alive\r\n\r\nreq-%d",
                r);
            (void)l0_write_all(cfd, resp, strlen(resp));
        }
        /* Wait for 4th request on reused socket, then close without replying (stale FIN race) */
        (void)l0_read_http_req(cfd, req_buf, sizeof(req_buf));
        close(cfd);
    }

    /* Connection 2: receive auto-retried 4th request and answer cleanly */
    cfd = accept(srv->listen_fd, NULL, NULL);
    if (cfd >= 0) {
        const char *resp4 =
            "HTTP/1.1 200 OK\r\nContent-Length: 9\r\nConnection: close\r\n\r\nreq-4-ok!";
        srv->accepted_conns++;
        if (l0_read_http_req(cfd, req_buf, sizeof(req_buf)) > 0) {
            (void)l0_write_all(cfd, resp4, strlen(resp4));
        }
        close(cfd);
    }
    return NULL;
}

/* TEST 14 Alt-Svc Loopback Server */
typedef struct {
    int listen_fd;
} altsvc_srv_t;

static void *altsvc_loopback_worker(void *arg) {
    altsvc_srv_t *srv = (altsvc_srv_t *)arg;
    char req_buf[1024];
    int cfd = accept(srv->listen_fd, NULL, NULL);
    if (cfd >= 0) {
        const char *r1 =
            "HTTP/1.1 200 OK\r\n"
            "Alt-Svc: h3=\":443\"; ma=3600, h2c=\":8080\"; ma=600\r\n"
            "Content-Length: 2\r\n"
            "Connection: keep-alive\r\n\r\n"
            "ok";
        const char *r2 =
            "HTTP/1.1 200 OK\r\n"
            "Alt-Svc: clear\r\n"
            "Content-Length: 7\r\n"
            "Connection: close\r\n\r\n"
            "cleared";
        if (l0_read_http_req(cfd, req_buf, sizeof(req_buf)) > 0) {
            (void)l0_write_all(cfd, r1, strlen(r1));
        }
        if (l0_read_http_req(cfd, req_buf, sizeof(req_buf)) > 0) {
            (void)l0_write_all(cfd, r2, strlen(r2));
        }
        close(cfd);
    }
    return NULL;
}

/* TEST 15 & 17 Minimal RFC 9113 Loopback HTTP/2 Server */
typedef struct {
    int      listen_fd;
    int      mode; /* 0 = 4-stream mux (max_concurrent=2), 1 = GOAWAY, 2 = 1-stream TLS ALPN */
    int      accepted_conns;
    int      preface_ok;
    uint32_t max_seen_concurrent;
} h2_srv_t;

static void h2_srv_send_frame(
    int fd,
    uint8_t type,
    uint8_t flags,
    uint32_t stream_id,
    const unsigned char *payload,
    uint32_t len
) {
    utility_h2_frame_hdr_t hdr;
    unsigned char raw[UTILITY_H2_FRAME_HDR_LEN];
    hdr.length = len;
    hdr.type = type;
    hdr.flags = flags;
    hdr.stream_id = stream_id;
    utility_h2_encode_frame_hdr(raw, &hdr);
    (void)l0_write_all(fd, raw, UTILITY_H2_FRAME_HDR_LEN);
    if (len > 0 && payload) {
        (void)l0_write_all(fd, payload, len);
    }
}

static void *h2_loopback_worker(void *arg) {
    h2_srv_t *srv = (h2_srv_t *)arg;
    int cfd;
    unsigned char preface[UTILITY_H2_PREFACE_LEN];
    unsigned char fhdr_raw[UTILITY_H2_FRAME_HDR_LEN];
    unsigned char fpay[4096];

    cfd = accept(srv->listen_fd, NULL, NULL);
    if (cfd < 0) {
        return NULL;
    }
    srv->accepted_conns++;

    if (l0_read_exact(cfd, preface, UTILITY_H2_PREFACE_LEN) != 0) {
        close(cfd);
        return NULL;
    }
    if (memcmp(preface, UTILITY_H2_PREFACE, UTILITY_H2_PREFACE_LEN) == 0) {
        srv->preface_ok = 1;
    }

    /* Send server SETTINGS: SETTINGS_MAX_CONCURRENT_STREAMS (0x03) = 2 */
    {
        unsigned char set_pay[6];
        set_pay[0] = 0x00U;
        set_pay[1] = 0x03U;
        set_pay[2] = 0x00U;
        set_pay[3] = 0x00U;
        set_pay[4] = 0x00U;
        set_pay[5] = 0x02U;
        h2_srv_send_frame(cfd, UTILITY_H2_FRAME_SETTINGS, 0U, 0U, set_pay, 6U);
    }

    if (srv->mode == 1) {
        /* Read client SETTINGS and HEADERS, then issue GOAWAY */
        while (l0_read_exact(cfd, fhdr_raw, UTILITY_H2_FRAME_HDR_LEN) == 0) {
            utility_h2_frame_hdr_t fh;
            utility_h2_decode_frame_hdr(fhdr_raw, &fh);
            if (fh.length > 0 && fh.length <= sizeof(fpay)) {
                if (l0_read_exact(cfd, fpay, fh.length) != 0) break;
            }
            if (fh.type == UTILITY_H2_FRAME_SETTINGS && !(fh.flags & UTILITY_H2_FLAG_ACK)) {
                h2_srv_send_frame(cfd, UTILITY_H2_FRAME_SETTINGS, UTILITY_H2_FLAG_ACK, 0U, NULL, 0U);
            } else if (fh.type == UTILITY_H2_FRAME_HEADERS) {
                unsigned char goaway[8];
                memset(goaway, 0, sizeof(goaway));
                h2_srv_send_frame(cfd, UTILITY_H2_FRAME_GOAWAY, 0U, 0U, goaway, 8U);
                break;
            }
        }
        close(cfd);
        return NULL;
    }

    if (srv->mode == 2) {
        /* Single stream reply for TLS ALPN h2 test */
        while (l0_read_exact(cfd, fhdr_raw, UTILITY_H2_FRAME_HDR_LEN) == 0) {
            utility_h2_frame_hdr_t fh;
            utility_h2_decode_frame_hdr(fhdr_raw, &fh);
            if (fh.length > 0 && fh.length <= sizeof(fpay)) {
                if (l0_read_exact(cfd, fpay, fh.length) != 0) break;
            }
            if (fh.type == UTILITY_H2_FRAME_SETTINGS && !(fh.flags & UTILITY_H2_FLAG_ACK)) {
                h2_srv_send_frame(cfd, UTILITY_H2_FRAME_SETTINGS, UTILITY_H2_FLAG_ACK, 0U, NULL, 0U);
            } else if (fh.type == UTILITY_H2_FRAME_HEADERS) {
                unsigned char hdr_200 = 0x88U; /* HPACK indexed :status 200 */
                const char *body = "tls-h2-payload";
                h2_srv_send_frame(cfd, UTILITY_H2_FRAME_HEADERS, UTILITY_H2_FLAG_END_HEADERS, fh.stream_id, &hdr_200, 1U);
                h2_srv_send_frame(cfd, UTILITY_H2_FRAME_DATA, UTILITY_H2_FLAG_END_STREAM, fh.stream_id, (const unsigned char *)body, (uint32_t)strlen(body));
                break;
            }
        }
        close(cfd);
        return NULL;
    }

    /* Mode 0: 4 streams multiplexed in 2 waves of 2 (proving MAX_CONCURRENT_STREAMS=2) */
    {
        uint32_t active_ids[8];
        uint32_t active_cnt = 0U;
        uint32_t served = 0U;

        while (served < 4U && l0_read_exact(cfd, fhdr_raw, UTILITY_H2_FRAME_HDR_LEN) == 0) {
            utility_h2_frame_hdr_t fh;
            utility_h2_decode_frame_hdr(fhdr_raw, &fh);
            if (fh.length > 0 && fh.length <= sizeof(fpay)) {
                if (l0_read_exact(cfd, fpay, fh.length) != 0) break;
            }
            if (fh.type == UTILITY_H2_FRAME_SETTINGS && !(fh.flags & UTILITY_H2_FLAG_ACK)) {
                h2_srv_send_frame(cfd, UTILITY_H2_FRAME_SETTINGS, UTILITY_H2_FLAG_ACK, 0U, NULL, 0U);
            } else if (fh.type == UTILITY_H2_FRAME_HEADERS) {
                if (active_cnt < 8U) {
                    active_ids[active_cnt++] = fh.stream_id;
                    if (active_cnt > srv->max_seen_concurrent) {
                        srv->max_seen_concurrent = active_cnt;
                    }
                }
                /* Once 2 streams are open concurrently, interleave their DATA frames! */
                if (active_cnt == 2U) {
                    unsigned char hdr_200 = 0x88U; /* :status: 200 */
                    char part1_a[16], part2_a[16];
                    char part1_b[16], part2_b[16];
                    sprintf(part1_a, "h2-s%u-", (unsigned int)active_ids[0]);
                    sprintf(part2_a, "done");
                    sprintf(part1_b, "h2-s%u-", (unsigned int)active_ids[1]);
                    sprintf(part2_b, "done");

                    h2_srv_send_frame(cfd, UTILITY_H2_FRAME_HEADERS, UTILITY_H2_FLAG_END_HEADERS, active_ids[0], &hdr_200, 1U);
                    h2_srv_send_frame(cfd, UTILITY_H2_FRAME_HEADERS, UTILITY_H2_FLAG_END_HEADERS, active_ids[1], &hdr_200, 1U);

                    /* Interleaved DATA frames across both active streams */
                    h2_srv_send_frame(cfd, UTILITY_H2_FRAME_DATA, 0U, active_ids[0], (const unsigned char *)part1_a, (uint32_t)strlen(part1_a));
                    h2_srv_send_frame(cfd, UTILITY_H2_FRAME_DATA, 0U, active_ids[1], (const unsigned char *)part1_b, (uint32_t)strlen(part1_b));
                    h2_srv_send_frame(cfd, UTILITY_H2_FRAME_DATA, UTILITY_H2_FLAG_END_STREAM, active_ids[0], (const unsigned char *)part2_a, (uint32_t)strlen(part2_a));
                    h2_srv_send_frame(cfd, UTILITY_H2_FRAME_DATA, UTILITY_H2_FLAG_END_STREAM, active_ids[1], (const unsigned char *)part2_b, (uint32_t)strlen(part2_b));

                    served += 2U;
                    active_cnt = 0U;
                }
            }
        }
    }

    close(cfd);
    return NULL;
}

/* TEST 16 QPACK callback collector */
typedef struct {
    int count;
    int saw_method_get;
    int saw_path_deb;
    int saw_custom_ua;
} qpack_obs_t;

static int on_qpack_field(const char *name, const char *value, void *ctx) {
    qpack_obs_t *obs = (qpack_obs_t *)ctx;
    obs->count++;
    if (strcmp(name, ":method") == 0 && strcmp(value, "GET") == 0) obs->saw_method_get = 1;
    if (strcmp(name, ":path") == 0 && strcmp(value, "/deb") == 0) obs->saw_path_deb = 1;
    if (strcmp(name, "user-agent") == 0 && strcmp(value, "arch-utils-h3") == 0) obs->saw_custom_ua = 1;
    return 0;
}

/* TEST 17 Mock Pluggable TLS 1.3 Driver (ALPN h2 pass-through over loopback fd) */
typedef struct {
    int fd;
} mock_tls_ctx_t;

static int g_mock_tls_connects = 0;
static char g_mock_tls_last_sni[UTILITY_HTTP_HOST_MAX];

static utility_error_t mock_tls_connect(
    int sock_fd,
    const char *sni_host,
    utility_proto_t desired_proto,
    int timeout_ms,
    void **out_tls_ctx,
    utility_proto_t *out_alpn_proto
) {
    mock_tls_ctx_t *ctx;
    (void)desired_proto;
    (void)timeout_ms;

    ctx = (mock_tls_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) {
        return UTILITY_ERROR_MEMORY_ALLOCATION;
    }
    ctx->fd = sock_fd;
    g_mock_tls_connects++;
    if (sni_host) {
        strncpy(g_mock_tls_last_sni, sni_host, sizeof(g_mock_tls_last_sni) - 1);
        g_mock_tls_last_sni[sizeof(g_mock_tls_last_sni) - 1] = '\0';
    }
    *out_tls_ctx = ctx;
    if (out_alpn_proto) {
        *out_alpn_proto = UTILITY_PROTO_HTTP2;
    }
    return UTILITY_SUCCESS;
}

static long mock_tls_read(void *tls_ctx, void *buf, size_t len, int *out_would_block) {
    mock_tls_ctx_t *ctx = (mock_tls_ctx_t *)tls_ctx;
    ssize_t n;
    if (out_would_block) *out_would_block = 0;
    n = recv(ctx->fd, buf, len, 0);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        if (out_would_block) *out_would_block = 1;
        return -1;
    }
    return (long)n;
}

static long mock_tls_write(void *tls_ctx, const void *buf, size_t len, int *out_would_block) {
    mock_tls_ctx_t *ctx = (mock_tls_ctx_t *)tls_ctx;
    ssize_t n;
    if (out_would_block) *out_would_block = 0;
    n = send(ctx->fd, buf, len, 0);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        if (out_would_block) *out_would_block = 1;
        return -1;
    }
    return (long)n;
}

static void mock_tls_close(void *tls_ctx) {
    free(tls_ctx);
}

static const utility_tls_driver_t g_mock_tls_driver = {
    "mock-tls13-alpn-h2",
    1, /* supports_http2 */
    0, /* supports_http3 */
    mock_tls_connect,
    mock_tls_read,
    mock_tls_write,
    mock_tls_close
};

int main(void) {
    /* TEST 1 & 2: Config Inheritance + Live-Root Latch */
    {
        utility_tri_cfg_t cfg;
        utility_repo_paths_t paths;
        overlay_ctx_t oc;
        int is_live = 0;
        FILE *fp;

        fp = fopen("/tmp/au_t_base.conf", "w");
        assert(fp != NULL);
        fprintf(fp, "debian_dir=/tmp/au_t_db\nmax_threads=4\ntarget_root=/tmp/au_t_sysroot\narch=amd64\n");
        fclose(fp);

        fp = fopen("/tmp/au_t_overlay.conf", "w");
        assert(fp != NULL);
        fprintf(fp, "utility_db=/runepkg/override\ndeb http://deb.debian.org/debian bookworm main\nmax_threads=6\n");
        fclose(fp);

        oc.extra_count = 0;
        assert(utility_tri_cfg_load_stack(&cfg, "/tmp/au_t_base.conf", "/tmp/au_t_overlay.conf", on_overlay_extra, &oc) == UTILITY_SUCCESS);
        assert(strcmp(cfg.debian_dir, "/tmp/au_t_db") == 0);
        assert(cfg.max_threads == 6);
        assert(oc.extra_count == 2);
        assert(utility_tri_cfg_resolve_paths(&cfg, UTILITY_DISTRO_DEBIAN, &paths) == UTILITY_SUCCESS);
        assert(strcmp(paths.pkginfo_bin, "/tmp/au_t_db/pkginfo.bin") == 0);
        assert(strcmp(paths.autocomplete_bin, "/tmp/au_t_db/autocomplete.bin") == 0);

        /* Live-root "/" double-latch enforcement */
        assert(utility_tri_cfg_set_kv(&cfg, "target_root", "/", NULL) == UTILITY_SUCCESS);
        unsetenv(UTILITY_LIVE_ROOT_ENV_VAR);
        assert(utility_tri_cfg_check_live_root(&cfg, &is_live) == UTILITY_ERR_LIVE_ROOT_BLOCKED);
        assert(is_live == 1);
        cfg.allow_live_root = 1;
        assert(utility_tri_cfg_check_live_root(&cfg, &is_live) == UTILITY_ERR_LIVE_ROOT_BLOCKED);
        setenv(UTILITY_LIVE_ROOT_ENV_VAR, "1", 1);
        assert(utility_tri_cfg_check_live_root(&cfg, &is_live) == UTILITY_SUCCESS);
        unsetenv(UTILITY_LIVE_ROOT_ENV_VAR);

        remove("/tmp/au_t_base.conf");
        remove("/tmp/au_t_overlay.conf");
    }

    /* TEST 3 & 4: State Core + Streaming GZIP/SHA-256 + EOF Truncation Detection */
    {
        utility_sm_t sm;
        utility_mem_sink_t ms;
        utility_sha256_sink_t hs;
        utility_decomp_sink_t ds;
        unsigned char out[64];
        const unsigned char gz_hello[] = {
            0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03,
            0x01, 0x05, 0x00, 0xfa, 0xff,
            'h', 'e', 'l', 'l', 'o',
            0x86, 0xa6, 0x10, 0x36,
            0x05, 0x00, 0x00, 0x00
        };
        size_t i;

        utility_sm_init(&sm, 0, g_test_sm_rules, 2, NULL, NULL);
        assert(utility_sm_step(&sm, 1) == UTILITY_SUCCESS);
        assert(utility_sm_step(&sm, 2) == UTILITY_SUCCESS);
        assert(utility_sm_state(&sm) == 2);

        utility_mem_sink_init(&ms, out, sizeof(out));
        utility_sha256_sink_init(&hs, utility_mem_sink_write, &ms,
            "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_GZIP, utility_sha256_sink_write, &hs, 1024) == UTILITY_SUCCESS);
        for (i = 0; i < sizeof(gz_hello); i++) {
            assert(utility_decomp_sink_write(&gz_hello[i], 1, &ds) == 1);
        }
        assert(utility_sink_flush(utility_decomp_sink_write, &ds) == UTILITY_SUCCESS);
        utility_decomp_sink_destroy(&ds);
        assert(ms.len == 5 && memcmp(out, "hello", 5) == 0);

        /* Truncated GZIP fails on EOF flush */
        utility_mem_sink_init(&ms, out, sizeof(out));
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_GZIP, utility_mem_sink_write, &ms, 1024) == UTILITY_SUCCESS);
        assert(utility_decomp_sink_write(gz_hello, sizeof(gz_hello) - 2, &ds) == (long)(sizeof(gz_hello) - 2));
        assert(utility_sink_flush(utility_decomp_sink_write, &ds) == UTILITY_ERR_TRUNCATED);
        utility_decomp_sink_destroy(&ds);
    }

    /* TEST 5: HTTP/1.1 FSM Edge Cases (1-byte chunked, dual CL+TE, CL=0, cross-origin) */
    {
        const char *chunked =
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
            "4;k=v\r\nArch\r\n6\r\n-Utils\r\n0\r\nX-T: 1\r\n\r\n";
        const char *dual =
            "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n";
        utility_http_fsm_t fsm;
        utility_mem_sink_t ms;
        unsigned char out[64];
        size_t i, cons = 0;

        utility_mem_sink_init(&ms, out, sizeof(out));
        utility_http_fsm_init(&fsm, 0, utility_mem_sink_write, &ms, NULL, NULL);
        for (i = 0; chunked[i] != '\0'; i++) {
            assert(utility_http_fsm_feed(&fsm, &chunked[i], 1, &cons) == UTILITY_SUCCESS);
        }
        assert(utility_http_fsm_is_done(&fsm) == 1);
        assert(ms.len == 10 && memcmp(out, "Arch-Utils", 10) == 0);

        utility_http_fsm_init(&fsm, 0, NULL, NULL, NULL, NULL);
        assert(utility_http_fsm_feed(&fsm, dual, strlen(dual), &cons) == UTILITY_ERR_PROTOCOL);
    }

    /* TEST 6 & 7: Multithreaded POSIX Net + Tier 3 VTable + Debian Live Index & Binary DB */
    {
        int lfd;
        struct sockaddr_in addr;
        socklen_t alen = (socklen_t)sizeof(addr);
        uint16_t port;
        pthread_t tid;
        loopback_srv_t srv;
        utility_tri_cfg_t cfg;
        utility_repo_paths_t paths;
        uint32_t pkg_cnt = 0;
        utility_pkg_record_t rec;
        char matches[8][UTILITY_PKG_NAME_MAX];
        size_t mcnt = 0;
        const char *want_pkgs[2] = { "bash", "busybox" };
        utility_dl_job_t jobs[2];
        char url_bufs[2][UTILITY_CFG_URL_MAX];
        char dest_bufs[2][UTILITY_CFG_PATH_MAX];
        char sha_bufs[2][65];
        size_t job_cnt = 0;
        const utility_tri_repo_ops_t *deb_ops = utility_tri_pkg_get_ops(UTILITY_DISTRO_DEBIAN);

        /* Tier 3 driver vtable + HTTPS non-downgrade verification */
        {
            utility_net_session_t *sess;
            utility_net_req_t req;
            utility_net_resp_t resp;

            utility_tri_cfg_init(&cfg);
            sess = utility_net_session_create(&cfg, UTILITY_PROTO_AUTO);
            assert(sess != NULL);
            memset(&req, 0, sizeof(req));
            req.url = "https://deb.debian.org/debian/dists/stable/Release";
            assert(utility_net_execute(sess, &req, &resp) == UTILITY_ERR_NOT_IMPLEMENTED);

            utility_net_register_driver(&g_mock_tier3_driver);
            assert(utility_net_execute(sess, &req, &resp) == UTILITY_SUCCESS);
            assert(resp.negotiated_proto == UTILITY_PROTO_HTTP2);
            assert(g_tier3_calls == 1);
            utility_net_register_driver(NULL);
            utility_net_session_destroy(sess);
        }

        /* Start loopback server: 1 sync_index + 2 parallel package downloads */
        lfd = socket(AF_INET, SOCK_STREAM, 0);
        assert(lfd >= 0);
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        assert(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
        assert(listen(lfd, 8) == 0);
        assert(getsockname(lfd, (struct sockaddr *)&addr, &alen) == 0);
        port = ntohs(addr.sin_port);

        srv.listen_fd = lfd;
        srv.max_conns = 3;
        assert(pthread_create(&tid, NULL, loopback_worker, &srv) == 0);

        utility_tri_cfg_init(&cfg);
        sprintf(cfg.mirror_url, "http://127.0.0.1:%u/debian", (unsigned int)port);
        strcpy(cfg.debian_dir, "/tmp/au_l0_test_db");
        strcpy(cfg.target_root, "/tmp/au_l0_test_root");
        cfg.max_threads = 2;

        assert(deb_ops != NULL);
        assert(deb_ops->sync_index(&cfg, NULL, NULL, &pkg_cnt) == UTILITY_SUCCESS);
        assert(pkg_cnt == 3U);

        assert(utility_tri_cfg_resolve_paths(&cfg, UTILITY_DISTRO_DEBIAN, &paths) == UTILITY_SUCCESS);
        assert(utility_pkginfo_lookup(paths.pkginfo_bin, "busybox", &rec) == UTILITY_SUCCESS);
        assert(strcmp(rec.version, "1.36.1-1") == 0);
        assert(utility_autocomplete_prefix(paths.autocomplete_bin, "b", matches, 8, &mcnt) == UTILITY_SUCCESS);
        assert(mcnt == 2);
        assert(strcmp(matches[0], "bash") == 0);
        assert(strcmp(matches[1], "busybox") == 0);

        assert(deb_ops->build_download_jobs(&cfg, want_pkgs, 2, jobs, url_bufs, dest_bufs, sha_bufs, &job_cnt) == UTILITY_SUCCESS);
        assert(job_cnt == 2);
        assert(utility_repo_download_multiple(&cfg, jobs, job_cnt, NULL, NULL) == UTILITY_SUCCESS);
        assert(jobs[0].result == UTILITY_SUCCESS && jobs[1].result == UTILITY_SUCCESS);

        pthread_join(tid, NULL);
        close(lfd);
    }

    /* TEST 8: Gate 4 Zero-Disk-Touch Pre-Write ELF e_machine Cross-Arch Shield */
    {
        utility_tri_cfg_t cfg;
        unsigned char elf_arm64[64];
        unsigned char elf_amd64[64];
        char bad_sha[65];
        char good_sha[65];
        struct stat st;
        const char *bad_deb  = "/tmp/au_l0_bad_arm64.deb";
        const char *good_deb = "/tmp/au_l0_good_amd64.deb";
        const char *trav_deb = "/tmp/au_l0_trav.deb";
        const char *ctrl_amd64 =
            "Package: hello-amd64\nVersion: 1.0-1\nArchitecture: amd64\n";
        const char *ctrl_lie =
            "Package: trojan-lie\nVersion: 1.0-1\nArchitecture: amd64\n";

        utility_tri_cfg_init(&cfg);
        strcpy(cfg.debian_dir, "/tmp/au_l0_test_db");
        strcpy(cfg.target_root, "/tmp/au_l0_gate4_root");
        strcpy(cfg.arch, "amd64");

        make_elf64_le_hdr(elf_arm64, 183U); /* EM_AARCH64 */
        make_elf64_le_hdr(elf_amd64, 62U);  /* EM_X86_64  */

        /* 8A: Mislabeled arm64 binary pretending to be amd64 -> MUST FAIL with ZERO disk touch! */
        build_synthetic_deb(bad_deb, ctrl_lie, "./usr/bin/trojan_arm64", elf_arm64, sizeof(elf_arm64));
        assert(utility_digest_file_sha256(bad_deb, bad_sha) == UTILITY_MATTER_OK);
        assert(utility_tri_pkg_install_primitive(&cfg, UTILITY_DISTRO_DEBIAN, bad_deb, bad_sha, "amd64")
               == UTILITY_ERR_ARCH_MISMATCH);
        assert(stat("/tmp/au_l0_gate4_root/usr/bin/trojan_arm64", &st) != 0);
        assert(stat("/tmp/au_l0_gate4_root", &st) != 0); /* target_root itself was never even created! */

        /* 8B: Path traversal payload -> MUST FAIL with ZERO disk touch! */
        build_synthetic_deb(trav_deb, ctrl_amd64, "../escape.bin", elf_amd64, sizeof(elf_amd64));
        assert(utility_tri_pkg_install_primitive(&cfg, UTILITY_DISTRO_DEBIAN, trav_deb, NULL, "amd64")
               == UTILITY_ERROR_INVALID_INPUT);
        assert(stat("/tmp/au_l0_gate4_root", &st) != 0);

        /* 8C: Valid amd64 ELF binary -> MUST PASS and extract cleanly! */
        build_synthetic_deb(good_deb, ctrl_amd64, "./usr/bin/hello_amd64", elf_amd64, sizeof(elf_amd64));
        assert(utility_digest_file_sha256(good_deb, good_sha) == UTILITY_MATTER_OK);
        assert(utility_tri_pkg_install_primitive(&cfg, UTILITY_DISTRO_DEBIAN, good_deb, good_sha, "amd64")
               == UTILITY_SUCCESS);
        assert(stat("/tmp/au_l0_gate4_root/usr/bin/hello_amd64", &st) == 0);
        assert(stat("/tmp/au_l0_test_db/installed/hello-amd64/control", &st) == 0);

        remove(bad_deb);
        remove(good_deb);
        remove(trav_deb);
        remove("/tmp/au_l0_gate4_root/usr/bin/hello_amd64");
        rmdir("/tmp/au_l0_gate4_root/usr/bin");
        rmdir("/tmp/au_l0_gate4_root/usr");
        rmdir("/tmp/au_l0_gate4_root");
    }

    /* TEST 9: Full Tri-Distro Parity (Debian DEB + Fedora RPM + Arch ALPM all Active) */
    {
        utility_tri_cfg_t cfg;
        utility_tri_cfg_init(&cfg);
        assert(utility_tri_pkg_get_ops(UTILITY_DISTRO_DEBIAN) != NULL);
        assert(utility_tri_pkg_get_ops(UTILITY_DISTRO_FEDORA) != NULL);
        assert(utility_tri_pkg_get_ops(UTILITY_DISTRO_ARCH) != NULL);
        assert(utility_tri_pkg_install_primitive(&cfg, UTILITY_DISTRO_FEDORA, "/tmp/au_missing_nonexistent.rpm", NULL, NULL) != UTILITY_ERR_NOT_IMPLEMENTED);
        assert(utility_tri_pkg_install_primitive(&cfg, UTILITY_DISTRO_ARCH, "/tmp/au_missing_nonexistent.pkg.tar.zst", NULL, NULL) != UTILITY_ERR_NOT_IMPLEMENTED);
    }

    /* TEST 10: Clean-Room GPLv3 GZIP / DEFLATE (1-byte push, pull, round-trip, truncation, bad CRC) */
    {
        unsigned char *plain = (unsigned char *)malloc(70000U);
        unsigned char *gz_buf = (unsigned char *)malloc(90000U);
        unsigned char *out_buf = (unsigned char *)malloc(70000U);
        utility_deflate_t *def = (utility_deflate_t *)malloc(sizeof(*def));
        utility_decomp_sink_t ds;
        utility_mem_sink_t ms;
        size_t gz_len = 0U;
        size_t i;
        size_t in_off = 0U;

        assert(plain && gz_buf && out_buf && def);
        assert(utility_fluxmatter_has_codec(UTILITY_FMT_GZIP) == 1);
        assert(utility_decomp_codec_available(UTILITY_CODEC_GZIP) == 1);

        /* Mix repetitive text + binary pattern spanning > 2x 32 KB window */
        for (i = 0U; i < 70000U; i++) {
            if (i < 40000U) {
                plain[i] = (unsigned char)("Package: arch-utils\nArchitecture: amd64\n"[i % 40U]);
            } else {
                plain[i] = (unsigned char)((i * 73U + 19U) & 0xFFU);
            }
        }

        /* 10A: Streaming deflate compress */
        utility_deflate_init(def, UTILITY_DEFLATE_MODE_GZIP);
        for (;;) {
            size_t iu = 0U, ou = 0U;
            int fin = (in_off >= 70000U) ? 1 : 0;
            size_t chunk = (70000U - in_off > 4096U) ? 4096U : (70000U - in_off);
            utility_deflate_status_t st = utility_deflate_step(
                def, plain + in_off, chunk, &iu,
                gz_buf + gz_len, 90000U - gz_len, &ou, fin);
            in_off += iu;
            gz_len += ou;
            if (st == UTILITY_DEFLATE_STREAM_END) break;
            assert(st == UTILITY_DEFLATE_NEED_INPUT || st == UTILITY_DEFLATE_OUT_FULL || st == UTILITY_DEFLATE_OK);
        }
        assert(gz_len > 18U && gz_len < 70000U);
        assert(gz_buf[0] == 0x1FU && gz_buf[1] == 0x8BU && gz_buf[2] == 8U);

        /* 10B: Streaming push-sink inflate fed 1 byte at a time */
        utility_mem_sink_init(&ms, out_buf, 70000U);
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_GZIP, utility_mem_sink_write, &ms, 70000U) == UTILITY_SUCCESS);
        for (i = 0U; i < gz_len; i++) {
            assert(utility_decomp_sink_write(gz_buf + i, 1U, &ds) == 1L);
        }
        assert(utility_sink_flush(utility_decomp_sink_write, &ds) == UTILITY_SUCCESS);
        utility_decomp_sink_destroy(&ds);
        assert(ms.len == 70000U);
        assert(memcmp(out_buf, plain, 70000U) == 0);

        /* 10C: Truncate last 4 bytes -> MUST return UTILITY_ERR_TRUNCATED on EOF flush */
        utility_mem_sink_init(&ms, out_buf, 70000U);
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_GZIP, utility_mem_sink_write, &ms, 70000U) == UTILITY_SUCCESS);
        assert(utility_decomp_sink_write(gz_buf, gz_len - 4U, &ds) >= 0L);
        assert(utility_sink_flush(utility_decomp_sink_write, &ds) == UTILITY_ERR_TRUNCATED);
        utility_decomp_sink_destroy(&ds);

        /* 10D: Corrupt CRC32 byte -> MUST return UTILITY_ERR_CHECKSUM */
        gz_buf[gz_len - 6U] ^= 0xFFU;
        utility_mem_sink_init(&ms, out_buf, 70000U);
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_GZIP, utility_mem_sink_write, &ms, 70000U) == UTILITY_SUCCESS);
        assert(utility_decomp_sink_write(gz_buf, gz_len, &ds) == (long)UTILITY_ERR_CHECKSUM);
        utility_decomp_sink_destroy(&ds);
        gz_buf[gz_len - 6U] ^= 0xFFU;

        /* 10E: Pull pipeline utility_fluxmatter compress + decompress file round-trip */
        {
            const char *f_in = "/tmp/au_l0_gz_in.bin";
            const char *f_gz = "/tmp/au_l0_gz_out.gz";
            const char *f_dec = "/tmp/au_l0_gz_dec.bin";
            FILE *fp = fopen(f_in, "wb");
            utility_stream_t s_in, s_out;
            utility_raw_fd_ctx_t fc1, fc2;
            int fd1, fd2;
            assert(fp != NULL);
            assert(fwrite(plain, 1U, 70000U, fp) == 70000U);
            fclose(fp);

            fd1 = open(f_in, O_RDONLY);
            fd2 = open(f_gz, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            assert(fd1 >= 0 && fd2 >= 0);
            utility_rawmatter_init_fd_stream(&s_in, &fc1, fd1, 1, 0);
            utility_rawmatter_init_fd_stream(&s_out, &fc2, fd2, 1, 0);
            assert(utility_fluxmatter_compress_stream(&s_in, &s_out, UTILITY_FMT_GZIP) == UTILITY_MATTER_OK);
            utility_rawmatter_close(&s_in);
            utility_rawmatter_close(&s_out);

            fd1 = open(f_gz, O_RDONLY);
            fd2 = open(f_dec, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            assert(fd1 >= 0 && fd2 >= 0);
            utility_rawmatter_init_fd_stream(&s_in, &fc1, fd1, 1, 0);
            utility_rawmatter_init_fd_stream(&s_out, &fc2, fd2, 1, 0);
            assert(utility_fluxmatter_decompress_stream(&s_in, &s_out, UTILITY_FMT_GZIP, 100000U) == UTILITY_MATTER_OK);
            utility_rawmatter_close(&s_in);
            utility_rawmatter_close(&s_out);

            fp = fopen(f_dec, "rb");
            assert(fp != NULL);
            assert(fread(out_buf, 1U, 70000U, fp) == 70000U);
            fclose(fp);
            assert(memcmp(out_buf, plain, 70000U) == 0);

            remove(f_in);
            remove(f_gz);
            remove(f_dec);
        }

        free(plain);
        free(gz_buf);
        free(out_buf);
        free(def);
    }

    /* TEST 11: Clean-Room GPLv3 XZ / LZMA2 (packer, 1-byte push, pull, truncation, bad CRC64, .deb .xz) */
    {
        unsigned char *plain = (unsigned char *)malloc(75000U);
        unsigned char *xz_buf = (unsigned char *)malloc(90000U);
        unsigned char *out_buf = (unsigned char *)malloc(75000U);
        utility_xz_enc_t *enc = (utility_xz_enc_t *)malloc(sizeof(*enc));
        utility_decomp_sink_t ds;
        utility_mem_sink_t ms;
        size_t xz_len = 0U;
        size_t in_off = 0U;
        size_t i;

        assert(plain && xz_buf && out_buf && enc);
        assert(utility_fluxmatter_has_codec(UTILITY_FMT_XZ) == 1);
        assert(utility_decomp_codec_available(UTILITY_CODEC_XZ) == 1);

        for (i = 0U; i < 75000U; i++) {
            plain[i] = (unsigned char)((i * 131U + 7U) ^ (i >> 5));
        }

        /* 11A: Streaming XZ packer (spans > 1 64KB LZMA2 chunk) */
        utility_xz_enc_init(enc);
        for (;;) {
            size_t iu = 0U, ou = 0U;
            int fin = (in_off >= 75000U) ? 1 : 0;
            size_t chunk = (75000U - in_off > 5000U) ? 5000U : (75000U - in_off);
            utility_xz_status_t st = utility_xz_enc_step(
                enc, plain + in_off, chunk, &iu,
                xz_buf + xz_len, 90000U - xz_len, &ou, fin);
            in_off += iu;
            xz_len += ou;
            if (st == UTILITY_XZ_STREAM_END) break;
            assert(st == UTILITY_XZ_NEED_INPUT || st == UTILITY_XZ_OUT_FULL || st == UTILITY_XZ_OK);
        }
        assert(xz_len > 75000U);
        assert(xz_buf[0] == 0xFDU && xz_buf[1] == 0x37U && xz_buf[2] == 0x7AU);

        /* 11B: Push sink decode fed 1 byte at a time */
        utility_mem_sink_init(&ms, out_buf, 75000U);
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_XZ, utility_mem_sink_write, &ms, 75000U) == UTILITY_SUCCESS);
        for (i = 0U; i < xz_len; i++) {
            assert(utility_decomp_sink_write(xz_buf + i, 1U, &ds) == 1L);
        }
        assert(utility_sink_flush(utility_decomp_sink_write, &ds) == UTILITY_SUCCESS);
        utility_decomp_sink_destroy(&ds);
        assert(ms.len == 75000U && memcmp(out_buf, plain, 75000U) == 0);

        /* 11C: Truncated footer -> UTILITY_ERR_TRUNCATED on EOF flush */
        utility_mem_sink_init(&ms, out_buf, 75000U);
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_XZ, utility_mem_sink_write, &ms, 75000U) == UTILITY_SUCCESS);
        assert(utility_decomp_sink_write(xz_buf, xz_len - 4U, &ds) >= 0L);
        assert(utility_sink_flush(utility_decomp_sink_write, &ds) == UTILITY_ERR_TRUNCATED);
        utility_decomp_sink_destroy(&ds);

        /* 11D: Corrupt payload byte -> CRC64 mismatch -> UTILITY_ERR_CHECKSUM */
        xz_buf[40U] ^= 0x55U;
        utility_mem_sink_init(&ms, out_buf, 75000U);
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_XZ, utility_mem_sink_write, &ms, 75000U) == UTILITY_SUCCESS);
        assert(utility_decomp_sink_write(xz_buf, xz_len, &ds) == (long)UTILITY_ERR_CHECKSUM);
        utility_decomp_sink_destroy(&ds);
        xz_buf[40U] ^= 0x55U;

        /* 11E: Synthetic .deb with control.tar.xz + data.tar.xz installed end-to-end */
        {
            unsigned char ctrl_tar[4096];
            unsigned char data_tar[4096];
            unsigned char ctrl_xz[8192];
            unsigned char data_xz[8192];
            unsigned char elf_amd64[64];
            const char *ctrl_txt = "Package: xz-pkg\nVersion: 2.0-1\nArchitecture: amd64\n";
            const char *deb_xz = "/tmp/au_l0_xz_pkg.deb";
            size_t ctrl_len, dtar_len, cxz_len = 0U, dxz_len = 0U, iu = 0U, ou = 0U;
            FILE *fp;
            utility_tri_cfg_t cfg;
            struct stat st;

            make_elf64_le_hdr(elf_amd64, 62U);
            ctrl_len = append_ustar_entry(ctrl_tar, 0, "./control", ctrl_txt, strlen(ctrl_txt));
            ctrl_len = finish_ustar(ctrl_tar, ctrl_len);
            dtar_len = append_ustar_entry(data_tar, 0, "./usr/bin/xz_hello", elf_amd64, sizeof(elf_amd64));
            dtar_len = finish_ustar(data_tar, dtar_len);

            utility_xz_enc_init(enc);
            assert(utility_xz_enc_step(enc, ctrl_tar, ctrl_len, &iu, ctrl_xz, sizeof(ctrl_xz), &ou, 1) == UTILITY_XZ_STREAM_END);
            cxz_len = ou;

            utility_xz_enc_init(enc);
            assert(utility_xz_enc_step(enc, data_tar, dtar_len, &iu, data_xz, sizeof(data_xz), &ou, 1) == UTILITY_XZ_STREAM_END);
            dxz_len = ou;

            fp = fopen(deb_xz, "wb");
            assert(fp != NULL);
            fwrite("!<arch>\n", 1, 8, fp);
            write_ar_member(fp, "debian-binary", "2.0\n", 4);
            write_ar_member(fp, "control.tar.xz", ctrl_xz, cxz_len);
            write_ar_member(fp, "data.tar.xz", data_xz, dxz_len);
            fclose(fp);

            utility_tri_cfg_init(&cfg);
            strcpy(cfg.debian_dir, "/tmp/au_l0_test_db");
            strcpy(cfg.target_root, "/tmp/au_l0_xz_root");
            strcpy(cfg.arch, "amd64");
            assert(utility_tri_pkg_install_primitive(&cfg, UTILITY_DISTRO_DEBIAN, deb_xz, NULL, "amd64") == UTILITY_SUCCESS);
            assert(stat("/tmp/au_l0_xz_root/usr/bin/xz_hello", &st) == 0);
            assert(stat("/tmp/au_l0_test_db/installed/xz-pkg/control", &st) == 0);

            remove(deb_xz);
            remove("/tmp/au_l0_xz_root/usr/bin/xz_hello");
            rmdir("/tmp/au_l0_xz_root/usr/bin");
            rmdir("/tmp/au_l0_xz_root/usr");
            rmdir("/tmp/au_l0_xz_root");
        }

        free(plain);
        free(xz_buf);
        free(out_buf);
        free(enc);
    }

    /* TEST 12: Clean-Room GPLv3 ZSTD (RFC 8878 + xxHash64, Raw/RLE, Multi/Skip, Security Caps, .deb .zst) */
    {
        unsigned char *plain = (unsigned char *)malloc(160000U);
        unsigned char *zst_buf = (unsigned char *)malloc(180000U);
        unsigned char *out_buf = (unsigned char *)malloc(160000U);
        utility_zstd_enc_t *enc = (utility_zstd_enc_t *)malloc(sizeof(*enc));
        utility_xxh64_t xxh;
        utility_decomp_sink_t ds;
        utility_mem_sink_t ms;
        size_t zst_len = 0U;
        size_t in_off = 0U;
        size_t i;

        assert(plain && zst_buf && out_buf && enc);
        assert(utility_fluxmatter_has_codec(UTILITY_FMT_ZSTD) == 1);
        assert(utility_decomp_codec_available(UTILITY_CODEC_ZSTD) == 1);

        /* 12A: Pure C89 xxHash64 reference vector (empty seed=0 -> 0xEF46DB3751D8E999) */
        utility_xxh64_init(&xxh, 0);
        assert(utility_xxh64_final(&xxh) == UTILITY_U64_C(0xEF46DB37UL, 0x51D8E999UL));

        /* Mix RLE first 128 KB block ('Q') + pseudo-random trailing block */
        memset(plain, 'Q', 131072U);
        for (i = 131072U; i < 160000U; i++) {
            plain[i] = (unsigned char)((i * 97U + 13U) & 0xFFU);
        }

        /* 12B: Streaming ZSTD packer (emits 4-byte RLE block + Raw block + xxHash64) */
        utility_zstd_enc_init(enc);
        for (;;) {
            size_t iu = 0U, ou = 0U;
            int fin = (in_off >= 160000U) ? 1 : 0;
            size_t chunk = (160000U - in_off > 7777U) ? 7777U : (160000U - in_off);
            utility_zstd_status_t st = utility_zstd_enc_step(
                enc, plain + in_off, chunk, &iu,
                zst_buf + zst_len, 180000U - zst_len, &ou, fin);
            in_off += iu;
            zst_len += ou;
            if (st == UTILITY_ZSTD_STREAM_END) break;
            assert(st == UTILITY_ZSTD_NEED_INPUT || st == UTILITY_ZSTD_OUT_FULL || st == UTILITY_ZSTD_OK);
        }
        /* First 128 KB collapsed to a 4-byte RLE block! */
        assert(zst_len < 32000U);
        assert(zst_buf[0] == 0x28U && zst_buf[1] == 0xB5U && zst_buf[2] == 0x2FU && zst_buf[3] == 0xFDU);

        /* 12C: Push sink decode fed 1 byte at a time (with prepended skippable frame!) */
        {
            static const unsigned char skip_frame[] = {
                0x53U, 0x2AU, 0x4DU, 0x18U, 0x04U, 0x00U, 0x00U, 0x00U,
                'A', 'R', 'C', 'H'
            };
            utility_mem_sink_init(&ms, out_buf, 160000U);
            assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_ZSTD, utility_mem_sink_write, &ms, 160000U) == UTILITY_SUCCESS);
            for (i = 0U; i < sizeof(skip_frame); i++) {
                assert(utility_decomp_sink_write(skip_frame + i, 1U, &ds) == 1L);
            }
            for (i = 0U; i < zst_len; i++) {
                assert(utility_decomp_sink_write(zst_buf + i, 1U, &ds) == 1L);
            }
            assert(utility_sink_flush(utility_decomp_sink_write, &ds) == UTILITY_SUCCESS);
            utility_decomp_sink_destroy(&ds);
            assert(ms.len == 160000U && memcmp(out_buf, plain, 160000U) == 0);
        }

        /* 12D: Truncated checksum -> UTILITY_ERR_TRUNCATED on EOF flush */
        utility_mem_sink_init(&ms, out_buf, 160000U);
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_ZSTD, utility_mem_sink_write, &ms, 160000U) == UTILITY_SUCCESS);
        assert(utility_decomp_sink_write(zst_buf, zst_len - 2U, &ds) >= 0L);
        assert(utility_sink_flush(utility_decomp_sink_write, &ds) == UTILITY_ERR_TRUNCATED);
        utility_decomp_sink_destroy(&ds);

        /* 12E: Corrupt xxHash64 checksum -> UTILITY_ERR_CHECKSUM */
        zst_buf[zst_len - 1U] ^= 0xFFU;
        utility_mem_sink_init(&ms, out_buf, 160000U);
        assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_ZSTD, utility_mem_sink_write, &ms, 160000U) == UTILITY_SUCCESS);
        assert(utility_decomp_sink_write(zst_buf, zst_len, &ds) == (long)UTILITY_ERR_CHECKSUM);
        utility_decomp_sink_destroy(&ds);
        zst_buf[zst_len - 1U] ^= 0xFFU;

        /* 12F: Zip-bomb OOM window cap (> 64 MB) and external Dictionary_ID rejected cleanly */
        {
            /* Window_Descriptor = 0x90 => exp=18 => 2^(10+18) = 256 MB > 64 MB cap */
            static const unsigned char big_win[] = { 0x28U, 0xB5U, 0x2FU, 0xFDU, 0x00U, 0x90U };
            /* FHD=0x01 (dict_id 1 byte), WD=0x00 (1 KB), dict_id=0x42 */
            static const unsigned char ext_dict[] = { 0x28U, 0xB5U, 0x2FU, 0xFDU, 0x01U, 0x00U, 0x42U };

            utility_mem_sink_init(&ms, out_buf, 1024U);
            assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_ZSTD, utility_mem_sink_write, &ms, 1024U) == UTILITY_SUCCESS);
            assert(utility_decomp_sink_write(big_win, sizeof(big_win), &ds) == (long)UTILITY_ERR_PROTOCOL);
            utility_decomp_sink_destroy(&ds);

            utility_mem_sink_init(&ms, out_buf, 1024U);
            assert(utility_decomp_sink_init(&ds, UTILITY_CODEC_ZSTD, utility_mem_sink_write, &ms, 1024U) == UTILITY_SUCCESS);
            assert(utility_decomp_sink_write(ext_dict, sizeof(ext_dict), &ds) == (long)UTILITY_ERR_PROTOCOL);
            utility_decomp_sink_destroy(&ds);
        }

        /* 12G: Synthetic .deb with control.tar.zst + data.tar.zst installed end-to-end */
        {
            unsigned char ctrl_tar[4096];
            unsigned char data_tar[4096];
            unsigned char ctrl_zst[8192];
            unsigned char data_zst[8192];
            unsigned char elf_amd64[64];
            const char *ctrl_txt = "Package: zst-pkg\nVersion: 3.0-1\nArchitecture: amd64\n";
            const char *deb_zst = "/tmp/au_l0_zst_pkg.deb";
            size_t ctrl_len, dtar_len, cz_len = 0U, dz_len = 0U, iu = 0U, ou = 0U;
            FILE *fp;
            utility_tri_cfg_t cfg;
            struct stat st;

            make_elf64_le_hdr(elf_amd64, 62U);
            ctrl_len = append_ustar_entry(ctrl_tar, 0, "./control", ctrl_txt, strlen(ctrl_txt));
            ctrl_len = finish_ustar(ctrl_tar, ctrl_len);
            dtar_len = append_ustar_entry(data_tar, 0, "./usr/bin/zst_hello", elf_amd64, sizeof(elf_amd64));
            dtar_len = finish_ustar(data_tar, dtar_len);

            utility_zstd_enc_init(enc);
            assert(utility_zstd_enc_step(enc, ctrl_tar, ctrl_len, &iu, ctrl_zst, sizeof(ctrl_zst), &ou, 1) == UTILITY_ZSTD_STREAM_END);
            cz_len = ou;

            utility_zstd_enc_init(enc);
            assert(utility_zstd_enc_step(enc, data_tar, dtar_len, &iu, data_zst, sizeof(data_zst), &ou, 1) == UTILITY_ZSTD_STREAM_END);
            dz_len = ou;

            fp = fopen(deb_zst, "wb");
            assert(fp != NULL);
            fwrite("!<arch>\n", 1, 8, fp);
            write_ar_member(fp, "debian-binary", "2.0\n", 4);
            write_ar_member(fp, "control.tar.zst", ctrl_zst, cz_len);
            write_ar_member(fp, "data.tar.zst", data_zst, dz_len);
            fclose(fp);

            utility_tri_cfg_init(&cfg);
            strcpy(cfg.debian_dir, "/tmp/au_l0_test_db");
            strcpy(cfg.target_root, "/tmp/au_l0_zst_root");
            strcpy(cfg.arch, "amd64");
            assert(utility_tri_pkg_install_primitive(&cfg, UTILITY_DISTRO_DEBIAN, deb_zst, NULL, "amd64") == UTILITY_SUCCESS);
            assert(stat("/tmp/au_l0_zst_root/usr/bin/zst_hello", &st) == 0);
            assert(stat("/tmp/au_l0_test_db/installed/zst-pkg/control", &st) == 0);

            remove(deb_zst);
            remove("/tmp/au_l0_zst_root/usr/bin/zst_hello");
            rmdir("/tmp/au_l0_zst_root/usr/bin");
            rmdir("/tmp/au_l0_zst_root/usr");
            rmdir("/tmp/au_l0_zst_root");
        }

        free(plain);
        free(zst_buf);
        free(out_buf);
        free(enc);
    }

    /* TEST 13: Per-Session HTTP/1.1 Keep-Alive Pool Reuse + Guardrail 1 Stale-FIN Retry */
    {
        uint16_t port = 0;
        int lfd = l0_bind_loopback_tcp(&port);
        ka_srv_t srv;
        pthread_t tid;
        utility_tri_cfg_t cfg;
        utility_net_session_t *sess;
        utility_net_pool_stats_t st;
        char url[128];
        int r;

        memset(&srv, 0, sizeof(srv));
        srv.listen_fd = lfd;
        assert(pthread_create(&tid, NULL, ka_loopback_worker, &srv) == 0);

        utility_tri_cfg_init(&cfg);
        sess = utility_net_session_create(&cfg, UTILITY_PROTO_HTTP1_1);
        assert(sess != NULL);
        sprintf(url, "http://127.0.0.1:%u/ka", (unsigned int)port);

        /* Requests 1..3 reuse ONE TCP connection from the session keep-alive pool */
        for (r = 1; r <= 3; r++) {
            utility_net_req_t req;
            utility_net_resp_t resp;
            utility_mem_sink_t ms;
            unsigned char body[32];
            char expected[16];

            memset(&req, 0, sizeof(req));
            utility_mem_sink_init(&ms, body, sizeof(body));
            req.method = "GET";
            req.url = url;
            req.body_sink = utility_mem_sink_write;
            req.body_sink_ctx = &ms;
            assert(utility_net_execute(sess, &req, &resp) == UTILITY_SUCCESS);
            assert(resp.status_code == 200);
            sprintf(expected, "req-%d", r);
            assert(ms.len == 5U && memcmp(body, expected, 5U) == 0);
        }
        utility_net_session_get_stats(sess, &st);
        assert(st.pool_hits == 2U);
        assert(st.idle_sockets == 1U);

        /* Request 4 hits stale-FIN drop on reused socket -> Guardrail 1 auto-retries once! */
        {
            utility_net_req_t req;
            utility_net_resp_t resp;
            utility_mem_sink_t ms;
            unsigned char body[32];

            memset(&req, 0, sizeof(req));
            utility_mem_sink_init(&ms, body, sizeof(body));
            req.method = "GET";
            req.url = url;
            req.body_sink = utility_mem_sink_write;
            req.body_sink_ctx = &ms;
            assert(utility_net_execute(sess, &req, &resp) == UTILITY_SUCCESS);
            assert(resp.status_code == 200);
            assert(ms.len == 9U && memcmp(body, "req-4-ok!", 9U) == 0);
        }
        utility_net_session_get_stats(sess, &st);
        assert(st.stale_retries == 1U);

        pthread_join(tid, NULL);
        assert(srv.accepted_conns == 2);
        utility_net_session_destroy(sess);
        close(lfd);
    }

    /* TEST 14: RFC 7838 Alt-Svc Discovery, Cache Clear & UTILITY_PROTO_AUTO Fallback */
    {
        uint16_t port = 0;
        int lfd = l0_bind_loopback_tcp(&port);
        altsvc_srv_t srv;
        pthread_t tid;
        utility_tri_cfg_t cfg;
        utility_net_session_t *sess;
        utility_net_req_t req;
        utility_net_resp_t resp;
        utility_proto_t alt_proto = UTILITY_PROTO_AUTO;
        uint16_t alt_port = 0;
        char url[128];

        srv.listen_fd = lfd;
        assert(pthread_create(&tid, NULL, altsvc_loopback_worker, &srv) == 0);

        utility_tri_cfg_init(&cfg);
        sess = utility_net_session_create(&cfg, UTILITY_PROTO_AUTO);
        assert(sess != NULL);

        sprintf(url, "http://127.0.0.1:%u/discover", (unsigned int)port);
        memset(&req, 0, sizeof(req));
        req.url = url;
        assert(utility_net_execute(sess, &req, &resp) == UTILITY_SUCCESS);
        assert(resp.negotiated_proto == UTILITY_PROTO_HTTP1_1);
        assert(utility_net_session_lookup_altsvc(sess, "127.0.0.1", port, &alt_proto, &alt_port) == 1);
        assert(alt_proto == UTILITY_PROTO_HTTP3 && alt_port == 443U);

        sprintf(url, "http://127.0.0.1:%u/clear", (unsigned int)port);
        memset(&req, 0, sizeof(req));
        req.url = url;
        assert(utility_net_execute(sess, &req, &resp) == UTILITY_SUCCESS);
        assert(utility_net_session_lookup_altsvc(sess, "127.0.0.1", port, &alt_proto, &alt_port) == 0);

        pthread_join(tid, NULL);
        utility_net_session_destroy(sess);
        close(lfd);
    }

    /* TEST 15: Clean-Room HTTP/2 (HPACK Huffman + FIFO + §4.4, Live Loopback Mux + SETTINGS Pacing + GOAWAY) */
    {
        /* 15A: HPACK Huffman (RFC 7541 Appendix C.4.1) + FIFO Eviction + §4.4 Oversize Clear */
        {
            static const unsigned char huff_host[] = {
                0xF1U, 0xE3U, 0xC2U, 0xE5U, 0xF2U, 0x3AU,
                0x6BU, 0xA0U, 0xABU, 0x90U, 0xF4U, 0xFFU
            };
            char decoded[64];
            size_t dec_len = 0;
            utility_hpack_t hp;
            char val_buf[1000];
            const char *nm = NULL;
            const char *vl = NULL;
            int k;

            assert(utility_hpack_huffman_decode(huff_host, sizeof(huff_host), decoded, sizeof(decoded), &dec_len) == UTILITY_SUCCESS);
            assert(dec_len == 15U && strcmp(decoded, "www.example.com") == 0);

            /* 4 entries x 1024 bytes = 4096 exact cap; 5th MUST evict oldest (#1) FIFO */
            utility_hpack_init(&hp, 4096U);
            memset(val_buf, 'v', 976U);
            val_buf[976U] = '\0';
            for (k = 1; k <= 5; k++) {
                char key[32];
                sprintf(key, "x-hdr-key-00000%d", k); /* 16 bytes + 976 + 32 = 1024 */
                assert(utility_hpack_dynamic_insert(&hp, key, 16U, val_buf, 976U) == UTILITY_SUCCESS);
            }
            assert(hp.count == 4U && hp.cur_size == 4096U);
            assert(utility_hpack_lookup(&hp, 62U, &nm, &vl) == UTILITY_SUCCESS && strcmp(nm, "x-hdr-key-000005") == 0);
            assert(utility_hpack_lookup(&hp, 65U, &nm, &vl) == UTILITY_SUCCESS && strcmp(nm, "x-hdr-key-000002") == 0);

            /* RFC 7541 §4.4: entry > max_size empties dynamic table cleanly without error */
            utility_hpack_set_max_size(&hp, 256U);
            assert(hp.count == 0U && hp.cur_size == 0U);
            assert(utility_hpack_dynamic_insert(&hp, "x-small", 7U, "ok", 2U) == UTILITY_SUCCESS);
            assert(hp.count == 1U);
            assert(utility_hpack_dynamic_insert(&hp, "x-huge", 6U, val_buf, 300U) == UTILITY_SUCCESS);
            assert(hp.count == 0U && hp.cur_size == 0U);
        }

        /* 15B: Live Loopback HTTP/2 Multiplexing (4 requests on 1 socket, MAX_CONCURRENT_STREAMS=2) */
        {
            uint16_t port = 0;
            int lfd = l0_bind_loopback_tcp(&port);
            h2_srv_t srv;
            pthread_t tid;
            utility_tri_cfg_t cfg;
            utility_net_session_t *sess;
            utility_net_req_t reqs[4];
            utility_net_resp_t resps[4];
            utility_mem_sink_t sinks[4];
            unsigned char bufs[4][64];
            char urls[4][128];
            int k;

            memset(&srv, 0, sizeof(srv));
            srv.listen_fd = lfd;
            srv.mode = 0;
            assert(pthread_create(&tid, NULL, h2_loopback_worker, &srv) == 0);

            utility_tri_cfg_init(&cfg);
            sess = utility_net_session_create(&cfg, UTILITY_PROTO_HTTP2);
            assert(sess != NULL);

            for (k = 0; k < 4; k++) {
                memset(&reqs[k], 0, sizeof(reqs[k]));
                sprintf(urls[k], "http://127.0.0.1:%u/pkg/%d", (unsigned int)port, k + 1);
                utility_mem_sink_init(&sinks[k], bufs[k], sizeof(bufs[k]));
                reqs[k].method = "GET";
                reqs[k].url = urls[k];
                reqs[k].body_sink = utility_mem_sink_write;
                reqs[k].body_sink_ctx = &sinks[k];
            }

            assert(utility_net_execute_batch(sess, reqs, resps, 4U) == UTILITY_SUCCESS);
            pthread_join(tid, NULL);

            assert(srv.accepted_conns == 1);
            assert(srv.preface_ok == 1);
            assert(srv.max_seen_concurrent == 2U);
            for (k = 0; k < 4; k++) {
                char expected[32];
                sprintf(expected, "h2-s%u-done", (unsigned int)(1 + 2 * k));
                assert(resps[k].status_code == 200);
                assert(resps[k].negotiated_proto == UTILITY_PROTO_HTTP2);
                assert(sinks[k].len == strlen(expected));
                assert(memcmp(bufs[k], expected, sinks[k].len) == 0);
            }

            utility_net_session_destroy(sess);
            close(lfd);
        }

        /* 15C: HTTP/2 GOAWAY handling */
        {
            uint16_t port = 0;
            int lfd = l0_bind_loopback_tcp(&port);
            h2_srv_t srv;
            pthread_t tid;
            utility_tri_cfg_t cfg;
            utility_net_session_t *sess;
            utility_net_req_t req;
            utility_net_resp_t resp;
            char url[128];

            memset(&srv, 0, sizeof(srv));
            srv.listen_fd = lfd;
            srv.mode = 1;
            assert(pthread_create(&tid, NULL, h2_loopback_worker, &srv) == 0);

            utility_tri_cfg_init(&cfg);
            sess = utility_net_session_create(&cfg, UTILITY_PROTO_HTTP2);
            assert(sess != NULL);
            sprintf(url, "http://127.0.0.1:%u/goaway", (unsigned int)port);
            memset(&req, 0, sizeof(req));
            req.url = url;
            assert(utility_net_execute(sess, &req, &resp) == UTILITY_ERR_NET);

            pthread_join(tid, NULL);
            utility_net_session_destroy(sess);
            close(lfd);
        }
    }

    /* TEST 16: RFC 9000 62-Bit QUIC VLQ + Packet/Stream + RFC 9114 HTTP/3 + RFC 9204 QPACK over UDP */
    {
        /* 16A: Guardrail 3 strict C89 62-bit VLQ boundary vectors + overflow rejection */
        static const struct {
            uint32_t hi;
            uint32_t lo;
            size_t   exp_len;
        } vlq_vecs[] = {
            { 0UL, 0UL, 1U },
            { 0UL, 63UL, 1U },
            { 0UL, 64UL, 2U },
            { 0UL, 16383UL, 2U },
            { 0UL, 16384UL, 4U },
            { 0UL, 1073741823UL, 4U },
            { 0UL, 1073741824UL, 8U },
            { UTILITY_QUIC_U62_MAX_HI, UTILITY_QUIC_U62_MAX_LO, 8U }
        };
        size_t vi;
        unsigned char vbuf[16];
        size_t vw = 0, vc = 0;
        utility_quic_u62_t vout;

        for (vi = 0; vi < sizeof(vlq_vecs) / sizeof(vlq_vecs[0]); vi++) {
            utility_quic_u62_t vin = utility_quic_u62_make(vlq_vecs[vi].hi, vlq_vecs[vi].lo);
            assert(utility_quic_vlq_encoded_len(vin) == vlq_vecs[vi].exp_len);
            assert(utility_quic_vlq_encode(vin, vbuf, sizeof(vbuf), &vw) == UTILITY_SUCCESS);
            assert(vw == vlq_vecs[vi].exp_len);
            assert(utility_quic_vlq_decode(vbuf, vw, &vout, &vc) == UTILITY_SUCCESS);
            assert(vc == vw && utility_quic_u62_eq(vin, vout) == 1);
        }
        /* Overflow >= 2^62 rejected */
        assert(utility_quic_vlq_encode(utility_quic_u62_make(0x40000000UL, 0UL), vbuf, sizeof(vbuf), &vw)
               == UTILITY_ERROR_INVALID_INPUT);

        /* Forbidden HTTP/2 setting ID (0x02) rejected in HTTP/3 SETTINGS */
        {
            static const unsigned char bad_h3_set[] = { 0x02U, 0x01U };
            utility_h3_settings_t bad_out;
            assert(utility_h3_settings_decode(bad_h3_set, sizeof(bad_h3_set), &bad_out) == UTILITY_ERR_PROTOCOL);
        }

        /* 16B: Live loopback UDP datagram carrying QUIC Long Header + STREAM + H3 SETTINGS/HEADERS/DATA/GOAWAY */
        {
            int sfd, cfd;
            struct sockaddr_in saddr, from_addr;
            socklen_t slen = (socklen_t)sizeof(saddr);
            socklen_t flen = (socklen_t)sizeof(from_addr);
            uint16_t uport;
            unsigned char dgram[1024];
            unsigned char h3_stream[512];
            unsigned char qpack_blk[256];
            unsigned char set_pay[64];
            unsigned char goaway_pay[16];
            unsigned char rx_buf[1024];
            size_t h3_pos = 0, dg_pos = 0, w = 0, qlen = 0, set_len = 0, ga_len = 0;
            ssize_t rlen;
            utility_h3_settings_t h3set;
            utility_h3_frame_hdr_t h3fh;
            utility_quic_pkt_hdr_t qpkt, qpkt_dec;
            utility_quic_stream_frame_t qsf, qsf_dec;
            static const utility_http_header_t h3_hdrs[5] = {
                { ":method", "GET" },
                { ":path", "/deb" },
                { ":scheme", "https" },
                { ":authority", "mirror.local" },
                { "user-agent", "arch-utils-h3" }
            };

            sfd = socket(AF_INET, SOCK_DGRAM, 0);
            assert(sfd >= 0);
            memset(&saddr, 0, sizeof(saddr));
            saddr.sin_family = AF_INET;
            saddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            saddr.sin_port = 0;
            assert(bind(sfd, (struct sockaddr *)&saddr, sizeof(saddr)) == 0);
            assert(getsockname(sfd, (struct sockaddr *)&saddr, &slen) == 0);
            uport = ntohs(saddr.sin_port);

            cfd = utility_h3_udp_connect("127.0.0.1", uport);
            assert(cfd >= 0);

            /* Build HTTP/3 stream payload: SETTINGS + HEADERS + DATA + GOAWAY */
            memset(&h3set, 0, sizeof(h3set));
            h3set.has_qpack_max_table = 1;
            h3set.qpack_max_table_capacity = utility_quic_u62_make(0UL, 0UL);
            h3set.has_max_field_section = 1;
            h3set.max_field_section_size = utility_quic_u62_make(0UL, 16384UL);
            assert(utility_h3_settings_encode(&h3set, set_pay, sizeof(set_pay), &set_len) == UTILITY_SUCCESS);
            memcpy(h3_stream + h3_pos, set_pay, set_len);
            h3_pos += set_len;

            assert(utility_qpack_encode_headers(h3_hdrs, 5U, qpack_blk, sizeof(qpack_blk), &qlen) == UTILITY_SUCCESS);
            h3fh.type = utility_quic_u62_make(0UL, UTILITY_H3_FRAME_HEADERS);
            h3fh.length = utility_quic_u62_make(0UL, (uint32_t)qlen);
            assert(utility_h3_frame_hdr_encode(&h3fh, h3_stream + h3_pos, sizeof(h3_stream) - h3_pos, &w) == UTILITY_SUCCESS);
            h3_pos += w;
            memcpy(h3_stream + h3_pos, qpack_blk, qlen);
            h3_pos += qlen;

            h3fh.type = utility_quic_u62_make(0UL, UTILITY_H3_FRAME_DATA);
            h3fh.length = utility_quic_u62_make(0UL, 7UL);
            assert(utility_h3_frame_hdr_encode(&h3fh, h3_stream + h3_pos, sizeof(h3_stream) - h3_pos, &w) == UTILITY_SUCCESS);
            h3_pos += w;
            memcpy(h3_stream + h3_pos, "h3-body", 7U);
            h3_pos += 7U;

            assert(utility_h3_goaway_encode(utility_quic_u62_make(0UL, 4UL), goaway_pay, sizeof(goaway_pay), &ga_len) == UTILITY_SUCCESS);
            memcpy(h3_stream + h3_pos, goaway_pay, ga_len);
            h3_pos += ga_len;

            /* Wrap in QUIC Long Header + QUIC STREAM frame and transmit over UDP */
            memset(&qpkt, 0, sizeof(qpkt));
            qpkt.is_long_header = 1;
            qpkt.long_pkt_type = UTILITY_QUIC_PKT_INITIAL;
            qpkt.version = UTILITY_QUIC_VERSION_1;
            qpkt.dcid_len = 8U;
            memcpy(qpkt.dcid, "DCID1234", 8U);
            qpkt.scid_len = 4U;
            memcpy(qpkt.scid, "SCID", 4U);
            assert(utility_quic_pkt_hdr_encode(&qpkt, dgram, sizeof(dgram), &w) == UTILITY_SUCCESS);
            dg_pos += w;

            memset(&qsf, 0, sizeof(qsf));
            qsf.stream_id = utility_quic_u62_make(0UL, 0UL);
            qsf.has_offset = 1;
            qsf.offset = utility_quic_u62_make(0UL, 0UL);
            qsf.has_length = 1;
            qsf.fin = 1;
            qsf.payload = h3_stream;
            qsf.payload_len = h3_pos;
            assert(utility_quic_stream_frame_encode(&qsf, dgram + dg_pos, sizeof(dgram) - dg_pos, &w) == UTILITY_SUCCESS);
            dg_pos += w;

            assert(utility_h3_udp_send(cfd, dgram, dg_pos, 1000) == (long)dg_pos);
            rlen = recvfrom(sfd, rx_buf, sizeof(rx_buf), 0, (struct sockaddr *)&from_addr, &flen);
            assert(rlen == (ssize_t)dg_pos);

            /* Decode on receiver side and verify every layer */
            {
                size_t off = 0, used = 0;
                const unsigned char *sp;
                size_t sl;
                size_t spos = 0;
                utility_h3_settings_t set_dec;
                qpack_obs_t qobs;
                utility_quic_u62_t ga_id;

                assert(utility_quic_pkt_hdr_decode(rx_buf, (size_t)rlen, 0U, &qpkt_dec, &used) == UTILITY_SUCCESS);
                assert(qpkt_dec.is_long_header == 1 && qpkt_dec.version == UTILITY_QUIC_VERSION_1);
                assert(qpkt_dec.dcid_len == 8U && memcmp(qpkt_dec.dcid, "DCID1234", 8U) == 0);
                off += used;

                assert(utility_quic_stream_frame_decode(rx_buf + off, (size_t)rlen - off, &qsf_dec, &used) == UTILITY_SUCCESS);
                assert(qsf_dec.fin == 1 && qsf_dec.payload_len == h3_pos);
                sp = qsf_dec.payload;
                sl = qsf_dec.payload_len;

                /* 1: SETTINGS */
                assert(utility_h3_frame_hdr_decode(sp + spos, sl - spos, &h3fh, &used) == UTILITY_SUCCESS);
                spos += used;
                assert(h3fh.type.lo == UTILITY_H3_FRAME_SETTINGS);
                assert(utility_h3_settings_decode(sp + spos, (size_t)h3fh.length.lo, &set_dec) == UTILITY_SUCCESS);
                assert(set_dec.has_max_field_section == 1 && set_dec.max_field_section_size.lo == 16384UL);
                spos += (size_t)h3fh.length.lo;

                /* 2: HEADERS (QPACK) */
                assert(utility_h3_frame_hdr_decode(sp + spos, sl - spos, &h3fh, &used) == UTILITY_SUCCESS);
                spos += used;
                assert(h3fh.type.lo == UTILITY_H3_FRAME_HEADERS);
                memset(&qobs, 0, sizeof(qobs));
                assert(utility_qpack_decode_headers(sp + spos, (size_t)h3fh.length.lo, on_qpack_field, &qobs) == UTILITY_SUCCESS);
                assert(qobs.count == 5 && qobs.saw_method_get && qobs.saw_path_deb && qobs.saw_custom_ua);
                spos += (size_t)h3fh.length.lo;

                /* 3: DATA */
                assert(utility_h3_frame_hdr_decode(sp + spos, sl - spos, &h3fh, &used) == UTILITY_SUCCESS);
                spos += used;
                assert(h3fh.type.lo == UTILITY_H3_FRAME_DATA && h3fh.length.lo == 7UL);
                assert(memcmp(sp + spos, "h3-body", 7U) == 0);
                spos += (size_t)h3fh.length.lo;

                /* 4: GOAWAY */
                assert(utility_h3_frame_hdr_decode(sp + spos, sl - spos, &h3fh, &used) == UTILITY_SUCCESS);
                spos += used;
                assert(h3fh.type.lo == UTILITY_H3_FRAME_GOAWAY);
                assert(utility_h3_goaway_decode(sp + spos, (size_t)h3fh.length.lo, &ga_id) == UTILITY_SUCCESS);
                assert(ga_id.hi == 0UL && ga_id.lo == 4UL);
            }

            /* Echo back a QUIC Short Header over UDP and verify utility_h3_udp_recv */
            {
                utility_quic_pkt_hdr_t sh, sh_dec;
                unsigned char sh_buf[32];
                size_t sh_len = 0, sh_used = 0;
                long recvd;

                memset(&sh, 0, sizeof(sh));
                sh.is_long_header = 0;
                sh.spin_bit = 1;
                sh.key_phase = 1;
                sh.dcid_len = 8U;
                memcpy(sh.dcid, "SHORTCID", 8U);
                assert(utility_quic_pkt_hdr_encode(&sh, sh_buf, sizeof(sh_buf), &sh_len) == UTILITY_SUCCESS);
                assert(sendto(sfd, sh_buf, sh_len, 0, (struct sockaddr *)&from_addr, flen) == (ssize_t)sh_len);

                recvd = utility_h3_udp_recv(cfd, rx_buf, sizeof(rx_buf), 1000);
                assert(recvd == (long)sh_len);
                assert(utility_quic_pkt_hdr_decode(rx_buf, (size_t)recvd, 8U, &sh_dec, &sh_used) == UTILITY_SUCCESS);
                assert(sh_dec.is_long_header == 0 && sh_dec.spin_bit == 1 && sh_dec.key_phase == 1);
                assert(memcmp(sh_dec.dcid, "SHORTCID", 8U) == 0);
            }

            close(cfd);
            close(sfd);
        }
    }

    /* TEST 17: Pluggable TLS VTable Seam (ALPN h2 Dispatch + Strict HTTPS Non-Downgrade) */
    {
        uint16_t port = 0;
        int lfd = l0_bind_loopback_tcp(&port);
        h2_srv_t srv;
        pthread_t tid;
        utility_tri_cfg_t cfg;
        utility_net_session_t *sess;
        utility_net_req_t req;
        utility_net_resp_t resp;
        utility_mem_sink_t ms;
        unsigned char body[64];
        char url[128];

        memset(&srv, 0, sizeof(srv));
        srv.listen_fd = lfd;
        srv.mode = 2;
        assert(pthread_create(&tid, NULL, h2_loopback_worker, &srv) == 0);

        utility_tri_cfg_init(&cfg);
        sess = utility_net_session_create(&cfg, UTILITY_PROTO_AUTO);
        assert(sess != NULL);
        utility_net_session_set_tls_driver(sess, &g_mock_tls_driver);

        g_mock_tls_connects = 0;
        g_mock_tls_last_sni[0] = '\0';
        sprintf(url, "https://127.0.0.1:%u/tls-alpn-h2", (unsigned int)port);
        utility_mem_sink_init(&ms, body, sizeof(body));
        memset(&req, 0, sizeof(req));
        req.method = "GET";
        req.url = url;
        req.body_sink = utility_mem_sink_write;
        req.body_sink_ctx = &ms;

        assert(utility_net_execute(sess, &req, &resp) == UTILITY_SUCCESS);
        pthread_join(tid, NULL);

        assert(g_mock_tls_connects == 1);
        assert(strcmp(g_mock_tls_last_sni, "127.0.0.1") == 0);
        assert(resp.status_code == 200);
        assert(resp.negotiated_proto == UTILITY_PROTO_HTTP2);
        assert(ms.len == 14U && memcmp(body, "tls-h2-payload", 14U) == 0);

        /* Detach TLS driver -> strict non-downgrade MUST return UTILITY_ERR_NOT_IMPLEMENTED */
        utility_net_session_set_tls_driver(sess, NULL);
        assert(utility_net_execute(sess, &req, &resp) == UTILITY_ERR_NOT_IMPLEMENTED);

        /* HTTP/3 without QUIC TLS driver MUST also return UTILITY_ERR_NOT_IMPLEMENTED */
        utility_net_session_destroy(sess);
        sess = utility_net_session_create(&cfg, UTILITY_PROTO_HTTP3);
        assert(sess != NULL);
        assert(utility_net_execute(sess, &req, &resp) == UTILITY_ERR_NOT_IMPLEMENTED);

        utility_net_session_destroy(sess);
        close(lfd);
    }

    /* TEST 18: Master arch-utils-config, Dynamic Path Expansion (~, ${VAR}, ${pwd}),
     *          ARCH_UTILS_CONFIG_PATH, Zero /var/lib, and Automatic Sysroot DB Re-Anchoring */
    {
        utility_tri_cfg_t cfg;
        utility_repo_paths_t paths;
        char exp_buf[UTILITY_CFG_PATH_MAX];
        char cwd_buf[UTILITY_CFG_PATH_MAX];
        char tmp_cfg_path[128];
        FILE *fp;

        /* 18A: Verify master arch-utils-config loads cleanly with /srv/lib only */
        assert(utility_tri_cfg_load_file(&cfg, "arch-utils-config") == UTILITY_SUCCESS);
        assert(strcmp(cfg.arch_utils_dir, "/srv/lib/arch-utils_dir") == 0);
        assert(strcmp(cfg.download_dir, "/srv/lib/arch-utils_dir/download_dir") == 0);
        assert(strcmp(cfg.control_dir, "/srv/lib/arch-utils_dir/control_dir") == 0);
        assert(strcmp(cfg.build_dir, "/srv/lib/arch-utils_dir/build_dir") == 0);
        assert(strcmp(cfg.install_dir, "/srv/lib/arch-utils_dir/install_dir") == 0);
        assert(strcmp(cfg.target_root, "/srv/lib/arch-utils_dir/install_dir") == 0);
        assert(strcmp(cfg.arch_utils_db, "/srv/lib/arch-utils_dir/arch-utils_db") == 0);
        assert(strcmp(cfg.target_sysroot, "/srv/lib/arch-utils_dir/target_sysroot") == 0);
        assert(strcmp(cfg.target_pkgs, "/srv/lib/arch-utils_dir/target_pkgs") == 0);
        assert(strcmp(cfg.target_arch, "amd64:x86_64-linux-gnu") == 0);
        assert(strcmp(cfg.target_triplet, "x86_64-linux-gnu") == 0);
        assert(cfg.clean_up == 1 && cfg.md5_checks == 1 && cfg.gpg_check == 0);
        assert(strcmp(cfg.dpkg_host, "auto") == 0);
        assert(strcmp(cfg.rpm_host, "auto") == 0);
        assert(strcmp(cfg.pacman_host, "auto") == 0);
        assert(strstr(cfg.arch_utils_dir, "/var/lib") == NULL);
        assert(strstr(cfg.arch_utils_db, "/var/lib") == NULL);
        assert(strstr(cfg.install_dir, "/var/lib") == NULL);
        assert(strcmp(cfg.mirror_url, "http://deb.debian.org/debian") == 0);
        assert(strcmp(cfg.fedora_mirror_url, "https://dl.fedoraproject.org/pub/fedora/linux/releases/43/Everything/x86_64/os") == 0);
        assert(cfg.has_rpm_repo_line == 1);
        assert(strcmp(cfg.arch_mirror_url, "http://geo.mirror.pkgbuild.com/core/os/x86_64") == 0);
        assert(strcmp(cfg.arch_repo_name, "core") == 0);
        assert(cfg.has_arch_repo_line == 1);
        assert(strcmp(cfg.suite, "trixie") == 0);
        assert(strcmp(cfg.component, "main") == 0);

        /* 18B: Dynamic expansion (~, ${VAR}, ${pwd}) */
        setenv("AU_TEST_ENV_DIR", "/srv/lib/custom_env", 1);
        assert(utility_tri_cfg_expand_path("${AU_TEST_ENV_DIR}/db/", exp_buf, sizeof(exp_buf)) == UTILITY_SUCCESS);
        assert(strcmp(exp_buf, "/srv/lib/custom_env/db") == 0);
        assert(getcwd(cwd_buf, sizeof(cwd_buf)) != NULL);
        assert(utility_tri_cfg_expand_path("${pwd}/stage/", exp_buf, sizeof(exp_buf)) == UTILITY_SUCCESS);
        assert(strncmp(exp_buf, cwd_buf, strlen(cwd_buf)) == 0);
        assert(strstr(exp_buf, "/stage") != NULL);
        setenv("HOME", "/tmp/au_home_test", 1);
        assert(utility_tri_cfg_expand_path("~/arch-utils_dir/", exp_buf, sizeof(exp_buf)) == UTILITY_SUCCESS);
        assert(strcmp(exp_buf, "/tmp/au_home_test/arch-utils_dir") == 0);

        /* 18C: ARCH_UTILS_CONFIG_PATH env loading */
        strcpy(tmp_cfg_path, "/tmp/au_l0_env_cfg.conf");
        fp = fopen(tmp_cfg_path, "w");
        assert(fp != NULL);
        fprintf(fp, "arch-utils_db=${AU_TEST_ENV_DIR}/db\ninstall_dir=/\n");
        fclose(fp);
        setenv(UTILITY_CONFIG_ENV_VAR, tmp_cfg_path, 1);
        assert(utility_tri_cfg_load_default(&cfg) == UTILITY_SUCCESS);
        assert(strcmp(cfg.arch_utils_db, "/srv/lib/custom_env/db") == 0);
        assert(utility_tri_cfg_resolve_paths(&cfg, UTILITY_DISTRO_DEBIAN, &paths) == UTILITY_SUCCESS);
        assert(strcmp(paths.base_dir, "/srv/lib/custom_env/db/deb") == 0);
        assert(utility_tri_cfg_resolve_paths(&cfg, UTILITY_DISTRO_FEDORA, &paths) == UTILITY_SUCCESS);
        assert(strcmp(paths.base_dir, "/srv/lib/custom_env/db/rpm") == 0);
        assert(utility_tri_cfg_resolve_paths(&cfg, UTILITY_DISTRO_ARCH, &paths) == UTILITY_SUCCESS);
        assert(strcmp(paths.base_dir, "/srv/lib/custom_env/db/arch") == 0);
        unsetenv(UTILITY_CONFIG_ENV_VAR);
        unsetenv("AU_TEST_ENV_DIR");
        remove(tmp_cfg_path);

        /* 18D: Target triplet parsing & automatic sysroot DB re-anchoring */
        utility_tri_cfg_init(&cfg);
        assert(utility_tri_cfg_set_target_spec(&cfg, "arm64:aarch64-linux-gnu", 1) == UTILITY_SUCCESS);
        assert(strcmp(cfg.arch, "arm64") == 0);
        assert(strcmp(cfg.target_triplet, "aarch64-linux-gnu") == 0);
        assert(strcmp(cfg.target_root, "/mnt/arch-utils/arm64") == 0);
        assert(utility_tri_cfg_resolve_paths(&cfg, UTILITY_DISTRO_DEBIAN, &paths) == UTILITY_SUCCESS);
        assert(strcmp(paths.base_dir, "/mnt/arch-utils/arm64/srv/lib/arch-utils_dir/arch-utils_db/deb") == 0);
        assert(strcmp(paths.installed_pkg_bin,
                      "/mnt/arch-utils/arm64/srv/lib/arch-utils_dir/arch-utils_db/deb/installed_pkg.bin") == 0);
    }

    /* TEST 19: Binary-Neutral Struct Alignment & White-Hat UI Theme Hook (Zero Runes Default) */
    {
        utility_ui_theme_t def_theme;
        utility_ui_theme_t custom_theme;
        char bar_default[256];
        char bar_custom[256];
        static const char *const custom_glyphs[2] = { "#", "*" };
        size_t idx;

        assert(sizeof(utility_pkg_record_t) == 560U);
        assert((sizeof(utility_pkg_record_t) % 8U) == 0U);
        assert(sizeof(utility_installed_record_t) == 496U);
        assert((sizeof(utility_installed_record_t) % 8U) == 0U);

        utility_ui_theme_arch_utils(&def_theme);
        assert(strcmp(def_theme.tool_name, "arch-utils") == 0);
        assert(def_theme.bar_glyphs == NULL);
        utility_ui_format_progress(&def_theme, "deb-pkg", 50.0, 0, bar_default, sizeof(bar_default));
        assert(strstr(bar_default, "deb-pkg") != NULL);
        assert(strstr(bar_default, "==========") != NULL);
        assert(strstr(bar_default, "50.0%") != NULL);
        /* Verify ZERO UTF-8 Runic block bytes (0xE1 0x9A / 0xE1 0x9B) in arch-utils UI */
        for (idx = 0; bar_default[idx] != '\0'; idx++) {
            assert((unsigned char)bar_default[idx] < 0x80U);
        }

        /* Upper-layer custom theme plug-in verification */
        custom_theme = def_theme;
        custom_theme.tool_name = "custom-upper";
        custom_theme.bar_glyphs = custom_glyphs;
        custom_theme.bar_glyph_count = 2U;
        utility_ui_format_progress(&custom_theme, "custom", 100.0, 0, bar_custom, sizeof(bar_custom));
        assert(strstr(bar_custom, "#*#*") != NULL);
        assert(strstr(bar_custom, "100.0%") != NULL);
    }

    /* TEST 20: Mandatory 3-Stage deb-pkg Flow
     *   Stage 1: Alt-root amd64 install + ELF & ld symlink reconciliation + installed DB + LIFO uninstall
     *   Stage 2: Cross-arch --target=arm64:aarch64-linux-gnu sysroot DB isolation & ArchGate ELF shield
     *   Stage 3: Live-root '/' double-latch verification */
    {
        unsigned char ctrl_tar[4096];
        unsigned char data_tar[8192];
        unsigned char elf_amd64[64];
        unsigned char elf_arm64[64];
        const char *deb_amd64 = "/tmp/au_stage_file_amd64.deb";
        const char *deb_arm64 = "/tmp/au_stage_file_arm64.deb";
        const char *root_amd64 = "/tmp/au_stage1_amd64";
        const char *root_arm64 = "/tmp/au_stage2_arm64";
        const char *ctrl_amd64 = "Package: file\nVersion: 5.45-3\nArchitecture: amd64\n";
        const char *ctrl_arm64 = "Package: file\nVersion: 5.45-3\nArchitecture: arm64\n";
        size_t clen, dlen;
        FILE *fp;
        utility_tri_cfg_t cfg1;
        utility_tri_cfg_t cfg2;
        utility_repo_paths_t p1;
        utility_repo_paths_t p2;
        utility_installed_record_t irec;
        char ac_matches[4][UTILITY_PKG_NAME_MAX];
        size_t ac_cnt = 0;
        struct stat st;

        make_elf64_le_hdr(elf_amd64, 62U);  /* EM_X86_64 */
        make_elf64_le_hdr(elf_arm64, 183U); /* EM_AARCH64 */

        /* Build synthetic amd64 'file' .deb with binary + multiarch ld-linux */
        clen = append_ustar_entry(ctrl_tar, 0, "./control", ctrl_amd64, strlen(ctrl_amd64));
        clen = finish_ustar(ctrl_tar, clen);
        dlen = append_ustar_entry(data_tar, 0, "./usr/bin/file", elf_amd64, sizeof(elf_amd64));
        dlen = append_ustar_entry(data_tar, dlen, "./lib/x86_64-linux-gnu/ld-linux-x86-64.so.2",
                                  elf_amd64, sizeof(elf_amd64));
        dlen = finish_ustar(data_tar, dlen);
        fp = fopen(deb_amd64, "wb");
        assert(fp != NULL);
        fwrite("!<arch>\n", 1, 8, fp);
        write_ar_member(fp, "debian-binary", "2.0\n", 4);
        write_ar_member(fp, "control.tar", ctrl_tar, clen);
        write_ar_member(fp, "data.tar", data_tar, dlen);
        fclose(fp);

        /* Build synthetic arm64 'file' .deb with binary + multiarch ld-linux */
        clen = append_ustar_entry(ctrl_tar, 0, "./control", ctrl_arm64, strlen(ctrl_arm64));
        clen = finish_ustar(ctrl_tar, clen);
        dlen = append_ustar_entry(data_tar, 0, "./usr/bin/file", elf_arm64, sizeof(elf_arm64));
        dlen = append_ustar_entry(data_tar, dlen, "./lib/aarch64-linux-gnu/ld-linux-aarch64.so.1",
                                  elf_arm64, sizeof(elf_arm64));
        dlen = finish_ustar(data_tar, dlen);
        fp = fopen(deb_arm64, "wb");
        assert(fp != NULL);
        fwrite("!<arch>\n", 1, 8, fp);
        write_ar_member(fp, "debian-binary", "2.0\n", 4);
        write_ar_member(fp, "control.tar", ctrl_tar, clen);
        write_ar_member(fp, "data.tar", data_tar, dlen);
        fclose(fp);

        /* Stage 1: Alt-root amd64 install + ELF & ld symlink + installed DB + LIFO uninstall */
        utility_tri_cfg_init(&cfg1);
        assert(utility_tri_cfg_set_kv(&cfg1, "install_dir", root_amd64, NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_target_spec(&cfg1, "amd64:x86_64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&cfg1, UTILITY_DISTRO_DEBIAN, &p1) == UTILITY_SUCCESS);
        assert(strcmp(p1.base_dir, "/tmp/au_stage1_amd64/srv/lib/arch-utils_dir/arch-utils_db/deb") == 0);

        assert(utility_tri_pkg_install_primitive(&cfg1, UTILITY_DISTRO_DEBIAN, deb_amd64, NULL, "amd64") == UTILITY_SUCCESS);
        assert(stat("/tmp/au_stage1_amd64/usr/bin/file", &st) == 0);
        assert(stat("/tmp/au_stage1_amd64/lib64/ld-linux-x86-64.so.2", &st) == 0);
        assert(utility_installed_pkg_lookup(p1.installed_pkg_bin, "file", &irec) == UTILITY_SUCCESS);
        assert(strcmp(irec.version, "5.45-3") == 0 && strcmp(irec.arch, "amd64") == 0);
        assert(utility_autocomplete_prefix(p1.installed_autocomplete_bin, "fi", ac_matches, 4, &ac_cnt) == UTILITY_SUCCESS);
        assert(ac_cnt == 1 && strcmp(ac_matches[0], "file") == 0);

        /* LIFO uninstall removes extracted files & installed DB entry */
        assert(utility_tri_pkg_remove_primitive(&cfg1, UTILITY_DISTRO_DEBIAN, "file") == UTILITY_SUCCESS);
        assert(stat("/tmp/au_stage1_amd64/usr/bin/file", &st) != 0);
        assert(utility_installed_pkg_lookup(p1.installed_pkg_bin, "file", &irec) != UTILITY_SUCCESS);

        /* Stage 2: Cross-arch arm64:aarch64-linux-gnu isolation + ArchGate ELF rejection */
        utility_tri_cfg_init(&cfg2);
        assert(utility_tri_cfg_set_target_spec(&cfg2, "arm64:aarch64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_kv(&cfg2, "install_dir", root_arm64, NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&cfg2, UTILITY_DISTRO_DEBIAN, &p2) == UTILITY_SUCCESS);
        assert(strcmp(p2.base_dir, "/tmp/au_stage2_arm64/srv/lib/arch-utils_dir/arch-utils_db/deb") == 0);

        /* ArchGate MUST block amd64 .deb into arm64 sysroot with ZERO disk touch */
        assert(utility_tri_pkg_install_primitive(&cfg2, UTILITY_DISTRO_DEBIAN, deb_amd64, NULL, "arm64") == UTILITY_ERR_ARCH_MISMATCH);
        assert(stat("/tmp/au_stage2_arm64/usr/bin/file", &st) != 0);

        /* Valid arm64 .deb succeeds, reconciles arm64 ld symlink, and isolates DB inside arm64 sysroot */
        assert(utility_tri_pkg_install_primitive(&cfg2, UTILITY_DISTRO_DEBIAN, deb_arm64, NULL, "arm64") == UTILITY_SUCCESS);
        assert(stat("/tmp/au_stage2_arm64/usr/bin/file", &st) == 0);
        assert(stat("/tmp/au_stage2_arm64/lib/ld-linux-aarch64.so.1", &st) == 0);
        assert(utility_installed_pkg_lookup(p2.installed_pkg_bin, "file", &irec) == UTILITY_SUCCESS);
        assert(strcmp(irec.arch, "arm64") == 0);
        /* Stage 1 DB remains completely untouched by Stage 2 */
        assert(utility_installed_pkg_lookup(p1.installed_pkg_bin, "file", &irec) != UTILITY_SUCCESS);
        assert(utility_tri_pkg_remove_primitive(&cfg2, UTILITY_DISTRO_DEBIAN, "file") == UTILITY_SUCCESS);

        /* Stage 3: Live-root '/' double-latch check */
        {
            utility_tri_cfg_t live_cfg;
            int is_live = 0;
            utility_tri_cfg_init(&live_cfg);
            assert(utility_tri_cfg_set_kv(&live_cfg, "install_dir", "/", NULL) == UTILITY_SUCCESS);
            unsetenv(UTILITY_LIVE_ROOT_ENV_VAR);
            assert(utility_tri_cfg_check_live_root(&live_cfg, &is_live) == UTILITY_ERR_LIVE_ROOT_BLOCKED);
            assert(is_live == 1);
            live_cfg.allow_live_root = 1;
            assert(utility_tri_cfg_check_live_root(&live_cfg, &is_live) == UTILITY_ERR_LIVE_ROOT_BLOCKED);
            setenv(UTILITY_LIVE_ROOT_ENV_VAR, "1", 1);
            assert(utility_tri_cfg_check_live_root(&live_cfg, &is_live) == UTILITY_SUCCESS);
            unsetenv(UTILITY_LIVE_ROOT_ENV_VAR);
        }

        remove(deb_amd64);
        remove(deb_arm64);
        (void)unlink("/tmp/au_stage1_amd64/lib64/ld-linux-x86-64.so.2");
        (void)unlink("/tmp/au_stage2_arm64/lib/ld-linux-aarch64.so.1");
    }

    /* TEST 21: Authentic RPM EVR Version Comparator (epoch, ~, ^, numeric vs alpha) */
    {
        assert(utility_tri_pkg_vercmp("1.0~rc1", "1.0", UTILITY_PKG_FORMAT_RPM) < 0);
        assert(utility_tri_pkg_vercmp("1.0~beta1", "1.0~rc1", UTILITY_PKG_FORMAT_RPM) < 0);
        assert(utility_tri_pkg_vercmp("1.0^20260101git", "1.0", UTILITY_PKG_FORMAT_RPM) > 0);
        assert(utility_tri_pkg_vercmp("1.0^20260101git", "1.0.1", UTILITY_PKG_FORMAT_RPM) < 0);
        assert(utility_tri_pkg_vercmp("1:1.0-1", "2.0-1", UTILITY_PKG_FORMAT_RPM) > 0);
        assert(utility_tri_pkg_vercmp("0:2.10-1.fc41", "2.2-1.fc41", UTILITY_PKG_FORMAT_RPM) > 0);
        assert(utility_tri_pkg_vercmp("1.0-1", "1.0-a", UTILITY_PKG_FORMAT_RPM) > 0);
        assert(utility_tri_pkg_vercmp("5.45-3.fc41", "5.45-3.fc41", UTILITY_PKG_FORMAT_RPM) == 0);
    }

    /* TEST 22: RPM Repodata Sync (Local primary.xml.gz + Loopback HTTP repomd.xml + repodata_hook Seam) */
    {
        static const char *const xml_parts[4] = {
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<metadata xmlns=\"http://linux.duke.edu/metadata/common\" packages=\"3\">\n",
            "  <package type=\"rpm\">\n"
            "    <name>file</name><arch>x86_64</arch>\n"
            "    <version epoch=\"0\" ver=\"5.45\" rel=\"3.fc41\"/>\n"
            "    <checksum type=\"sha256\" pkgid=\"YES\">aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa</checksum>\n"
            "    <summary>A utility for determining file types</summary>\n"
            "    <size package=\"78432\" installed=\"145000\" archive=\"146000\"/>\n"
            "    <location href=\"Packages/f/file-5.45-3.fc41.x86_64.rpm\"/>\n"
            "  </package>\n",
            "  <package type=\"rpm\">\n"
            "    <name>findutils</name><arch>x86_64</arch>\n"
            "    <version epoch=\"1\" ver=\"4.10.0\" rel=\"4.fc41\"/>\n"
            "    <checksum type=\"sha256\" pkgid=\"YES\">bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb</checksum>\n"
            "    <summary>The GNU versions of find utilities</summary>\n"
            "    <size package=\"540000\" installed=\"1800000\" archive=\"1810000\"/>\n"
            "    <location href=\"Packages/f/findutils-4.10.0-4.fc41.x86_64.rpm\"/>\n"
            "  </package>\n",
            "  <package type=\"rpm\">\n"
            "    <name>bash</name><arch>x86_64</arch>\n"
            "    <version epoch=\"0\" ver=\"5.2.32\" rel=\"1.fc41\"/>\n"
            "    <checksum type=\"sha256\" pkgid=\"YES\">cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc</checksum>\n"
            "    <summary>The GNU Bourne Again shell</summary>\n"
            "    <size package=\"1850000\" installed=\"8200000\" archive=\"8210000\"/>\n"
            "    <location href=\"Packages/b/bash-5.2.32-1.fc41.x86_64.rpm\"/>\n"
            "  </package>\n"
            "</metadata>\n"
        };
        char primary_xml[4096];
        size_t pi;
        unsigned char *gz_xml = (unsigned char *)malloc(8192U);
        size_t gz_len;
        const char *local_xml_gz = "/tmp/au_rpm_test_primary.xml.gz";
        const char *rpm_stage_root = "/tmp/au_rpm_sync_stage";
        FILE *fp;
        utility_tri_cfg_t rcfg;
        utility_repo_paths_t rpaths;
        const utility_tri_repo_ops_t *rpm_ops = utility_tri_pkg_get_ops(UTILITY_DISTRO_FEDORA);
        uint32_t pkg_cnt = 0U;
        utility_pkg_record_t rec;
        char ac_matches[8][UTILITY_PKG_NAME_MAX];
        size_t ac_cnt = 0U;
        uint16_t port = 0U;
        int lfd;
        rpm_repo_srv_t rsrv;
        pthread_t tid;
        char mirror_buf[128];
        rpm_hook_obs_t obs;
        utility_rpm_hooks_t hooks;

        primary_xml[0] = '\0';
        for (pi = 0U; pi < 4U; pi++) {
            strcat(primary_xml, xml_parts[pi]);
        }

        assert(gz_xml != NULL && rpm_ops != NULL);
        gz_len = compress_gzip_mem((const unsigned char *)primary_xml, strlen(primary_xml), gz_xml, 8192U);
        assert(gz_len > 18U);

        fp = fopen(local_xml_gz, "wb");
        assert(fp != NULL);
        fwrite(gz_xml, 1U, gz_len, fp);
        fclose(fp);

        utility_tri_cfg_init(&rcfg);
        assert(utility_tri_cfg_set_kv(&rcfg, "install_dir", rpm_stage_root, NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_target_spec(&rcfg, "amd64:x86_64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&rcfg, UTILITY_DISTRO_FEDORA, &rpaths) == UTILITY_SUCCESS);

        /* 22A: Direct local primary.xml.gz indexing */
        assert(rpm_ops->index_from_file(&rcfg, local_xml_gz, &pkg_cnt) == UTILITY_SUCCESS);
        assert(pkg_cnt == 3U);
        assert(utility_pkginfo_lookup(rpaths.pkginfo_bin, "file", &rec) == UTILITY_SUCCESS);
        assert(strcmp(rec.version, "5.45-3.fc41") == 0);
        assert(strcmp(rec.arch, "x86_64") == 0);
        assert(utility_pkginfo_lookup(rpaths.pkginfo_bin, "findutils", &rec) == UTILITY_SUCCESS);
        assert(strcmp(rec.version, "1:4.10.0-4.fc41") == 0);
        assert(utility_autocomplete_prefix(rpaths.autocomplete_bin, "fi", ac_matches, 8U, &ac_cnt) == UTILITY_SUCCESS);
        assert(ac_cnt == 2U);
        assert(strcmp(ac_matches[0], "file") == 0 && strcmp(ac_matches[1], "findutils") == 0);

        /* 22B: Loopback HTTP rpm_sync_index() + repodata_hook seam + build_download_jobs() */
        lfd = l0_bind_loopback_tcp(&port);
        rsrv.listen_fd = lfd;
        rsrv.primary_gz = gz_xml;
        rsrv.primary_gz_len = gz_len;
        assert(pthread_create(&tid, NULL, rpm_repo_loopback_worker, &rsrv) == 0);

        memset(&obs, 0, sizeof(obs));
        memset(&hooks, 0, sizeof(hooks));
        hooks.repodata_hook = on_test_rpm_repodata;
        hooks.repodata_ctx = &obs;
        utility_tri_pkg_rpm_set_hooks(&hooks);

        sprintf(mirror_buf, "http://127.0.0.1:%u/fedora/41/x86_64/os", (unsigned int)port);
        assert(utility_tri_cfg_set_kv(&rcfg, "fedora_mirror_url", mirror_buf, NULL) == UTILITY_SUCCESS);
        pkg_cnt = 0U;
        assert(utility_tri_pkg_sync_index(&rcfg, UTILITY_DISTRO_FEDORA, NULL, NULL, &pkg_cnt) == UTILITY_SUCCESS);
        pthread_join(tid, NULL);
        close(lfd);
        utility_tri_pkg_rpm_set_hooks(NULL);

        assert(pkg_cnt == 3U);
        assert(obs.repodata_calls >= 1 && strcmp(obs.last_repodata_type, "filelists") == 0);

        /* Verify build_download_jobs() produces exact mirror URL + SHA256 */
        {
            const char *want[1];
            utility_dl_job_t jobs[1];
            char urls[1][UTILITY_CFG_URL_MAX];
            char dests[1][UTILITY_CFG_PATH_MAX];
            char shas[1][65];
            size_t jcnt = 0U;
            want[0] = "file";
            assert(rpm_ops->build_download_jobs(&rcfg, want, 1U, jobs, urls, dests, shas, &jcnt) == UTILITY_SUCCESS);
            assert(jcnt == 1U);
            assert(strstr(urls[0], "/fedora/41/x86_64/os/Packages/f/file-5.45-3.fc41.x86_64.rpm") != NULL);
            assert(strcmp(shas[0], "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == 0);
        }

        remove(local_xml_gz);
        free(gz_xml);
    }

    /* TEST 23: Mandatory 3-Stage rpm-pkg Flow + All Guardrails
     *   Stage 1: Alt-root amd64 gzip .rpm with 2501B unaligned signature skip, omitted tag 1125
     *            payload magic fallback, nlink=2 deferred-payload CPIO hardlinked ELF binary,
     *            verify_sig + policy_hook seams, FHS ld-linux reconciliation, DB & LIFO remove
     *   Stage 2: Cross-arch arm64:aarch64-linux-gnu zstd .rpm + ArchGate ELF shield + noarch ELF trap
     *   Stage 3: Live-root '/' double-latch check on Fedora RPM install & remove */
    {
        unsigned char cpio_buf[16384];
        unsigned char elf_amd64[64];
        unsigned char elf_arm64[64];
        const char *rpm_amd64 = "/tmp/au_rpm_stage_file_amd64.rpm";
        const char *rpm_arm64 = "/tmp/au_rpm_stage_file_arm64.rpm";
        const char *rpm_noarch_bad = "/tmp/au_rpm_stage_noarch_elf.rpm";
        const char *root_amd64 = "/tmp/au_rpm_stage1_amd64";
        const char *root_arm64 = "/tmp/au_rpm_stage2_arm64";
        size_t clen;
        utility_tri_cfg_t cfg1;
        utility_tri_cfg_t cfg2;
        utility_repo_paths_t p1;
        utility_repo_paths_t p2;
        utility_installed_record_t irec;
        struct stat st1, st2, st_ld;
        rpm_hook_obs_t obs;
        utility_rpm_hooks_t hooks;

        make_elf64_le_hdr(elf_amd64, 62U);  /* EM_X86_64 */
        make_elf64_le_hdr(elf_arm64, 183U); /* EM_AARCH64 */

        /* Stage 1 synthetic amd64 .rpm:
         * - 2501B unaligned OpenPGP-style signature store (padded to 2504B dynamically)
         * - Tag 1125 omitted (forces leading payload magic-byte sniff for gzip 1F 8B)
         * - SVR4 newc deferred-payload hardlink pair (ino=777, nlink=2):
         *     1st entry ./usr/bin/rpmhard_a has filesize=0
         *     2nd entry ./usr/bin/rpmhard_b carries the 64-byte amd64 ELF payload
         * - Plus ./lib/x86_64-linux-gnu/ld-linux-x86-64.so.2 for FHS ld reconciliation */
        clen = 0U;
        clen = append_cpio_newc_entry(cpio_buf, clen, "./usr/bin/rpmhard_a", 777U, 0100755U, 2U, NULL, 0U);
        clen = append_cpio_newc_entry(cpio_buf, clen, "./usr/bin/rpmhard_b", 777U, 0100755U, 2U, elf_amd64, sizeof(elf_amd64));
        clen = append_cpio_newc_entry(cpio_buf, clen, "./lib/x86_64-linux-gnu/ld-linux-x86-64.so.2", 778U, 0100755U, 1U, elf_amd64, sizeof(elf_amd64));
        clen = finish_cpio_newc(cpio_buf, clen);
        write_synthetic_rpm(rpm_amd64, "rpmhard", "2.1", "4.fc41", "x86_64", cpio_buf, clen, 0, 1, 2501U);

        /* Stage 2 synthetic arm64 zstd .rpm */
        clen = 0U;
        clen = append_cpio_newc_entry(cpio_buf, clen, "./usr/bin/rpmarm", 801U, 0100755U, 1U, elf_arm64, sizeof(elf_arm64));
        clen = append_cpio_newc_entry(cpio_buf, clen, "./lib/aarch64-linux-gnu/ld-linux-aarch64.so.1", 802U, 0100755U, 1U, elf_arm64, sizeof(elf_arm64));
        clen = finish_cpio_newc(cpio_buf, clen);
        write_synthetic_rpm(rpm_arm64, "rpmarm", "3.0", "1.fc41", "aarch64", cpio_buf, clen, 1, 0, 64U);

        /* Malicious noarch .rpm smuggling a native ELF binary -> ArchGate MUST reject */
        clen = 0U;
        clen = append_cpio_newc_entry(cpio_buf, clen, "./usr/bin/sneaky_elf", 901U, 0100755U, 1U, elf_amd64, sizeof(elf_amd64));
        clen = finish_cpio_newc(cpio_buf, clen);
        write_synthetic_rpm(rpm_noarch_bad, "sneaky", "1.0", "1.fc41", "noarch", cpio_buf, clen, 0, 0, 32U);

        /* Run Stage 1 with verify_sig + policy_hook seams enabled */
        memset(&obs, 0, sizeof(obs));
        memset(&hooks, 0, sizeof(hooks));
        hooks.verify_sig = on_test_rpm_sig;
        hooks.verify_sig_ctx = &obs;
        hooks.policy_hook = on_test_rpm_policy;
        hooks.policy_ctx = &obs;
        utility_tri_pkg_rpm_set_hooks(&hooks);

        utility_tri_cfg_init(&cfg1);
        assert(utility_tri_cfg_set_kv(&cfg1, "install_dir", root_amd64, NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_target_spec(&cfg1, "amd64:x86_64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&cfg1, UTILITY_DISTRO_FEDORA, &p1) == UTILITY_SUCCESS);
        assert(strcmp(p1.base_dir, "/tmp/au_rpm_stage1_amd64/srv/lib/arch-utils_dir/arch-utils_db/rpm") == 0);

        assert(utility_tri_pkg_install_primitive(&cfg1, UTILITY_DISTRO_FEDORA, rpm_amd64, NULL, "amd64") == UTILITY_SUCCESS);
        utility_tri_pkg_rpm_set_hooks(NULL);

        /* Verify extension seams fired + dynamic 8-byte signature padding worked (16 + 2501 -> 2520) */
        assert(obs.sig_calls == 1 && obs.saw_pgp == 1);
        assert(obs.last_sig_aligned == 16U + 2504U);
        assert(obs.policy_calls >= 2);

        /* Verify CPIO nlink=2 deferred-payload hardlink materialization (BOTH files 64 bytes & same inode!) */
        assert(stat("/tmp/au_rpm_stage1_amd64/usr/bin/rpmhard_a", &st1) == 0);
        assert(stat("/tmp/au_rpm_stage1_amd64/usr/bin/rpmhard_b", &st2) == 0);
        assert(st1.st_size == 64 && st2.st_size == 64);
        assert(st1.st_ino == st2.st_ino && st1.st_nlink >= 2);
        assert(stat("/tmp/au_rpm_stage1_amd64/lib64/ld-linux-x86-64.so.2", &st_ld) == 0);

        /* Verify installed_pkg.bin & installed_autocomplete.bin under /srv/lib */
        assert(utility_installed_pkg_lookup(p1.installed_pkg_bin, "rpmhard", &irec) == UTILITY_SUCCESS);
        assert(strcmp(irec.version, "2.1-4.fc41") == 0 && strcmp(irec.arch, "x86_64") == 0);

        /* Verify LIFO uninstall cleanly removes both hardlinks & DB record */
        assert(utility_tri_pkg_remove_primitive(&cfg1, UTILITY_DISTRO_FEDORA, "rpmhard") == UTILITY_SUCCESS);
        assert(stat("/tmp/au_rpm_stage1_amd64/usr/bin/rpmhard_a", &st1) != 0);
        assert(stat("/tmp/au_rpm_stage1_amd64/usr/bin/rpmhard_b", &st2) != 0);
        assert(utility_installed_pkg_lookup(p1.installed_pkg_bin, "rpmhard", &irec) != UTILITY_SUCCESS);

        /* Stage 2: Cross-arch arm64:aarch64-linux-gnu zstd .rpm + ArchGate shields */
        utility_tri_cfg_init(&cfg2);
        assert(utility_tri_cfg_set_target_spec(&cfg2, "arm64:aarch64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_kv(&cfg2, "install_dir", root_arm64, NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&cfg2, UTILITY_DISTRO_FEDORA, &p2) == UTILITY_SUCCESS);

        /* ArchGate MUST reject amd64 .rpm on arm64 target with ZERO disk touch */
        assert(utility_tri_pkg_install_primitive(&cfg2, UTILITY_DISTRO_FEDORA, rpm_amd64, NULL, "arm64") == UTILITY_ERR_ARCH_MISMATCH);
        assert(stat("/tmp/au_rpm_stage2_arm64/usr/bin/rpmhard_b", &st1) != 0);

        /* ArchGate MUST reject noarch .rpm smuggling native ELF with ZERO disk touch */
        assert(utility_tri_pkg_install_primitive(&cfg2, UTILITY_DISTRO_FEDORA, rpm_noarch_bad, NULL, "arm64") == UTILITY_ERR_ARCH_MISMATCH);
        assert(stat("/tmp/au_rpm_stage2_arm64/usr/bin/sneaky_elf", &st1) != 0);

        /* Valid arm64 zstd .rpm installs cleanly & isolates DB inside arm64 sysroot */
        assert(utility_tri_pkg_install_primitive(&cfg2, UTILITY_DISTRO_FEDORA, rpm_arm64, NULL, "arm64") == UTILITY_SUCCESS);
        assert(stat("/tmp/au_rpm_stage2_arm64/usr/bin/rpmarm", &st1) == 0 && st1.st_size == 64);
        assert(stat("/tmp/au_rpm_stage2_arm64/lib/ld-linux-aarch64.so.1", &st_ld) == 0);
        assert(utility_installed_pkg_lookup(p2.installed_pkg_bin, "rpmarm", &irec) == UTILITY_SUCCESS);
        assert(strcmp(irec.arch, "aarch64") == 0);
        assert(utility_installed_pkg_lookup(p1.installed_pkg_bin, "rpmarm", &irec) != UTILITY_SUCCESS);
        assert(utility_tri_pkg_remove_primitive(&cfg2, UTILITY_DISTRO_FEDORA, "rpmarm") == UTILITY_SUCCESS);
        assert(stat("/tmp/au_rpm_stage2_arm64/usr/bin/rpmarm", &st1) != 0);

        /* Stage 3: Live-root '/' double-latch check on Fedora RPM install & remove */
        {
            utility_tri_cfg_t live_cfg;
            utility_tri_cfg_init(&live_cfg);
            assert(utility_tri_cfg_set_kv(&live_cfg, "install_dir", "/", NULL) == UTILITY_SUCCESS);
            unsetenv(UTILITY_LIVE_ROOT_ENV_VAR);
            assert(utility_tri_pkg_install_primitive(&live_cfg, UTILITY_DISTRO_FEDORA, rpm_amd64, NULL, "amd64") == UTILITY_ERR_LIVE_ROOT_BLOCKED);
            assert(utility_tri_pkg_remove_primitive(&live_cfg, UTILITY_DISTRO_FEDORA, "rpmhard") == UTILITY_ERR_LIVE_ROOT_BLOCKED);
        }

        remove(rpm_amd64);
        remove(rpm_arm64);
        remove(rpm_noarch_bad);
        (void)unlink("/tmp/au_rpm_stage1_amd64/lib64/ld-linux-x86-64.so.2");
        (void)unlink("/tmp/au_rpm_stage2_arm64/lib/ld-linux-aarch64.so.1");
    }

    /* TEST 24: Unified Context-Aware Dropdown Shell Completion Engine (COMP_LINE / COMP_POINT) */
    {
        utility_tri_cfg_t ccfg;
        utility_repo_paths_t cpaths;
        utility_installed_record_t irec;
        const char *tmp_out = "/tmp/au_rpm_comp_out.txt";
        char line_buf[512];
        char comp_buf[2048];
        FILE *fp;
        size_t nread;

        utility_tri_cfg_init(&ccfg);
        assert(utility_tri_cfg_set_kv(&ccfg, "install_dir", "/tmp/au_rpm_sync_stage", NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_target_spec(&ccfg, "amd64:x86_64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&ccfg, UTILITY_DISTRO_FEDORA, &cpaths) == UTILITY_SUCCESS);

        /* Seed one installed RPM record for --uninstall completion */
        memset(&irec, 0, sizeof(irec));
        strcpy(irec.name, "rpmtestpkg");
        strcpy(irec.version, "1.0-1.fc41");
        strcpy(irec.arch, "amd64");
        assert(utility_tri_pkg_record_installed(&cpaths, &irec) == UTILITY_SUCCESS);

        /* 24A: Multi-arch --target=arm64: triplet dropdown (preserves '=' and ':') */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "arch-utils --target=arm64:");
        assert(utility_tri_pkg_complete_line(&ccfg, UTILITY_DISTRO_FEDORA, UTILITY_COMPLETE_MODE_ARCHUTILS,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "--target=arm64:aarch64-linux-gnu") != NULL);

        /* 24B: Repo mmap autocomplete + duplicate suppression for rpm-pkg --install */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "arch-utils --root=/tmp/au_rpm_sync_stage rpm-pkg --install file f");
        assert(utility_tri_pkg_complete_line(&ccfg, UTILITY_DISTRO_DEBIAN, UTILITY_COMPLETE_MODE_ARCHUTILS,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "findutils") != NULL);
        /* 'file' already appeared on the command line -> MUST be suppressed */
        assert(strstr(comp_buf, "file\n") == NULL);

        /* 24C: Installed mmap autocomplete for util_dvf remove */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "util_dvf --root=/tmp/au_rpm_sync_stage remove rpm");
        assert(utility_tri_pkg_complete_line(&ccfg, UTILITY_DISTRO_FEDORA, UTILITY_COMPLETE_MODE_DVF,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "rpmtestpkg") != NULL);

        /* 24D: Completion script generator outputs COMP_LINE/COMP_POINT dropdown hook */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        utility_tri_pkg_print_completion_script("util_dvf", fp);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "COMP_LINE") != NULL && strstr(comp_buf, "--complete-line") != NULL);

        assert(utility_tri_pkg_remove_installed(&cpaths, "rpmtestpkg") == UTILITY_SUCCESS);
        remove(tmp_out);
    }

    /* TEST 25: Authentic ALPM / Arch libalpm vercmp Semantics */
    {
        assert(utility_tri_pkg_vercmp("1.0a", "1.0", UTILITY_PKG_FORMAT_ALPM) < 0);
        assert(utility_tri_pkg_vercmp("1.0rc1", "1.0", UTILITY_PKG_FORMAT_ALPM) < 0);
        assert(utility_tri_pkg_vercmp("1.0", "1.0.a", UTILITY_PKG_FORMAT_ALPM) < 0);
        assert(utility_tri_pkg_vercmp("1.0.a", "1.0.1", UTILITY_PKG_FORMAT_ALPM) < 0);
        assert(utility_tri_pkg_vercmp("1:1.0-1", "2.0-1", UTILITY_PKG_FORMAT_ALPM) > 0);
        assert(utility_tri_pkg_vercmp("5.2.32-2", "5.2.32-1", UTILITY_PKG_FORMAT_ALPM) > 0);
        assert(utility_tri_pkg_vercmp("5.2.32", "5.2.32-1", UTILITY_PKG_FORMAT_ALPM) == 0);
        assert(utility_tri_pkg_vercmp("1.10-1", "1.2-1", UTILITY_PKG_FORMAT_ALPM) > 0);
    }

    /* TEST 26: Arch ALPM core.db Sync (Local .db.tar.gz + Loopback HTTP + db_hook Seam) */
    {
        static const char desc_bash[] =
            "%FILENAME%\nbash-5.2.32-1-x86_64.pkg.tar.zst\n\n"
            "%NAME%\nbash\n\n"
            "%VERSION%\n5.2.32-1\n\n"
            "%CSIZE%\n1850000\n\n"
            "%SHA256SUM%\n1111111111111111111111111111111111111111111111111111111111111111\n\n"
            "%ARCH%\nx86_64\n\n";
        static const char desc_file[] =
            "%FILENAME%\nfile-5.45-1-x86_64.pkg.tar.zst\n\n"
            "%NAME%\nfile\n\n"
            "%VERSION%\n5.45-1\n\n"
            "%CSIZE%\n410000\n\n"
            "%SHA256SUM%\n2222222222222222222222222222222222222222222222222222222222222222\n\n"
            "%ARCH%\nx86_64\n\n";
        static const char desc_findutils[] =
            "%FILENAME%\nfindutils-4.10.0-1-x86_64.pkg.tar.zst\n\n"
            "%NAME%\nfindutils\n\n"
            "%VERSION%\n4.10.0-1\n\n"
            "%CSIZE%\n520000\n\n"
            "%SHA256SUM%\n3333333333333333333333333333333333333333333333333333333333333333\n\n"
            "%ARCH%\nx86_64\n\n";
        unsigned char *db_tar = (unsigned char *)malloc(16384U);
        unsigned char *db_gz = (unsigned char *)malloc(16384U);
        size_t tlen = 0U, gz_len;
        const char *local_db = "/tmp/au_arch_test_core.db.tar.gz";
        const char *arch_stage = "/tmp/au_arch_sync_stage";
        FILE *fp;
        utility_tri_cfg_t acfg;
        utility_repo_paths_t apaths;
        const utility_tri_repo_ops_t *alpm_ops = utility_tri_pkg_get_ops(UTILITY_DISTRO_ARCH);
        uint32_t pkg_cnt = 0U;
        utility_pkg_record_t rec;
        char ac_matches[8][UTILITY_PKG_NAME_MAX];
        size_t ac_cnt = 0U;
        uint16_t port = 0U;
        int lfd;
        alpm_repo_srv_t asrv;
        pthread_t tid;
        char mirror_buf[128];
        alpm_hook_obs_t obs;
        utility_alpm_hooks_t hooks;

        assert(db_tar != NULL && db_gz != NULL && alpm_ops != NULL);
        tlen = append_ustar_entry(db_tar, tlen, "bash-5.2.32-1/desc", desc_bash, strlen(desc_bash));
        tlen = append_ustar_entry(db_tar, tlen, "file-5.45-1/desc", desc_file, strlen(desc_file));
        tlen = append_ustar_entry(db_tar, tlen, "findutils-4.10.0-1/desc", desc_findutils, strlen(desc_findutils));
        tlen = finish_ustar(db_tar, tlen);
        gz_len = compress_gzip_mem(db_tar, tlen, db_gz, 16384U);
        assert(gz_len > 18U);

        fp = fopen(local_db, "wb");
        assert(fp != NULL);
        fwrite(db_gz, 1U, gz_len, fp);
        fclose(fp);

        utility_tri_cfg_init(&acfg);
        assert(utility_tri_cfg_set_kv(&acfg, "install_dir", arch_stage, NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_target_spec(&acfg, "amd64:x86_64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&acfg, UTILITY_DISTRO_ARCH, &apaths) == UTILITY_SUCCESS);

        /* 26A: Local core.db.tar.gz indexing */
        assert(alpm_ops->index_from_file(&acfg, local_db, &pkg_cnt) == UTILITY_SUCCESS);
        assert(pkg_cnt == 3U);
        assert(utility_pkginfo_lookup(apaths.pkginfo_bin, "file", &rec) == UTILITY_SUCCESS);
        assert(strcmp(rec.version, "5.45-1") == 0 && strcmp(rec.arch, "x86_64") == 0);
        assert(utility_autocomplete_prefix(apaths.autocomplete_bin, "fi", ac_matches, 8U, &ac_cnt) == UTILITY_SUCCESS);
        assert(ac_cnt == 2U && strcmp(ac_matches[0], "file") == 0 && strcmp(ac_matches[1], "findutils") == 0);

        /* 26B: Loopback HTTP alpm_sync_index() + db_hook seam + build_download_jobs() */
        lfd = l0_bind_loopback_tcp(&port);
        asrv.listen_fd = lfd;
        asrv.db_gz = db_gz;
        asrv.db_gz_len = gz_len;
        assert(pthread_create(&tid, NULL, alpm_repo_loopback_worker, &asrv) == 0);

        memset(&obs, 0, sizeof(obs));
        memset(&hooks, 0, sizeof(hooks));
        hooks.db_hook = on_test_alpm_db;
        hooks.db_ctx = &obs;
        utility_tri_pkg_alpm_set_hooks(&hooks);

        sprintf(mirror_buf, "http://127.0.0.1:%u/core/os/x86_64", (unsigned int)port);
        assert(utility_tri_cfg_set_kv(&acfg, "arch_mirror_url", mirror_buf, NULL) == UTILITY_SUCCESS);
        pkg_cnt = 0U;
        assert(utility_tri_pkg_sync_index(&acfg, UTILITY_DISTRO_ARCH, NULL, NULL, &pkg_cnt) == UTILITY_SUCCESS);
        pthread_join(tid, NULL);
        close(lfd);
        utility_tri_pkg_alpm_set_hooks(NULL);

        assert(pkg_cnt == 3U && obs.db_calls == 3);

        {
            const char *want[1];
            utility_dl_job_t jobs[1];
            char urls[1][UTILITY_CFG_URL_MAX];
            char dests[1][UTILITY_CFG_PATH_MAX];
            char shas[1][65];
            size_t jcnt = 0U;
            want[0] = "file";
            assert(alpm_ops->build_download_jobs(&acfg, want, 1U, jobs, urls, dests, shas, &jcnt) == UTILITY_SUCCESS);
            assert(jcnt == 1U);
            assert(strstr(urls[0], "/core/os/x86_64/file-5.45-1-x86_64.pkg.tar.zst") != NULL);
            assert(strcmp(shas[0], "2222222222222222222222222222222222222222222222222222222222222222") == 0);
        }

        remove(local_db);
        free(db_tar);
        free(db_gz);
    }

    /* TEST 27: Mandatory 3-Stage arch-pkg Flow + Dot-Metadata Quarantine + arch=any ELF Shield */
    {
        unsigned char elf_amd64[64];
        unsigned char elf_arm64[64];
        const char *pkg_amd64 = "/tmp/au_arch_file_amd64.pkg.tar.zst";
        const char *pkg_arm64 = "/tmp/au_arch_file_arm64.pkg.tar.gz";
        const char *pkg_any_bad = "/tmp/au_arch_any_elf.pkg.tar.gz";
        const char *root_amd64 = "/tmp/au_arch_stage1_amd64";
        const char *root_arm64 = "/tmp/au_arch_stage2_arm64";
        utility_tri_cfg_t cfg1, cfg2;
        utility_repo_paths_t p1, p2;
        utility_installed_record_t irec;
        struct stat st;
        alpm_hook_obs_t obs;
        utility_alpm_hooks_t hooks;

        make_elf64_le_hdr(elf_amd64, 62U);
        make_elf64_le_hdr(elf_arm64, 183U);

        build_synthetic_alpm_pkg(
            pkg_amd64,
            "pkgname = archtool\npkgver = 3.1-2\narch = x86_64\n",
            "usr/bin/archtool", elf_amd64, sizeof(elf_amd64),
            "lib/x86_64-linux-gnu/ld-linux-x86-64.so.2", elf_amd64, sizeof(elf_amd64),
            1 /* zstd */
        );
        build_synthetic_alpm_pkg(
            pkg_arm64,
            "pkgname = archarm\npkgver = 1.4-1\narch = aarch64\n",
            "usr/bin/archarm", elf_arm64, sizeof(elf_arm64),
            "lib/aarch64-linux-gnu/ld-linux-aarch64.so.1", elf_arm64, sizeof(elf_arm64),
            0 /* gzip */
        );
        build_synthetic_alpm_pkg(
            pkg_any_bad,
            "pkgname = archsneak\npkgver = 1.0-1\narch = any\n",
            "usr/bin/sneaky_elf", elf_arm64, sizeof(elf_arm64),
            NULL, NULL, 0U,
            0 /* gzip */
        );

        /* Stage 1: Alt-root amd64 .pkg.tar.zst + dot-metadata quarantine + hooks + LIFO remove */
        utility_tri_cfg_init(&cfg1);
        assert(utility_tri_cfg_set_kv(&cfg1, "install_dir", root_amd64, NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_target_spec(&cfg1, "amd64:x86_64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&cfg1, UTILITY_DISTRO_ARCH, &p1) == UTILITY_SUCCESS);

        memset(&obs, 0, sizeof(obs));
        memset(&hooks, 0, sizeof(hooks));
        hooks.verify_sig = on_test_alpm_sig;
        hooks.verify_sig_ctx = &obs;
        hooks.policy_hook = on_test_alpm_policy;
        hooks.policy_ctx = &obs;
        utility_tri_pkg_alpm_set_hooks(&hooks);

        assert(utility_tri_pkg_install_primitive(&cfg1, UTILITY_DISTRO_ARCH, pkg_amd64, NULL, "amd64") == UTILITY_SUCCESS);
        utility_tri_pkg_alpm_set_hooks(NULL);

        assert(obs.sig_calls == 1 && obs.policy_calls >= 2);
        assert(stat("/tmp/au_arch_stage1_amd64/usr/bin/archtool", &st) == 0 && st.st_size == 64);
        assert(stat("/tmp/au_arch_stage1_amd64/lib64/ld-linux-x86-64.so.2", &st) == 0);
        /* Dot-metadata MUST be quarantined in /srv/lib DB and NEVER extracted into target_root! */
        assert(stat("/tmp/au_arch_stage1_amd64/.PKGINFO", &st) != 0);
        assert(stat("/tmp/au_arch_stage1_amd64/.MTREE", &st) != 0);
        assert(stat("/tmp/au_arch_stage1_amd64/.BUILDINFO", &st) != 0);
        assert(stat("/tmp/au_arch_stage1_amd64/.INSTALL", &st) != 0);
        assert(stat("/tmp/au_arch_stage1_amd64/srv/lib/arch-utils_dir/arch-utils_db/arch/installed/archtool/.PKGINFO", &st) == 0);
        assert(stat("/tmp/au_arch_stage1_amd64/srv/lib/arch-utils_dir/arch-utils_db/arch/installed/archtool/.MTREE", &st) == 0);
        assert(utility_installed_pkg_lookup(p1.installed_pkg_bin, "archtool", &irec) == UTILITY_SUCCESS);
        assert(strcmp(irec.version, "3.1-2") == 0 && strcmp(irec.arch, "x86_64") == 0);

        /* LIFO uninstall removes payload + quarantined metadata + DB entry */
        assert(utility_tri_pkg_remove_primitive(&cfg1, UTILITY_DISTRO_ARCH, "archtool") == UTILITY_SUCCESS);
        assert(stat("/tmp/au_arch_stage1_amd64/usr/bin/archtool", &st) != 0);
        assert(utility_installed_pkg_lookup(p1.installed_pkg_bin, "archtool", &irec) != UTILITY_SUCCESS);

        /* Stage 2: Cross-arch arm64 + ArchGate shields (wrong-arch & arch=any ELF smuggling) */
        utility_tri_cfg_init(&cfg2);
        assert(utility_tri_cfg_set_target_spec(&cfg2, "arm64:aarch64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_kv(&cfg2, "install_dir", root_arm64, NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&cfg2, UTILITY_DISTRO_ARCH, &p2) == UTILITY_SUCCESS);

        assert(utility_tri_pkg_install_primitive(&cfg2, UTILITY_DISTRO_ARCH, pkg_amd64, NULL, "arm64") == UTILITY_ERR_ARCH_MISMATCH);
        assert(stat("/tmp/au_arch_stage2_arm64/usr/bin/archtool", &st) != 0);

        assert(utility_tri_pkg_install_primitive(&cfg2, UTILITY_DISTRO_ARCH, pkg_any_bad, NULL, "arm64") == UTILITY_ERR_ARCH_MISMATCH);
        assert(stat("/tmp/au_arch_stage2_arm64/usr/bin/sneaky_elf", &st) != 0);

        assert(utility_tri_pkg_install_primitive(&cfg2, UTILITY_DISTRO_ARCH, pkg_arm64, NULL, "arm64") == UTILITY_SUCCESS);
        assert(stat("/tmp/au_arch_stage2_arm64/usr/bin/archarm", &st) == 0 && st.st_size == 64);
        assert(stat("/tmp/au_arch_stage2_arm64/lib/ld-linux-aarch64.so.1", &st) == 0);
        assert(utility_installed_pkg_lookup(p2.installed_pkg_bin, "archarm", &irec) == UTILITY_SUCCESS);
        assert(strcmp(irec.arch, "aarch64") == 0);
        assert(utility_installed_pkg_lookup(p1.installed_pkg_bin, "archarm", &irec) != UTILITY_SUCCESS);
        assert(utility_tri_pkg_remove_primitive(&cfg2, UTILITY_DISTRO_ARCH, "archarm") == UTILITY_SUCCESS);
        assert(stat("/tmp/au_arch_stage2_arm64/usr/bin/archarm", &st) != 0);

        /* Stage 3: Live-root '/' double-latch on Arch ALPM install & remove */
        {
            utility_tri_cfg_t live_cfg;
            utility_tri_cfg_init(&live_cfg);
            assert(utility_tri_cfg_set_kv(&live_cfg, "install_dir", "/", NULL) == UTILITY_SUCCESS);
            unsetenv(UTILITY_LIVE_ROOT_ENV_VAR);
            assert(utility_tri_pkg_install_primitive(&live_cfg, UTILITY_DISTRO_ARCH, pkg_amd64, NULL, "amd64") == UTILITY_ERR_LIVE_ROOT_BLOCKED);
            assert(utility_tri_pkg_remove_primitive(&live_cfg, UTILITY_DISTRO_ARCH, "archtool") == UTILITY_ERR_LIVE_ROOT_BLOCKED);
        }

        remove(pkg_amd64);
        remove(pkg_arm64);
        remove(pkg_any_bad);
        (void)unlink("/tmp/au_arch_stage1_amd64/lib64/ld-linux-x86-64.so.2");
        (void)unlink("/tmp/au_arch_stage2_arm64/lib/ld-linux-aarch64.so.1");
    }

    /* TEST 28: Unified pacfiend & arch-pkg Dropdown Completion Engine */
    {
        utility_tri_cfg_t pcfg;
        utility_repo_paths_t ppaths;
        utility_installed_record_t irec;
        const char *tmp_out = "/tmp/au_arch_comp_out.txt";
        char line_buf[512];
        char comp_buf[2048];
        FILE *fp;
        size_t nread;

        utility_tri_cfg_init(&pcfg);
        assert(utility_tri_cfg_set_kv(&pcfg, "install_dir", "/tmp/au_arch_sync_stage", NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_target_spec(&pcfg, "amd64:x86_64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&pcfg, UTILITY_DISTRO_ARCH, &ppaths) == UTILITY_SUCCESS);

        memset(&irec, 0, sizeof(irec));
        strcpy(irec.name, "archinstpkg");
        strcpy(irec.version, "2.0-1");
        strcpy(irec.arch, "x86_64");
        assert(utility_tri_pkg_record_installed(&ppaths, &irec) == UTILITY_SUCCESS);

        /* 28A: pacfiend --target=riscv64: triplet completion */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "pacfiend --target=riscv64:");
        assert(utility_tri_pkg_complete_line(&pcfg, UTILITY_DISTRO_ARCH, UTILITY_COMPLETE_MODE_PACFIEND,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "--target=riscv64:riscv64-linux-gnu") != NULL);

        /* 28B: pacfiend --install repo mmap + duplicate suppression */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "pacfiend --root=/tmp/au_arch_sync_stage --install file f");
        assert(utility_tri_pkg_complete_line(&pcfg, UTILITY_DISTRO_ARCH, UTILITY_COMPLETE_MODE_PACFIEND,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "findutils") != NULL);
        assert(strstr(comp_buf, "file\n") == NULL);

        /* 28C: pacfiend --uninstall installed mmap completion */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "pacfiend --root=/tmp/au_arch_sync_stage --uninstall arch");
        assert(utility_tri_pkg_complete_line(&pcfg, UTILITY_DISTRO_ARCH, UTILITY_COMPLETE_MODE_PACFIEND,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "archinstpkg") != NULL);

        /* 28D: pacfiend --completion-script output */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        utility_tri_pkg_print_completion_script("pacfiend", fp);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "_pacfiend_complete") != NULL && strstr(comp_buf, "COMP_LINE") != NULL);

        assert(utility_tri_pkg_remove_installed(&ppaths, "archinstpkg") == UTILITY_SUCCESS);
        remove(tmp_out);
    }

    /* TEST 29: Unified Master Autocomplete Pass (Callback, Path/~/, Root Precedence, 5-Tool Isolation) */
    {
        utility_tri_cfg_t ucfg;
        utility_repo_paths_t upaths;
        utility_installed_record_t uirec;
        const char *tmp_out = "/tmp/au_unified_comp_out.txt";
        const char *fake_home = "/tmp/au_fake_home_ac";
        const char *fake_sub = "/tmp/au_fake_home_ac/sysroot_alpha";
        const char *fake_cfg = "/tmp/au_fake_home_ac/test-ac.conf";
        const char *orig_home = getenv("HOME");
        char saved_home[512];
        int had_home = 0;
        char line_buf[512];
        char comp_buf[4096];
        FILE *fp;
        size_t nread;

        if (orig_home) {
            strncpy(saved_home, orig_home, sizeof(saved_home) - 1U);
            saved_home[sizeof(saved_home) - 1U] = '\0';
            had_home = 1;
        }
        (void)mkdir(fake_home, 0755);
        (void)mkdir(fake_sub, 0755);
        fp = fopen(fake_cfg, "wb");
        assert(fp != NULL);
        fprintf(fp, "# test config\n");
        fclose(fp);

        utility_tri_cfg_init(&ucfg);
        assert(utility_tri_cfg_set_kv(&ucfg, "install_dir", "/tmp/au_arch_sync_stage", NULL) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_set_target_spec(&ucfg, "amd64:x86_64-linux-gnu", 0) == UTILITY_SUCCESS);
        assert(utility_tri_cfg_resolve_paths(&ucfg, UTILITY_DISTRO_ARCH, &upaths) == UTILITY_SUCCESS);

        memset(&uirec, 0, sizeof(uirec));
        strcpy(uirec.name, "zinst_only_pkg");
        strcpy(uirec.version, "1.0-1");
        strcpy(uirec.arch, "x86_64");
        assert(utility_tri_pkg_record_installed(&upaths, &uirec) == UTILITY_SUCCESS);

        /* 29A: Explicit --root= MUST take precedence over a later --target= on the line */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "pacfiend --root=/tmp/au_arch_sync_stage --target=amd64:x86_64-linux-gnu --purge zinst");
        assert(utility_tri_pkg_complete_line(&ucfg, UTILITY_DISTRO_ARCH, UTILITY_COMPLETE_MODE_PACFIEND,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "zinst_only_pkg") != NULL);

        /* 29B: --root=~/ tilde expansion preserves ~/ in emitted candidates and filters dir-only */
        assert(setenv("HOME", fake_home, 1) == 0);
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "runepkg --root=~/sys");
        assert(utility_tri_pkg_complete_line(&ucfg, UTILITY_DISTRO_DEBIAN, UTILITY_COMPLETE_MODE_RUNEPKG,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "--root=~/sysroot_alpha/") != NULL);
        assert(strstr(comp_buf, "test-ac.conf") == NULL);

        /* 29C: --config=~/ allows files and preserves ~/ */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "arch-utils --config=~/test-");
        assert(utility_tri_pkg_complete_line(&ucfg, UTILITY_DISTRO_DEBIAN, UTILITY_COMPLETE_MODE_ARCHUTILS,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "--config=~/test-ac.conf") != NULL);

        if (had_home) {
            (void)setenv("HOME", saved_home, 1);
        }

        /* 29D: crackpkg mode flags & --format= / --target= completion */
        fp = fopen(tmp_out, "wb");
        assert(fp != NULL);
        strcpy(line_buf, "crackpkg --format=z");
        assert(utility_tri_pkg_complete_line(&ucfg, UTILITY_DISTRO_ARCH, UTILITY_COMPLETE_MODE_CRACKPKG,
                                             line_buf, strlen(line_buf), 99U, fp) == UTILITY_SUCCESS);
        fclose(fp);
        fp = fopen(tmp_out, "rb");
        assert(fp != NULL);
        nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
        comp_buf[nread] = '\0';
        fclose(fp);
        assert(strstr(comp_buf, "--format=zst") != NULL);

        /* 29E: Collision-free Zsh-safe completion scripts for all 5 tools */
        {
            static const char *const tools[5] = {
                "arch-utils", "runepkg", "util_dvf", "pacfiend", "crackpkg"
            };
            static const char *const fns[5] = {
                "_arch_utils_complete", "_runepkg_complete", "_util_dvf_complete",
                "_pacfiend_complete", "_crackpkg_complete"
            };
            int ti;
            for (ti = 0; ti < 5; ti++) {
                fp = fopen(tmp_out, "wb");
                assert(fp != NULL);
                utility_tri_pkg_print_completion_script(tools[ti], fp);
                fclose(fp);
                fp = fopen(tmp_out, "rb");
                assert(fp != NULL);
                nread = fread(comp_buf, 1U, sizeof(comp_buf) - 1U, fp);
                comp_buf[nread] = '\0';
                fclose(fp);
                assert(strstr(comp_buf, fns[ti]) != NULL);
                assert(strstr(comp_buf, "BASH_VERSION") != NULL);
                assert(strstr(comp_buf, "COMP_WORDBREAKS") != NULL);
            }
        }

        assert(utility_tri_pkg_remove_installed(&upaths, "zinst_only_pkg") == UTILITY_SUCCESS);
        remove(fake_cfg);
        (void)rmdir(fake_sub);
        (void)rmdir(fake_home);
        remove(tmp_out);
    }

    printf("ALL 29 LAYER 0 ARCH-UTILS TESTS PASSED (TRI-DISTRO DEB + RPM + ARCH/ALPM + UNIFIED AUTOCOMPLETE VERIFIED)\n");
    return 0;
}
