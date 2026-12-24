/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 2: Network Utilities — Clean-Room wget Powered by Layer 0 utility_net.c
 *
 * - Filename:    omni_ion.cc
 * - Layer Tier:  Tier 2 (C++20 -fno-exceptions -fno-rtti over Layer 0 C89)
 * - Description: Implements clean-room 'wget' directly over Layer 0
 *                utility_net.c (HTTP/1.1 keep-alive + clean-room HTTP/2 h2c,
 *                -O, -P, -q, -c Range resume, --http2, -S, --spider, -T, -U,
 *                --header, live progress output).
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <dirent.h>
#include <signal.h>
#include <time.h>
#include <limits.h>
#include <errno.h>
#include <strings.h>

#include "utility_net.h"

namespace {

const char *ion_basename(const char *path) {
    if (!path) return "";
    const char *slash = std::strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

struct WgetHeaderCtx;

struct WgetSinkCtx {
    int            fd;
    int            want_append;
    int            opened;
    uint64_t       written;
    std::string    dest_path;
    const int     *saw_content_range;
};

long wget_body_sink(const void *buf, size_t len, void *ctx_ptr) {
    auto *ctx = static_cast<WgetSinkCtx *>(ctx_ptr);
    if (!ctx) return static_cast<long>(UTILITY_ERROR_NULL_POINTER);

    if (buf == nullptr && len == 0) {
        if (ctx->fd >= 0 && ctx->fd != STDOUT_FILENO) {
            (void)fsync(ctx->fd);
        }
        return static_cast<long>(UTILITY_SUCCESS);
    }

    if (!ctx->opened) {
        if (ctx->dest_path == "-") {
            ctx->fd = STDOUT_FILENO;
            ctx->opened = 1;
        } else {
            int do_append = (ctx->want_append && ctx->saw_content_range && *ctx->saw_content_range) ? 1 : 0;
            int flags = O_WRONLY | O_CREAT | (do_append ? O_APPEND : O_TRUNC);
            ctx->fd = open(ctx->dest_path.c_str(), flags, 0644);
            if (ctx->fd < 0) {
                std::fprintf(stderr, "omnivault wget: cannot open '%s': %s\n",
                             ctx->dest_path.c_str(), std::strerror(errno));
                return static_cast<long>(UTILITY_ERROR);
            }
            ctx->opened = 1;
        }
    }

    const auto *p = static_cast<const unsigned char *>(buf);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(ctx->fd, p + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return static_cast<long>(UTILITY_ERROR);
        }
        if (n == 0) {
            return static_cast<long>(UTILITY_ERROR);
        }
        sent += static_cast<size_t>(n);
    }
    ctx->written += static_cast<uint64_t>(len);
    return static_cast<long>(len);
}

struct WgetHeaderCtx {
    int show_headers;
    int saw_content_range;
};

int wget_server_header_cb(const char *name, const char *value, void *ctx_ptr) {
    auto *hctx = static_cast<WgetHeaderCtx *>(ctx_ptr);
    if (!hctx) return 0;
    if (name && strcasecmp(name, "Content-Range") == 0) {
        hctx->saw_content_range = 1;
    }
    if (hctx->show_headers) {
        std::fprintf(stderr, "  %s: %s\n", name ? name : "", value ? value : "");
    }
    return 0;
}

struct WgetProgressCtx {
    uint64_t resume_offset;
    uint64_t last_printed;
    int      quiet;
};

void wget_progress_cb(uint64_t done, uint64_t total, void *ctx_ptr) {
    auto *p = static_cast<WgetProgressCtx *>(ctx_ptr);
    if (!p || p->quiet) return;

    uint64_t cur = p->resume_offset + done;
    uint64_t tot = (total > 0) ? (p->resume_offset + total) : 0;
    if (cur - p->last_printed < 32768ULL && (tot == 0 || cur < tot)) {
        return;
    }
    p->last_printed = cur;
    if (tot > 0) {
        double pct = (100.0 * static_cast<double>(cur)) / static_cast<double>(tot);
        std::fprintf(stderr, "\r  downloaded %llu / %llu bytes (%.1f%%)   ",
                     static_cast<unsigned long long>(cur),
                     static_cast<unsigned long long>(tot),
                     pct);
    } else {
        std::fprintf(stderr, "\r  downloaded %llu bytes   ",
                     static_cast<unsigned long long>(cur));
    }
    std::fflush(stderr);
}

std::string derive_filename(const utility_http_url_t &u) {
    std::string path(u.path);
    size_t qpos = path.find('?');
    if (qpos != std::string::npos) {
        path.resize(qpos);
    }
    size_t slash = path.rfind('/');
    std::string base = (slash != std::string::npos) ? path.substr(slash + 1) : path;
    if (base.empty() || base == "." || base == "..") {
        return "index.html";
    }
    return base;
}

const char *proto_label(utility_proto_t p) {
    switch (p) {
        case UTILITY_PROTO_HTTP2:   return "HTTP/2";
        case UTILITY_PROTO_HTTP3:   return "HTTP/3";
        case UTILITY_PROTO_HTTP1_1: return "HTTP/1.1";
        default:                    return "AUTO";
    }
}

void print_wget_help() {
    std::printf(
        "Usage: wget [OPTIONS] <URL>...\n"
        "Clean-room HTTP/1.1 & HTTP/2 downloader backed by Layer 0 libarchutils.a\n\n"
        "Options:\n"
        "  -O, --output-document=FILE   Write document to FILE ('-' for stdout)\n"
        "  -P, --directory-prefix=DIR   Save files under DIR/\n"
        "  -c, --continue               Resume partially downloaded file via Range:\n"
        "  -q, --quiet                  Suppress progress and status output\n"
        "  -S, --server-response        Print HTTP response headers\n"
        "      --spider                 Send HEAD request without downloading body\n"
        "      --http2                  Use clean-room HTTP/2 (h2c) transport\n"
        "  -T, --timeout=SECONDS        Connect and I/O timeout in seconds\n"
        "  -U, --user-agent=AGENT       Custom User-Agent header\n"
        "      --header=NAME:VALUE      Add custom HTTP request header\n"
        "  -h, --help                   Show this help message\n"
    );
}

int applet_wget(int argc, char **argv) {
    std::string out_file;
    std::string dir_prefix;
    std::string user_agent;
    std::vector<std::pair<std::string, std::string>> custom_hdr_storage;
    std::vector<std::string> urls;
    int quiet = 0;
    int cont = 0;
    int show_headers = 0;
    int spider = 0;
    int timeout_sec = 0;
    utility_proto_t proto = UTILITY_PROTO_AUTO;
    int end_opts = 0;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && std::strcmp(arg, "--") == 0) {
            end_opts = 1;
            continue;
        }
        if (!end_opts && (std::strcmp(arg, "-h") == 0 || std::strcmp(arg, "--help") == 0)) {
            print_wget_help();
            return 0;
        }
        if (!end_opts && (std::strcmp(arg, "-q") == 0 || std::strcmp(arg, "--quiet") == 0)) {
            quiet = 1;
            continue;
        }
        if (!end_opts && (std::strcmp(arg, "-c") == 0 || std::strcmp(arg, "--continue") == 0)) {
            cont = 1;
            continue;
        }
        if (!end_opts && (std::strcmp(arg, "-S") == 0 || std::strcmp(arg, "--server-response") == 0)) {
            show_headers = 1;
            continue;
        }
        if (!end_opts && std::strcmp(arg, "--spider") == 0) {
            spider = 1;
            continue;
        }
        if (!end_opts && std::strcmp(arg, "--http2") == 0) {
            proto = UTILITY_PROTO_HTTP2;
            continue;
        }
        if (!end_opts && (std::strcmp(arg, "-O") == 0 || std::strcmp(arg, "--output-document") == 0)) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "omnivault wget: option '%s' requires an argument\n", arg);
                return 1;
            }
            out_file = argv[++i];
            continue;
        }
        if (!end_opts && std::strncmp(arg, "--output-document=", 18) == 0) {
            out_file = arg + 18;
            continue;
        }
        if (!end_opts && std::strncmp(arg, "-O", 2) == 0 && arg[2] != '\0') {
            out_file = arg + 2;
            continue;
        }
        if (!end_opts && (std::strcmp(arg, "-P") == 0 || std::strcmp(arg, "--directory-prefix") == 0)) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "omnivault wget: option '%s' requires an argument\n", arg);
                return 1;
            }
            dir_prefix = argv[++i];
            continue;
        }
        if (!end_opts && std::strncmp(arg, "--directory-prefix=", 19) == 0) {
            dir_prefix = arg + 19;
            continue;
        }
        if (!end_opts && std::strncmp(arg, "-P", 2) == 0 && arg[2] != '\0') {
            dir_prefix = arg + 2;
            continue;
        }
        if (!end_opts && (std::strcmp(arg, "-T") == 0 || std::strcmp(arg, "--timeout") == 0)) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "omnivault wget: option '%s' requires an argument\n", arg);
                return 1;
            }
            timeout_sec = std::atoi(argv[++i]);
            continue;
        }
        if (!end_opts && std::strncmp(arg, "--timeout=", 10) == 0) {
            timeout_sec = std::atoi(arg + 10);
            continue;
        }
        if (!end_opts && (std::strcmp(arg, "-U") == 0 || std::strcmp(arg, "--user-agent") == 0)) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "omnivault wget: option '%s' requires an argument\n", arg);
                return 1;
            }
            user_agent = argv[++i];
            continue;
        }
        if (!end_opts && std::strncmp(arg, "--user-agent=", 13) == 0) {
            user_agent = arg + 13;
            continue;
        }
        if (!end_opts && std::strncmp(arg, "--header=", 9) == 0) {
            const char *hv = arg + 9;
            const char *colon = std::strchr(hv, ':');
            if (!colon) {
                std::fprintf(stderr, "omnivault wget: malformed --header '%s'\n", hv);
                return 1;
            }
            std::string hname(hv, static_cast<size_t>(colon - hv));
            const char *vstart = colon + 1;
            while (*vstart == ' ' || *vstart == '\t') vstart++;
            custom_hdr_storage.emplace_back(hname, std::string(vstart));
            continue;
        }
        if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            std::fprintf(stderr, "omnivault wget: unrecognized option '%s'\n", arg);
            return 1;
        }
        urls.emplace_back(arg);
    }

    if (urls.empty()) {
        std::fprintf(stderr, "omnivault wget: missing URL (try 'wget --help')\n");
        return 1;
    }

    if (!user_agent.empty()) {
        custom_hdr_storage.emplace_back("User-Agent", user_agent);
    }

    std::vector<utility_http_header_t> req_headers;
    req_headers.reserve(custom_hdr_storage.size());
    for (const auto &kv : custom_hdr_storage) {
        utility_http_header_t h;
        h.name = kv.first.c_str();
        h.value = kv.second.c_str();
        req_headers.push_back(h);
    }

    utility_tri_cfg_t cfg;
    utility_tri_cfg_init(&cfg);
    if (timeout_sec > 0) {
        cfg.connect_timeout_ms = timeout_sec * 1000;
        cfg.io_timeout_ms = timeout_sec * 1000;
    }

    utility_net_session_t *session = utility_net_session_create(&cfg, proto);
    if (!session) {
        std::fprintf(stderr, "omnivault wget: failed to initialize Layer 0 network session\n");
        return 1;
    }

    if (!dir_prefix.empty()) {
        (void)mkdir(dir_prefix.c_str(), 0755);
    }

    int overall_rc = 0;
    for (const auto &url_str : urls) {
        utility_http_url_t parsed;
        if (utility_http_parse_url(url_str.c_str(), &parsed) != UTILITY_SUCCESS) {
            std::fprintf(stderr, "omnivault wget: invalid URL '%s'\n", url_str.c_str());
            overall_rc = 1;
            continue;
        }

        std::string dest;
        if (!out_file.empty()) {
            dest = out_file;
        } else {
            std::string fname = derive_filename(parsed);
            if (!dir_prefix.empty()) {
                dest = dir_prefix;
                if (dest.back() != '/') dest.push_back('/');
                dest += fname;
            } else {
                dest = fname;
            }
        }

        uint64_t resume_offset = 0;
        if (cont && !spider && dest != "-") {
            struct stat st;
            if (stat(dest.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
                resume_offset = static_cast<uint64_t>(st.st_size);
            }
        }

        if (!quiet) {
            std::fprintf(stderr, "=> %s %s\n", spider ? "HEAD" : "GET", url_str.c_str());
        }

        WgetHeaderCtx hctx;
        hctx.show_headers = show_headers;
        hctx.saw_content_range = 0;

        WgetSinkCtx sctx;
        sctx.fd = -1;
        sctx.want_append = (resume_offset > 0) ? 1 : 0;
        sctx.opened = 0;
        sctx.written = 0;
        sctx.dest_path = dest;
        sctx.saw_content_range = &hctx.saw_content_range;

        WgetProgressCtx pctx;
        pctx.resume_offset = resume_offset;
        pctx.last_printed = 0;
        pctx.quiet = (quiet || dest == "-" || spider) ? 1 : 0;

        utility_net_req_t req;
        std::memset(&req, 0, sizeof(req));
        req.method = spider ? "HEAD" : "GET";
        req.url = url_str.c_str();
        req.headers = req_headers.empty() ? nullptr : req_headers.data();
        req.header_count = req_headers.size();
        req.range_start = resume_offset;
        req.body_sink = spider ? nullptr : wget_body_sink;
        req.body_sink_ctx = spider ? nullptr : &sctx;
        req.header_cb = wget_server_header_cb;
        req.header_cb_ctx = &hctx;
        req.progress_cb = pctx.quiet ? nullptr : wget_progress_cb;
        req.progress_ctx = pctx.quiet ? nullptr : &pctx;

        utility_net_resp_t resp;
        std::memset(&resp, 0, sizeof(resp));
        utility_error_t rc = utility_net_execute(session, &req, &resp);

        if (sctx.fd >= 0 && sctx.fd != STDOUT_FILENO) {
            close(sctx.fd);
        }

        if (!pctx.quiet && pctx.last_printed > 0) {
            std::fprintf(stderr, "\n");
        }

        if (rc == UTILITY_ERR_NOT_IMPLEMENTED) {
            std::fprintf(stderr,
                "omnivault wget: %s requires a TLS 1.3 driver (strict non-downgrade enforced by Layer 0)\n",
                url_str.c_str());
            overall_rc = 1;
            continue;
        }
        if (rc != UTILITY_SUCCESS) {
            std::fprintf(stderr, "omnivault wget: transfer failed for '%s' (err=%d, HTTP %d)\n",
                         url_str.c_str(), static_cast<int>(rc), resp.status_code);
            overall_rc = 1;
            continue;
        }
        if (resp.status_code == 416 && resume_offset > 0) {
            if (!quiet) {
                std::fprintf(stderr, "  File '%s' is already fully retrieved.\n", dest.c_str());
            }
            continue;
        }
        if (resp.status_code < 200 || resp.status_code >= 300) {
            std::fprintf(stderr, "omnivault wget: HTTP %d for '%s'\n",
                         resp.status_code, url_str.c_str());
            overall_rc = 1;
            continue;
        }
        if (!quiet) {
            if (spider) {
                std::fprintf(stderr, "  HTTP %d (%s), Content-Length: %llu\n",
                             resp.status_code, proto_label(resp.negotiated_proto),
                             static_cast<unsigned long long>(resp.content_length));
            } else {
                std::fprintf(stderr, "  saved '%s' (%llu bytes, HTTP %d via %s)\n",
                             dest.c_str(),
                             static_cast<unsigned long long>(sctx.written),
                             resp.status_code,
                             proto_label(resp.negotiated_proto));
            }
        }
    }

    utility_net_session_destroy(session);
    return overall_rc;
}

/* ========================================================================= */
/* PING: Real ICMP Echo (SOCK_DGRAM / SOCK_RAW) + TCP-SYN RTT Fallback       */
/* ========================================================================= */

static volatile sig_atomic_t g_ion_stop = 0;

static void ion_sig_handler(int sig) {
    (void)sig;
    g_ion_stop = 1;
}

double ion_now_ms() {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return static_cast<double>(ts.tv_sec) * 1000.0 +
               static_cast<double>(ts.tv_nsec) / 1000000.0;
    }
    return static_cast<double>(time(nullptr)) * 1000.0;
}

uint16_t icmp_checksum(const unsigned char *buf, size_t len) {
    uint32_t sum = 0;
    size_t i = 0;
    while (i + 1 < len) {
        uint16_t word = static_cast<uint16_t>(
            (static_cast<uint16_t>(buf[i]) << 8) | static_cast<uint16_t>(buf[i + 1]));
        sum += word;
        i += 2;
    }
    if (i < len) {
        sum += static_cast<uint16_t>(static_cast<uint16_t>(buf[i]) << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return static_cast<uint16_t>(~sum);
}

int tcp_probe_rtt_once(const struct sockaddr_in &dst_in, int port, int timeout_ms, double &rtt_ms) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);

    struct sockaddr_in sa = dst_in;
    sa.sin_port = htons(static_cast<uint16_t>(port));

    double t0 = ion_now_ms();
    int rc = connect(fd, reinterpret_cast<const struct sockaddr *>(&sa), sizeof(sa));
    if (rc == 0) {
        rtt_ms = ion_now_ms() - t0;
        close(fd);
        return 0;
    }
    if (errno != EINPROGRESS) {
        close(fd);
        return -1;
    }

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr <= 0) {
        close(fd);
        return -1;
    }
    int so_err = 0;
    socklen_t slen = sizeof(so_err);
    (void)getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen);
    rtt_ms = ion_now_ms() - t0;
    close(fd);
    /* Connected OR immediate RST (ECONNREFUSED) both prove host reachability + RTT! */
    return (so_err == 0 || so_err == ECONNREFUSED) ? 0 : -1;
}

int applet_ping(int argc, char **argv) {
    int count = 4;
    double interval_sec = 1.0;
    int timeout_sec = 2;
    int payload_sz = 56;
    int ttl_val = 0;
    int quiet = 0;
    int tcp_port = 0; /* 0 = try ICMP first, fallback TCP:80 if unprivileged */
    const char *host = nullptr;

    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0) {
            std::printf("Usage: ping [-c COUNT] [-i INTERVAL] [-W TIMEOUT] [-s SIZE] [-t TTL] [-p TCP_PORT] [-q] <host>\n");
            return 0;
        } else if (std::strcmp(arg, "-c") == 0 && i + 1 < argc) {
            count = std::atoi(argv[++i]);
        } else if (std::strcmp(arg, "-i") == 0 && i + 1 < argc) {
            interval_sec = std::atof(argv[++i]);
            if (interval_sec < 0.01) interval_sec = 0.01;
        } else if (std::strcmp(arg, "-W") == 0 && i + 1 < argc) {
            timeout_sec = std::atoi(argv[++i]);
            if (timeout_sec < 1) timeout_sec = 1;
        } else if (std::strcmp(arg, "-s") == 0 && i + 1 < argc) {
            payload_sz = std::atoi(argv[++i]);
            if (payload_sz < 8) payload_sz = 8;
            if (payload_sz > 1400) payload_sz = 1400;
        } else if (std::strcmp(arg, "-t") == 0 && i + 1 < argc) {
            ttl_val = std::atoi(argv[++i]);
        } else if (std::strcmp(arg, "-p") == 0 && i + 1 < argc) {
            tcp_port = std::atoi(argv[++i]);
        } else if (std::strcmp(arg, "-q") == 0) {
            quiet = 1;
        } else if (std::strcmp(arg, "-4") == 0) {
            /* IPv4 default */
        } else if (arg[0] == '-') {
            std::fprintf(stderr, "omnivault ping: unrecognized option '%s'\n", arg);
            return 2;
        } else {
            host = arg;
        }
    }

    if (!host) {
        std::fprintf(stderr, "omnivault ping: missing destination host (try 'ping --help')\n");
        return 2;
    }

    struct addrinfo hints, *res = nullptr;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int gai = getaddrinfo(host, nullptr, &hints, &res);
    if (gai != 0 || !res) {
        std::fprintf(stderr, "omnivault ping: %s: %s\n", host, gai_strerror(gai));
        return 2;
    }

    struct sockaddr_in dst_in;
    std::memcpy(&dst_in, res->ai_addr, sizeof(dst_in));
    freeaddrinfo(res);

    char ip_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &dst_in.sin_addr, ip_str, sizeof(ip_str));

    int icmp_fd = -1;
    bool icmp_raw = false;
    bool use_tcp_probe = (tcp_port > 0);

    if (!use_tcp_probe) {
        icmp_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
        if (icmp_fd < 0) {
            icmp_fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
            if (icmp_fd >= 0) icmp_raw = true;
        }
        if (icmp_fd < 0) {
            use_tcp_probe = true;
            tcp_port = 80;
        } else if (ttl_val > 0) {
            (void)setsockopt(icmp_fd, IPPROTO_IP, IP_TTL, &ttl_val, sizeof(ttl_val));
        }
    }

    g_ion_stop = 0;
    struct sigaction sa_old, sa_new;
    std::memset(&sa_new, 0, sizeof(sa_new));
    sa_new.sa_handler = ion_sig_handler;
    (void)sigaction(SIGINT, &sa_new, &sa_old);

    if (use_tcp_probe) {
        std::printf("PING %s (%s) via TCP port %d probe\n", host, ip_str, tcp_port);
    } else {
        std::printf("PING %s (%s): %d data bytes\n", host, ip_str, payload_sz);
    }
    std::fflush(stdout);

    uint16_t ident = static_cast<uint16_t>(getpid() & 0xFFFF);
    int tx = 0, rx = 0;
    double rtt_min = 1e9, rtt_max = 0.0, rtt_sum = 0.0;

    for (int seq = 1; (count <= 0 || seq <= count) && !g_ion_stop; ++seq) {
        tx++;
        double rtt = 0.0;
        int got_ttl = 64;
        bool ok = false;

        if (use_tcp_probe) {
            ok = (tcp_probe_rtt_once(dst_in, tcp_port, timeout_sec * 1000, rtt) == 0);
        } else {
            size_t pkt_len = 8U + static_cast<size_t>(payload_sz);
            std::vector<unsigned char> pkt(pkt_len, 0);
            pkt[0] = 8; /* ICMP Echo Request */
            pkt[1] = 0;
            pkt[4] = static_cast<unsigned char>((ident >> 8) & 0xFF);
            pkt[5] = static_cast<unsigned char>(ident & 0xFF);
            pkt[6] = static_cast<unsigned char>((seq >> 8) & 0xFF);
            pkt[7] = static_cast<unsigned char>(seq & 0xFF);
            for (size_t k = 8; k < pkt_len; ++k) pkt[k] = static_cast<unsigned char>(k & 0xFF);
            uint16_t csum = icmp_checksum(pkt.data(), pkt_len);
            pkt[2] = static_cast<unsigned char>((csum >> 8) & 0xFF);
            pkt[3] = static_cast<unsigned char>(csum & 0xFF);

            double t0 = ion_now_ms();
            ssize_t sn = sendto(icmp_fd, pkt.data(), pkt_len, 0,
                                reinterpret_cast<const struct sockaddr *>(&dst_in), sizeof(dst_in));
            if (sn == static_cast<ssize_t>(pkt_len)) {
                double deadline = t0 + static_cast<double>(timeout_sec) * 1000.0;
                while (!g_ion_stop) {
                    int rem = static_cast<int>(deadline - ion_now_ms());
                    if (rem <= 0) break;
                    struct pollfd pfd;
                    pfd.fd = icmp_fd;
                    pfd.events = POLLIN;
                    pfd.revents = 0;
                    int pr = poll(&pfd, 1, rem);
                    if (pr <= 0) break;

                    unsigned char rbuf[2048];
                    struct sockaddr_in from;
                    socklen_t flen = sizeof(from);
                    ssize_t rn = recvfrom(icmp_fd, rbuf, sizeof(rbuf), 0,
                                          reinterpret_cast<struct sockaddr *>(&from), &flen);
                    if (rn < 8) continue;

                    size_t ip_hl = 0;
                    if (icmp_raw) {
                        if (rn < 28) continue;
                        ip_hl = static_cast<size_t>((rbuf[0] & 0x0F) * 4);
                        got_ttl = rbuf[8];
                        if (static_cast<size_t>(rn) < ip_hl + 8U) continue;
                    }
                    const unsigned char *icmp = rbuf + ip_hl;
                    uint16_t rseq = static_cast<uint16_t>((icmp[6] << 8) | icmp[7]);
                    uint16_t rid  = static_cast<uint16_t>((icmp[4] << 8) | icmp[5]);
                    if (icmp[0] == 0 && rseq == static_cast<uint16_t>(seq) && (!icmp_raw || rid == ident)) {
                        rtt = ion_now_ms() - t0;
                        ok = true;
                        break;
                    }
                }
            }
        }

        if (ok) {
            rx++;
            if (rtt < rtt_min) rtt_min = rtt;
            if (rtt > rtt_max) rtt_max = rtt;
            rtt_sum += rtt;
            if (!quiet) {
                if (use_tcp_probe) {
                    std::printf("TCP reply from %s:%d: seq=%d time=%.2f ms\n",
                                ip_str, tcp_port, seq, rtt);
                } else {
                    std::printf("%d bytes from %s: icmp_seq=%d ttl=%d time=%.2f ms\n",
                                payload_sz + 8, ip_str, seq, got_ttl, rtt);
                }
                std::fflush(stdout);
            }
        }

        if ((count <= 0 || seq < count) && !g_ion_stop) {
            usleep(static_cast<useconds_t>(interval_sec * 1000000.0));
        }
    }

    if (icmp_fd >= 0) close(icmp_fd);
    (void)sigaction(SIGINT, &sa_old, nullptr);

    int loss = (tx > 0) ? ((tx - rx) * 100 / tx) : 0;
    std::printf("\n--- %s ping statistics ---\n", host);
    std::printf("%d packets transmitted, %d received, %d%% packet loss\n", tx, rx, loss);
    if (rx > 0) {
        std::printf("rtt min/avg/max = %.3f/%.3f/%.3f ms\n",
                    rtt_min, rtt_sum / static_cast<double>(rx), rtt_max);
    }
    return (rx > 0) ? 0 : 1;
}

/* ========================================================================= */
/* HTTPD: Clean-Room Static-File HTTP/1.1 Server (GET/HEAD, Range 206, MIME) */
/* ========================================================================= */

const char *httpd_mime_type(const std::string &path) {
    size_t dot = path.rfind('.');
    if (dot == std::string::npos) return "application/octet-stream";
    std::string ext = path.substr(dot + 1);
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == "html" || ext == "htm") return "text/html; charset=utf-8";
    if (ext == "css")  return "text/css; charset=utf-8";
    if (ext == "js")   return "application/javascript; charset=utf-8";
    if (ext == "json") return "application/json; charset=utf-8";
    if (ext == "txt" || ext == "log" || ext == "md" || ext == "c" || ext == "h") return "text/plain; charset=utf-8";
    if (ext == "png")  return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "svg")  return "image/svg+xml";
    if (ext == "ico")  return "image/x-icon";
    if (ext == "wasm") return "application/wasm";
    if (ext == "gz")   return "application/gzip";
    if (ext == "xz")   return "application/x-xz";
    if (ext == "zst")  return "application/zstd";
    return "application/octet-stream";
}

bool httpd_send_all(int fd, const void *buf, size_t len) {
    const auto *p = static_cast<const unsigned char *>(buf);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

void httpd_send_error(int fd, int code, const char *reason, const char *body_text) {
    char hdr[512];
    size_t blen = std::strlen(body_text);
    int n = std::snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Server: Omnivault-httpd/1.0\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        code, reason, blen);
    if (n > 0) (void)httpd_send_all(fd, hdr, static_cast<size_t>(n));
    if (blen > 0) (void)httpd_send_all(fd, body_text, blen);
}

std::string httpd_url_decode(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            char hex[3] = { in[i + 1], in[i + 2], '\0' };
            char *end = nullptr;
            long val = std::strtol(hex, &end, 16);
            if (end == hex + 2 && val > 0) {
                out.push_back(static_cast<char>(val));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

void httpd_handle_client(int cfd, const std::string &root_real, bool verbose) {
    struct pollfd pfd;
    pfd.fd = cfd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    if (poll(&pfd, 1, 5000) <= 0) return;

    char req_buf[8192];
    ssize_t rlen = recv(cfd, req_buf, sizeof(req_buf) - 1, 0);
    if (rlen <= 0) return;
    req_buf[rlen] = '\0';

    char method[16] = {0};
    char raw_target[2048] = {0};
    char proto[16] = {0};
    if (std::sscanf(req_buf, "%15s %2047s %15s", method, raw_target, proto) != 3) {
        httpd_send_error(cfd, 400, "Bad Request", "400 Bad Request\n");
        return;
    }

    bool is_head = (std::strcmp(method, "HEAD") == 0);
    bool is_get  = (std::strcmp(method, "GET") == 0);
    if (!is_get && !is_head) {
        httpd_send_error(cfd, 405, "Method Not Allowed", "405 Method Not Allowed\n");
        return;
    }

    /* Parse optional Range: bytes=START-[END] */
    bool has_range = false;
    uint64_t range_start = 0;
    uint64_t range_end = 0;
    bool has_range_end = false;
    const char *rng_hdr = strcasestr(req_buf, "\r\nRange:");
    if (rng_hdr) {
        const char *b = strcasestr(rng_hdr, "bytes=");
        if (b) {
            b += 6;
            char *dash = nullptr;
            range_start = std::strtoull(b, &dash, 10);
            if (dash && *dash == '-') {
                has_range = true;
                if (std::isdigit(static_cast<unsigned char>(dash[1]))) {
                    range_end = std::strtoull(dash + 1, nullptr, 10);
                    has_range_end = true;
                }
            }
        }
    }

    std::string target(raw_target);
    size_t qpos = target.find('?');
    if (qpos != std::string::npos) target.resize(qpos);
    target = httpd_url_decode(target);
    if (target.empty() || target[0] != '/') {
        httpd_send_error(cfd, 400, "Bad Request", "400 Bad Request\n");
        return;
    }

    /* Reject explicit traversal segments before resolving */
    if (target.find("..") != std::string::npos) {
        httpd_send_error(cfd, 403, "Forbidden", "403 Forbidden\n");
        return;
    }

    std::string candidate = root_real + target;
    struct stat st;
    if (stat(candidate.c_str(), &st) != 0) {
        httpd_send_error(cfd, 404, "Not Found", "404 Not Found\n");
        if (verbose) std::fprintf(stderr, "httpd: %s %s -> 404\n", method, target.c_str());
        return;
    }

    /* Canonical path confinement check */
    char resolved[PATH_MAX];
    if (!realpath(candidate.c_str(), resolved)) {
        httpd_send_error(cfd, 403, "Forbidden", "403 Forbidden\n");
        return;
    }
    std::string real_str(resolved);
    if (real_str.rfind(root_real, 0) != 0 ||
        (real_str.size() > root_real.size() && root_real != "/" && real_str[root_real.size()] != '/')) {
        httpd_send_error(cfd, 403, "Forbidden", "403 Forbidden\n");
        return;
    }

    if (S_ISDIR(st.st_mode)) {
        std::string idx = real_str + "/index.html";
        struct stat idx_st;
        if (stat(idx.c_str(), &idx_st) == 0 && S_ISREG(idx_st.st_mode)) {
            real_str = idx;
            st = idx_st;
        } else {
            /* Generate clean directory listing */
            DIR *d = opendir(real_str.c_str());
            if (!d) {
                httpd_send_error(cfd, 403, "Forbidden", "403 Forbidden\n");
                return;
            }
            std::string html = "<!doctype html><html><head><title>Index of " + target +
                               "</title></head><body><h1>Index of " + target + "</h1><ul>\n";
            struct dirent *de;
            while ((de = readdir(d)) != nullptr) {
                if (std::strcmp(de->d_name, ".") == 0) continue;
                std::string href = target;
                if (!href.empty() && href.back() != '/') href.push_back('/');
                href += de->d_name;
                html += "<li><a href=\"" + href + "\">" + de->d_name + "</a></li>\n";
            }
            closedir(d);
            html += "</ul></body></html>\n";
            char hdr[512];
            int hn = std::snprintf(hdr, sizeof(hdr),
                "HTTP/1.1 200 OK\r\n"
                "Server: Omnivault-httpd/1.0\r\n"
                "Content-Type: text/html; charset=utf-8\r\n"
                "Content-Length: %zu\r\n"
                "Connection: close\r\n\r\n", html.size());
            if (hn > 0) (void)httpd_send_all(cfd, hdr, static_cast<size_t>(hn));
            if (!is_head) (void)httpd_send_all(cfd, html.data(), html.size());
            if (verbose) std::fprintf(stderr, "httpd: %s %s -> 200 (dir)\n", method, target.c_str());
            return;
        }
    }

    int ffd = open(real_str.c_str(), O_RDONLY);
    if (ffd < 0) {
        httpd_send_error(cfd, 403, "Forbidden", "403 Forbidden\n");
        return;
    }

    uint64_t fsize = static_cast<uint64_t>(st.st_size);
    uint64_t send_off = 0;
    uint64_t send_len = fsize;
    int status_code = 200;
    const char *reason = "OK";

    if (has_range) {
        if (range_start >= fsize) {
            close(ffd);
            char hdr[256];
            int hn = std::snprintf(hdr, sizeof(hdr),
                "HTTP/1.1 416 Range Not Satisfiable\r\n"
                "Content-Range: bytes */%llu\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n\r\n",
                static_cast<unsigned long long>(fsize));
            if (hn > 0) (void)httpd_send_all(cfd, hdr, static_cast<size_t>(hn));
            return;
        }
        uint64_t rend = (has_range_end && range_end < fsize) ? range_end : (fsize - 1);
        if (rend < range_start) rend = fsize - 1;
        send_off = range_start;
        send_len = rend - range_start + 1;
        status_code = 206;
        reason = "Partial Content";
    }

    char hdr[768];
    int hn = 0;
    if (status_code == 206) {
        hn = std::snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 206 Partial Content\r\n"
            "Server: Omnivault-httpd/1.0\r\n"
            "Content-Type: %s\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Range: bytes %llu-%llu/%llu\r\n"
            "Content-Length: %llu\r\n"
            "Connection: close\r\n\r\n",
            httpd_mime_type(real_str),
            static_cast<unsigned long long>(send_off),
            static_cast<unsigned long long>(send_off + send_len - 1),
            static_cast<unsigned long long>(fsize),
            static_cast<unsigned long long>(send_len));
    } else {
        hn = std::snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 %s\r\n"
            "Server: Omnivault-httpd/1.0\r\n"
            "Content-Type: %s\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Length: %llu\r\n"
            "Connection: close\r\n\r\n",
            reason,
            httpd_mime_type(real_str),
            static_cast<unsigned long long>(send_len));
    }
    if (hn > 0) (void)httpd_send_all(cfd, hdr, static_cast<size_t>(hn));

    if (!is_head && send_len > 0) {
        if (send_off > 0) (void)lseek(ffd, static_cast<off_t>(send_off), SEEK_SET);
        unsigned char fbuf[16384];
        uint64_t rem = send_len;
        while (rem > 0) {
            size_t want = (rem > sizeof(fbuf)) ? sizeof(fbuf) : static_cast<size_t>(rem);
            ssize_t n = read(ffd, fbuf, want);
            if (n <= 0) break;
            if (!httpd_send_all(cfd, fbuf, static_cast<size_t>(n))) break;
            rem -= static_cast<uint64_t>(n);
        }
    }
    close(ffd);
    if (verbose) {
        std::fprintf(stderr, "httpd: %s %s -> %d (%llu bytes)\n",
                     method, target.c_str(), status_code, static_cast<unsigned long long>(send_len));
    }
}

int applet_httpd(int argc, char **argv) {
    std::string bind_ip = "0.0.0.0";
    int port = 8080;
    std::string home_dir = ".";
    bool verbose = false;
    int max_reqs = 0; /* 0 = unlimited */

    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0) {
            if (std::strcmp(arg, "-h") == 0 && i + 1 < argc) {
                home_dir = argv[++i];
                continue;
            }
            std::printf("Usage: httpd [-p [ADDR:]PORT] [-h HOME_DIR] [-f] [-v] [-n MAX_REQS] [--once]\n"
                        "Clean-room zero-dependency static HTTP/1.1 server (GET/HEAD + Range 206)\n");
            return 0;
        } else if (std::strcmp(arg, "-p") == 0 && i + 1 < argc) {
            std::string spec(argv[++i]);
            size_t colon = spec.rfind(':');
            if (colon != std::string::npos) {
                bind_ip = spec.substr(0, colon);
                port = std::atoi(spec.substr(colon + 1).c_str());
            } else {
                port = std::atoi(spec.c_str());
            }
        } else if (std::strcmp(arg, "-v") == 0) {
            verbose = true;
        } else if (std::strcmp(arg, "-f") == 0) {
            /* foreground is default */
        } else if (std::strcmp(arg, "--once") == 0) {
            max_reqs = 1;
        } else if (std::strcmp(arg, "-n") == 0 && i + 1 < argc) {
            max_reqs = std::atoi(argv[++i]);
        } else {
            std::fprintf(stderr, "omnivault httpd: unrecognized option '%s'\n", arg);
            return 1;
        }
    }

    char root_buf[PATH_MAX];
    if (!realpath(home_dir.c_str(), root_buf)) {
        std::fprintf(stderr, "omnivault httpd: invalid docroot '%s': %s\n",
                     home_dir.c_str(), std::strerror(errno));
        return 1;
    }
    std::string root_real(root_buf);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        std::fprintf(stderr, "omnivault httpd: socket: %s\n", std::strerror(errno));
        return 1;
    }
    int one = 1;
    (void)setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, bind_ip.c_str(), &sa.sin_addr) != 1) {
        sa.sin_addr.s_addr = htonl(INADDR_ANY);
    }

    if (bind(lfd, reinterpret_cast<const struct sockaddr *>(&sa), sizeof(sa)) != 0) {
        std::fprintf(stderr, "omnivault httpd: bind %s:%d failed: %s\n",
                     bind_ip.c_str(), port, std::strerror(errno));
        close(lfd);
        return 1;
    }
    if (listen(lfd, 32) != 0) {
        std::fprintf(stderr, "omnivault httpd: listen failed: %s\n", std::strerror(errno));
        close(lfd);
        return 1;
    }

    g_ion_stop = 0;
    struct sigaction sa_old_int, sa_old_term, sa_new;
    std::memset(&sa_new, 0, sizeof(sa_new));
    sa_new.sa_handler = ion_sig_handler;
    (void)sigaction(SIGINT, &sa_new, &sa_old_int);
    (void)sigaction(SIGTERM, &sa_new, &sa_old_term);

    if (verbose) {
        std::fprintf(stderr, "omnivault httpd listening on %s:%d serving '%s'\n",
                     bind_ip.c_str(), port, root_real.c_str());
    }

    int served = 0;
    while (!g_ion_stop && (max_reqs <= 0 || served < max_reqs)) {
        struct pollfd pfd;
        pfd.fd = lfd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 250);
        if (pr <= 0) continue;

        int cfd = accept(lfd, nullptr, nullptr);
        if (cfd < 0) continue;
        httpd_handle_client(cfd, root_real, verbose);
        close(cfd);
        served++;
    }

    close(lfd);
    (void)sigaction(SIGINT, &sa_old_int, nullptr);
    (void)sigaction(SIGTERM, &sa_old_term, nullptr);
    return 0;
}

} /* namespace */

extern "C" int omni_ion_main(int argc, char **argv) {
    if (argc < 1) {
        return 1;
    }
    const char *prog = ion_basename(argv[0]);
    if (std::strcmp(prog, "wget") == 0)  return applet_wget(argc, argv);
    if (std::strcmp(prog, "ping") == 0)  return applet_ping(argc, argv);
    if (std::strcmp(prog, "httpd") == 0) return applet_httpd(argc, argv);

    if (argc > 1) {
        if (std::strcmp(argv[1], "wget") == 0)  return applet_wget(argc - 1, argv + 1);
        if (std::strcmp(argv[1], "ping") == 0)  return applet_ping(argc - 1, argv + 1);
        if (std::strcmp(argv[1], "httpd") == 0) return applet_httpd(argc - 1, argv + 1);
    }
    return applet_wget(argc, argv);
}
