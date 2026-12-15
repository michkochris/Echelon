/*******************************************************************************
 * Omnivault / Upper Echelon (Titan)
 * Tier 2: Parallel DAG Service Supervisor HFSM & Control CLI (Pure C++20)
 *
 * - Filename:    omni_titan.cc
 * - Layer Tier:  Tier 2 (High-Level Heavy Lifters)
 * - Language:    C++20 (-fno-exceptions -fno-rtti, zero <iostream>)
 * - Description: Explicit HFSM (SuperState::Active / SuperState::Stopping)
 *                driving parallel *.svc DAG supervision over epoll + pidfd +
 *                readiness pipes, 16-byte CRC32 heartbeats, and CLI socket.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <string>
#include <string_view>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace {

constexpr const char *kServiceDir     = "/etc/echelon/services";
constexpr const char *kSocketPath     = "/run/echelon/titan.sock";
constexpr int         kMaxEvents      = 64;
constexpr uint32_t    kHeartbeatMagic = 0x45434842u; /* "ECHB" */

struct EchelonHeartbeat {
    uint32_t magic;
    uint32_t seq;
    uint32_t flags; /* bit 0 = READY, bit 1 = RECOVERING, bit 2 = DEGRADED, upper 16 = active */
    uint32_t crc32;
};

static_assert(sizeof(EchelonHeartbeat) == 16, "EchelonHeartbeat must be 16 bytes");

enum class ServiceType  : uint8_t { Oneshot = 0, Longrun = 1 };
enum class ServiceState : uint8_t { Stopped = 0, Starting = 1, Ready = 2, Failed = 3 };
enum class ControlOp    : uint8_t { List = 1, Start = 2, Stop = 3, Status = 4 };

inline std::string_view trim(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

enum class LoadFactorState : uint8_t {
    Baseline   = 0,
    Engaged    = 1,
    Peak       = 2,
    Protective = 3
};

struct SystemMetrics {
    uint32_t load_factor;      /* 0..1000 fixed-point */
    uint32_t mem_total_kib;
    uint32_t mem_avail_kib;
    uint32_t cpu_pct;
};

class LoadFactorGovernor {
public:
    LoadFactorState state() const { return state_; }
    uint32_t load_factor() const { return current_lf_; }

    SystemMetrics sample_metrics() {
        SystemMetrics m{0, 0, 0, 0};
        parse_meminfo(m.mem_total_kib, m.mem_avail_kib);
        m.cpu_pct = calculate_cpu_pct();

        uint32_t cpu_part = m.cpu_pct * 6u;
        uint32_t mem_used_pct = 0;
        if (m.mem_total_kib > 0) {
            uint32_t used_kib = (m.mem_total_kib > m.mem_avail_kib) ? (m.mem_total_kib - m.mem_avail_kib) : 0;
            mem_used_pct = static_cast<uint32_t>((static_cast<uint64_t>(used_kib) * 100u) / m.mem_total_kib);
        }
        uint32_t mem_part = mem_used_pct * 4u;
        m.load_factor = cpu_part + mem_part;
        if (m.load_factor > 1000u) m.load_factor = 1000u;

        current_lf_ = m.load_factor;

        bool mem_critical = (m.mem_total_kib > 0 && (m.mem_avail_kib < 16384u || (m.mem_avail_kib * 100u / m.mem_total_kib) < 10u));

        if (mem_critical || m.load_factor >= 850u) {
            set_state(LoadFactorState::Protective);
        } else if (m.load_factor >= 700u) {
            eval_promotion(LoadFactorState::Peak, 700u);
        } else if (m.load_factor >= 350u) {
            eval_promotion(LoadFactorState::Engaged, 350u);
        } else {
            eval_demotion(LoadFactorState::Baseline, 275u);
        }

        return m;
    }

private:
    LoadFactorState state_ = LoadFactorState::Baseline;
    uint32_t current_lf_   = 0;
    uint32_t promo_count_  = 0;
    uint32_t demo_count_   = 0;

    uint64_t prev_user_ = 0, prev_nice_ = 0, prev_sys_ = 0, prev_idle_ = 0;

    void set_state(LoadFactorState new_state) {
        if (state_ != new_state) {
            state_ = new_state;
            promo_count_ = 0;
            demo_count_ = 0;
        }
    }

    void eval_promotion(LoadFactorState target, uint32_t thresh) {
        if (static_cast<uint8_t>(target) > static_cast<uint8_t>(state_)) {
            if (++promo_count_ >= 2) {
                set_state(target);
            }
        } else {
            eval_demotion(target, (thresh > 75u) ? (thresh - 75u) : 0u);
        }
    }

    void eval_demotion(LoadFactorState target, uint32_t low_thresh) {
        if (current_lf_ <= low_thresh) {
            if (++demo_count_ >= 4) {
                set_state(target);
            }
        } else {
            demo_count_ = 0;
        }
    }

    void parse_meminfo(uint32_t &total_kib, uint32_t &avail_kib) {
        total_kib = 0;
        avail_kib = 0;
        int fd = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return;
        char buf[1024];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n <= 0) return;
        buf[n] = '\0';

        std::string_view content(buf, static_cast<size_t>(n));
        while (!content.empty()) {
            size_t nl = content.find('\n');
            std::string_view line = (nl == std::string_view::npos) ? content : content.substr(0, nl);
            content.remove_prefix((nl == std::string_view::npos) ? content.size() : nl + 1);

            if (line.starts_with("MemTotal:")) {
                total_kib = parse_kib(line.substr(9));
            } else if (line.starts_with("MemAvailable:")) {
                avail_kib = parse_kib(line.substr(13));
            }
        }
    }

    uint32_t parse_kib(std::string_view sv) {
        sv = trim(sv);
        uint32_t val = 0;
        for (char c : sv) {
            if (c >= '0' && c <= '9') {
                val = val * 10u + static_cast<uint32_t>(c - '0');
            } else if (c == ' ' || c == 'k' || c == 'K') {
                break;
            }
        }
        return val;
    }

    uint32_t calculate_cpu_pct() {
        int fd = open("/proc/stat", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return 0;
        char buf[256];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n <= 0) return 0;
        buf[n] = '\0';

        unsigned long long u = 0, ni = 0, sys = 0, id = 0;
        if (std::sscanf(buf, "cpu %llu %llu %llu %llu", &u, &ni, &sys, &id) < 4) {
            return 0;
        }

        uint64_t total_diff = (static_cast<uint64_t>(u) + ni + sys + id) - (prev_user_ + prev_nice_ + prev_sys_ + prev_idle_);
        uint64_t idle_diff  = static_cast<uint64_t>(id) - prev_idle_;

        prev_user_ = static_cast<uint64_t>(u);
        prev_nice_ = static_cast<uint64_t>(ni);
        prev_sys_  = static_cast<uint64_t>(sys);
        prev_idle_ = static_cast<uint64_t>(id);

        if (total_diff == 0) return 0;
        uint64_t busy = (total_diff > idle_diff) ? (total_diff - idle_diff) : 0;
        return static_cast<uint32_t>((busy * 100u) / total_diff);
    }
};

/* Titan HFSM States & Events */
enum class SuperState : uint8_t { None = 0, Active = 1, Stopping = 2 };
enum class SubState   : uint8_t { None = 0, Booting = 1, Running = 2, Recovering = 3, Degraded = 4, Draining = 5 };
enum class TitanEvent : uint8_t {
    Enter = 0, Exit = 1, HeartbeatTick = 2, ControlClient = 3,
    ServiceReady = 4, ServiceExited = 5, ShutdownReq = 6
};

struct TitanRequest {
    ControlOp op;
    char      target[64];
};

struct ServiceNode {
    std::string              name;
    std::string              exec_line;
    std::vector<std::string> raw_after;
    ServiceType              type         = ServiceType::Longrun;
    ServiceState             state        = ServiceState::Stopped;
    int                      ready_fd_num = -1;

    uint32_t                 unmet_deps = 0;
    std::vector<uint32_t>    dependents;

    pid_t                    pid        = -1;
    int                      pidfd      = -1;
    int                      ready_pipe = -1;
};

enum class FdKind : uint8_t {
    ControlSock    = 0,
    PidFd          = 1,
    ReadyPipe      = 2,
    HeartbeatTimer = 3
};

static volatile sig_atomic_t g_daemon_stop = 0;

void daemon_sigterm(int) {
    g_daemon_stop = 1;
}

int pidfd_open_sys(pid_t pid, unsigned int flags) {
    return static_cast<int>(syscall(SYS_pidfd_open, pid, flags));
}

uint32_t crc32_compute(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

int parse_positive_int(std::string_view sv) {
    if (sv.empty()) return -1;
    int val = 0;
    for (char c : sv) {
        if (c < '0' || c > '9') return -1;
        val = val * 10 + (c - '0');
    }
    return val;
}

const char *state_str(ServiceState s) {
    switch (s) {
        case ServiceState::Stopped:  return "STOPPED";
        case ServiceState::Starting: return "STARTING";
        case ServiceState::Ready:    return "READY";
        case ServiceState::Failed:   return "FAILED";
    }
    return "UNKNOWN";
}

class TitanSupervisor {
public:
    bool init(int ipc_fd, int recover_mode) {
        ipc_fd_       = ipc_fd;
        recover_mode_ = (recover_mode != 0);

        epoll_fd_ = epoll_create1(EPOLL_CLOEXEC);
        if (epoll_fd_ < 0) return false;

        if (!setup_control_socket()) return false;
        if (ipc_fd_ >= 0 && !setup_heartbeat_timer()) return false;

        load_services();
        build_dag();

        transition(SuperState::Active,
                   recover_mode_ ? SubState::Recovering : SubState::Booting);
        return true;
    }

    void run_loop() {
        std::array<epoll_event, kMaxEvents> events{};

        while (super_ != SuperState::Stopping) {
            if (g_daemon_stop) {
                dispatch(TitanEvent::ShutdownReq, 0);
                break;
            }

            int n = epoll_wait(epoll_fd_, events.data(), kMaxEvents, -1);
            if (n < 0) {
                if (errno == EINTR) {
                    if (g_daemon_stop) {
                        dispatch(TitanEvent::ShutdownReq, 0);
                        break;
                    }
                    continue;
                }
                break;
            }

            for (int i = 0; i < n; ++i) {
                uint64_t raw = events[i].data.u64;
                auto kind  = static_cast<FdKind>(raw >> 32);
                auto index = static_cast<uint32_t>(raw & 0xFFFFFFFFu);

                if (kind == FdKind::ControlSock) {
                    dispatch(TitanEvent::ControlClient, 0);
                } else if (kind == FdKind::ReadyPipe) {
                    dispatch(TitanEvent::ServiceReady, index);
                } else if (kind == FdKind::PidFd) {
                    dispatch(TitanEvent::ServiceExited, index);
                } else if (kind == FdKind::HeartbeatTimer) {
                    uint64_t expirations = 0;
                    ssize_t r = read(timer_fd_, &expirations, sizeof(expirations));
                    (void)r;
                    dispatch(TitanEvent::HeartbeatTick, 0);
                }
            }
        }

        shutdown_all();
    }

private:
    SuperState super_        = SuperState::None;
    SubState   sub_          = SubState::None;
    int        epoll_fd_     = -1;
    int        sock_fd_      = -1;
    int        ipc_fd_       = -1;
    int        timer_fd_     = -1;
    bool       recover_mode_ = false;
    uint32_t   hb_seq_       = 0;

    LoadFactorGovernor governor_;
    std::vector<ServiceNode> nodes_;
    std::unordered_map<std::string_view, uint32_t> name_map_;

    /* ---------------------------------------------------------------------- */
    /* HFSM Core: Transition & Bubbling Dispatch                              */
    /* ---------------------------------------------------------------------- */

    void transition(SuperState new_super, SubState new_sub) {
        bool super_changed = (super_ != new_super);

        if (sub_ != SubState::None) {
            dispatch_sub(TitanEvent::Exit, 0);
        }
        if (super_changed && super_ != SuperState::None) {
            dispatch_super(TitanEvent::Exit, 0);
        }

        super_ = new_super;
        sub_   = new_sub;

        if (super_changed && super_ != SuperState::None) {
            dispatch_super(TitanEvent::Enter, 0);
        }
        if (sub_ != SubState::None) {
            dispatch_sub(TitanEvent::Enter, 0);
        }
    }

    void dispatch(TitanEvent ev, uint32_t idx) {
        if (dispatch_sub(ev, idx)) return;
        if (dispatch_super(ev, idx)) return;

        /* Root universal handler */
        if (ev == TitanEvent::ShutdownReq) {
            transition(SuperState::Stopping, SubState::Draining);
        }
    }

    bool dispatch_sub(TitanEvent ev, uint32_t idx) {
        switch (sub_) {
            case SubState::Booting:
                if (ev == TitanEvent::Enter) {
                    boot_initial_wave();
                    send_heartbeat(true);
                    transition(SuperState::Active, SubState::Running);
                    return true;
                }
                return false;

            case SubState::Recovering:
                if (ev == TitanEvent::Enter) {
                    dprintf(2, "[Titan HFSM] -> Active::Recovering\n");
                    boot_initial_wave();
                    send_heartbeat(true);
                    return true;
                }
                if (ev == TitanEvent::HeartbeatTick) {
                    send_heartbeat(true);
                    if (!has_failed_services()) {
                        transition(SuperState::Active, SubState::Running);
                    }
                    return true;
                }
                return false;

            case SubState::Running:
                if (ev == TitanEvent::ServiceExited) {
                    handle_process_exit(idx);
                    if (has_failed_services()) {
                        transition(SuperState::Active, SubState::Degraded);
                    }
                    return true;
                }
                return false;

            case SubState::Degraded:
                if (ev == TitanEvent::Enter) {
                    dprintf(2, "[Titan HFSM] -> Active::Degraded (service fault)\n");
                    return true;
                }
                if (ev == TitanEvent::ServiceReady) {
                    handle_readiness(idx);
                    if (!has_failed_services()) {
                        transition(SuperState::Active, SubState::Running);
                    }
                    return true;
                }
                return false;

            case SubState::Draining:
                if (ev == TitanEvent::Enter) {
                    shutdown_all();
                    return true;
                }
                return false;

            default:
                return false;
        }
    }

    bool dispatch_super(TitanEvent ev, uint32_t idx) {
        if (super_ == SuperState::Active) {
            if (ev == TitanEvent::HeartbeatTick) {
                send_heartbeat(true);
                return true;
            }
            if (ev == TitanEvent::ControlClient) {
                handle_control_client();
                return true;
            }
            if (ev == TitanEvent::ServiceReady) {
                handle_readiness(idx);
                return true;
            }
            if (ev == TitanEvent::ServiceExited) {
                handle_process_exit(idx);
                return true;
            }
        }
        return false;
    }

    bool has_failed_services() const {
        for (const auto &node : nodes_) {
            if (node.state == ServiceState::Failed) return true;
        }
        return false;
    }

    /* ---------------------------------------------------------------------- */
    /* Epoll, IPC & Service DAG Mechanics                                     */
    /* ---------------------------------------------------------------------- */

    static uint64_t pack_tag(FdKind kind, uint32_t idx) {
        return (static_cast<uint64_t>(kind) << 32) | static_cast<uint64_t>(idx);
    }

    bool add_epoll(int fd, FdKind kind, uint32_t idx) {
        epoll_event ev{};
        ev.events   = EPOLLIN;
        ev.data.u64 = pack_tag(kind, idx);
        return epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &ev) == 0;
    }

    bool setup_heartbeat_timer() {
        timer_fd_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
        if (timer_fd_ < 0) return false;

        itimerspec its{};
        its.it_interval.tv_sec  = 1;
        its.it_interval.tv_nsec = 0;
        its.it_value.tv_sec     = 1;
        its.it_value.tv_nsec    = 0;

        if (timerfd_settime(timer_fd_, 0, &its, nullptr) < 0) {
            close(timer_fd_);
            timer_fd_ = -1;
            return false;
        }
        return add_epoll(timer_fd_, FdKind::HeartbeatTimer, 0);
    }

    void send_heartbeat(bool ready) {
        SystemMetrics m = governor_.sample_metrics();
        (void)m;
        if (ipc_fd_ < 0) return;

        uint32_t active = 0;
        for (const auto &node : nodes_) {
            if (node.state == ServiceState::Ready || node.state == ServiceState::Starting) {
                ++active;
            }
        }

        EchelonHeartbeat hb{};
        hb.magic = kHeartbeatMagic;
        hb.seq   = ++hb_seq_;
        hb.flags = (ready ? 1u : 0u)
                 | (sub_ == SubState::Recovering ? 2u : 0u)
                 | (sub_ == SubState::Degraded ? 4u : 0u)
                 | ((active & 0xFFFFu) << 16);
        hb.crc32 = crc32_compute(reinterpret_cast<const uint8_t *>(&hb), 12);

        ssize_t unused = send(ipc_fd_, &hb, sizeof(hb), MSG_DONTWAIT | MSG_NOSIGNAL);
        (void)unused;
    }

    bool setup_control_socket() {
        unlink(kSocketPath);
        sock_fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (sock_fd_ < 0) return false;

        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, kSocketPath, sizeof(addr.sun_path) - 1);

        if (bind(sock_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
            close(sock_fd_);
            return false;
        }
        if (listen(sock_fd_, 16) < 0) {
            close(sock_fd_);
            return false;
        }
        return add_epoll(sock_fd_, FdKind::ControlSock, 0);
    }

    void parse_svc_file(const char *path) {
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return;

        char buf[4096];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n <= 0) return;
        buf[n] = '\0';

        ServiceNode node;
        std::string_view content(buf, static_cast<size_t>(n));

        while (!content.empty()) {
            size_t nl = content.find('\n');
            std::string_view line = (nl == std::string_view::npos) ? content : content.substr(0, nl);
            content.remove_prefix((nl == std::string_view::npos) ? content.size() : nl + 1);

            line = trim(line);
            if (line.empty() || line.front() == '#') continue;

            size_t eq = line.find('=');
            if (eq == std::string_view::npos) continue;

            std::string_view key = trim(line.substr(0, eq));
            std::string_view val = trim(line.substr(eq + 1));

            if (key == "name") {
                node.name = std::string(val);
            } else if (key == "exec") {
                node.exec_line = std::string(val);
            } else if (key == "type") {
                node.type = (val == "oneshot") ? ServiceType::Oneshot : ServiceType::Longrun;
            } else if (key == "ready_fd") {
                node.ready_fd_num = parse_positive_int(val);
            } else if (key == "after") {
                while (!val.empty()) {
                    size_t comma = val.find(',');
                    std::string_view dep = trim((comma == std::string_view::npos) ? val : val.substr(0, comma));
                    if (!dep.empty()) node.raw_after.emplace_back(dep);
                    val.remove_prefix((comma == std::string_view::npos) ? val.size() : comma + 1);
                }
            }
        }

        if (!node.name.empty() && !node.exec_line.empty()) {
            nodes_.push_back(std::move(node));
        }
    }

    void load_services() {
        DIR *dir = opendir(kServiceDir);
        if (!dir) return;

        struct dirent *ent;
        while ((ent = readdir(dir)) != nullptr) {
            std::string_view fname(ent->d_name);
            if (fname.size() > 4 && fname.substr(fname.size() - 4) == ".svc") {
                std::string full_path = std::string(kServiceDir) + "/" + std::string(fname);
                parse_svc_file(full_path.c_str());
            }
        }
        closedir(dir);
    }

    void build_dag() {
        name_map_.reserve(nodes_.size());
        for (uint32_t i = 0; i < nodes_.size(); ++i) {
            name_map_[nodes_[i].name] = i;
        }

        for (uint32_t i = 0; i < nodes_.size(); ++i) {
            for (const auto &dep_name : nodes_[i].raw_after) {
                auto it = name_map_.find(dep_name);
                if (it != name_map_.end()) {
                    nodes_[it->second].dependents.push_back(i);
                    nodes_[i].unmet_deps++;
                }
            }
        }
    }

    void boot_initial_wave() {
        for (uint32_t i = 0; i < nodes_.size(); ++i) {
            if (nodes_[i].unmet_deps == 0 && nodes_[i].state == ServiceState::Stopped) {
                launch_service(i);
            }
        }
    }

    void mark_ready_and_fanout(uint32_t idx) {
        if (nodes_[idx].state == ServiceState::Ready) return;
        nodes_[idx].state = ServiceState::Ready;

        for (uint32_t dep_idx : nodes_[idx].dependents) {
            if (nodes_[dep_idx].unmet_deps > 0) {
                nodes_[dep_idx].unmet_deps--;
            }
            if (nodes_[dep_idx].unmet_deps == 0 && nodes_[dep_idx].state == ServiceState::Stopped) {
                launch_service(dep_idx);
            }
        }
    }

    bool launch_service(uint32_t idx) {
        auto &node = nodes_[idx];
        if (node.state == ServiceState::Starting || node.state == ServiceState::Ready) {
            return true;
        }

        int ready_pipe[2] = {-1, -1};
        bool use_ready_pipe = (node.type == ServiceType::Longrun && node.ready_fd_num >= 3);
        if (use_ready_pipe && pipe2(ready_pipe, O_CLOEXEC) < 0) {
            return false;
        }

        std::vector<std::string> tokens;
        std::string_view rem(node.exec_line);
        while (!rem.empty()) {
            rem = trim(rem);
            if (rem.empty()) break;
            size_t sp = rem.find(' ');
            tokens.emplace_back((sp == std::string_view::npos) ? rem : rem.substr(0, sp));
            rem.remove_prefix((sp == std::string_view::npos) ? rem.size() : sp + 1);
        }
        if (tokens.empty()) return false;

        std::vector<char *> argv;
        argv.reserve(tokens.size() + 1);
        for (auto &t : tokens) argv.push_back(t.data());
        argv.push_back(nullptr);

        pid_t pid = fork();
        if (pid < 0) {
            if (use_ready_pipe) {
                close(ready_pipe[0]);
                close(ready_pipe[1]);
            }
            return false;
        }

        if (pid == 0) {
            if (use_ready_pipe) {
                close(ready_pipe[0]);
                if (ready_pipe[1] != node.ready_fd_num) {
                    dup2(ready_pipe[1], node.ready_fd_num);
                    close(ready_pipe[1]);
                } else {
                    int flags = fcntl(ready_pipe[1], F_GETFD);
                    fcntl(ready_pipe[1], F_SETFD, flags & ~FD_CLOEXEC);
                }
            }
            setsid();
            execve(argv[0], argv.data(), environ);
            _exit(127);
        }

        node.pid   = pid;
        node.state = ServiceState::Starting;

        node.pidfd = pidfd_open_sys(pid, 0);
        if (node.pidfd >= 0) {
            add_epoll(node.pidfd, FdKind::PidFd, idx);
        }

        if (use_ready_pipe) {
            close(ready_pipe[1]);
            node.ready_pipe = ready_pipe[0];
            add_epoll(node.ready_pipe, FdKind::ReadyPipe, idx);
        } else if (node.type == ServiceType::Longrun) {
            mark_ready_and_fanout(idx);
        }

        return true;
    }

    void stop_service(uint32_t idx) {
        auto &node = nodes_[idx];
        if (node.pid > 0) {
            kill(-node.pid, SIGTERM);
        }
        if (node.ready_pipe >= 0) {
            epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, node.ready_pipe, nullptr);
            close(node.ready_pipe);
            node.ready_pipe = -1;
        }
        node.state = ServiceState::Stopped;
    }

    void handle_readiness(uint32_t idx) {
        auto &node = nodes_[idx];
        char byte = 0;
        ssize_t n = read(node.ready_pipe, &byte, 1);
        epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, node.ready_pipe, nullptr);
        close(node.ready_pipe);
        node.ready_pipe = -1;

        if (n > 0) {
            mark_ready_and_fanout(idx);
        }
    }

    void handle_process_exit(uint32_t idx) {
        auto &node = nodes_[idx];
        int status = 0;
        waitpid(node.pid, &status, WNOHANG);

        if (node.pidfd >= 0) {
            epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, node.pidfd, nullptr);
            close(node.pidfd);
            node.pidfd = -1;
        }
        node.pid = -1;

        if (node.type == ServiceType::Oneshot) {
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
                mark_ready_and_fanout(idx);
            } else {
                node.state = ServiceState::Failed;
                dprintf(2, "[Titan Fault] Service '%s' (oneshot) failed with exit code %d\n",
                        node.name.c_str(), WIFEXITED(status) ? WEXITSTATUS(status) : -1);
            }
        } else {
            if (node.state != ServiceState::Stopped) {
                node.state = ServiceState::Failed;
                dprintf(2, "[Titan Fault] Service '%s' (longrun, pid=%d) exited unexpectedly with status %d\n",
                        node.name.c_str(), static_cast<int>(node.pid), status);
            }
        }
    }

    void handle_control_client() {
        int cfd = accept4(sock_fd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (cfd < 0) return;

        TitanRequest req{};
        ssize_t n = read(cfd, &req, sizeof(req));
        if (n == sizeof(req)) {
            req.target[sizeof(req.target) - 1] = '\0';
            std::string_view target(req.target);

            if (req.op == ControlOp::List) {
                for (const auto &node : nodes_) {
                    dprintf(cfd, "  [%-8s] %s (%s)\n",
                            state_str(node.state),
                            node.name.c_str(),
                            node.type == ServiceType::Oneshot ? "oneshot" : "longrun");
                }
            } else {
                auto it = name_map_.find(target);
                if (it == name_map_.end()) {
                    dprintf(cfd, "error: service '%s' not found\n", req.target);
                } else {
                    uint32_t idx = it->second;
                    if (req.op == ControlOp::Start) {
                        launch_service(idx);
                        dprintf(cfd, "[Titan] started '%s'\n", req.target);
                    } else if (req.op == ControlOp::Stop) {
                        stop_service(idx);
                        dprintf(cfd, "[Titan] stopped '%s'\n", req.target);
                    } else if (req.op == ControlOp::Status) {
                        dprintf(cfd, "%s: %s (pid=%d)\n",
                                req.target, state_str(nodes_[idx].state), static_cast<int>(nodes_[idx].pid));
                    }
                }
            }
        }
        close(cfd);
    }

    void shutdown_all() {
        for (uint32_t i = 0; i < nodes_.size(); ++i) {
            stop_service(i);
        }
        if (timer_fd_ >= 0) close(timer_fd_);
        if (ipc_fd_ >= 0) close(ipc_fd_);
        if (sock_fd_ >= 0) close(sock_fd_);
        unlink(kSocketPath);
        if (epoll_fd_ >= 0) close(epoll_fd_);
    }
};

} /* namespace */

/* Called by omni_solaris.c (Tier 1) after fork() */
extern "C" int omni_titan_daemon(int ipc_fd, int recover_mode) {
    struct sigaction sa{};
    sa.sa_handler = daemon_sigterm;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);

    TitanSupervisor sup;
    if (!sup.init(ipc_fd, recover_mode)) {
        dprintf(2, "[Titan] Failed to initialize supervisor.\n");
        return 1;
    }

    sup.run_loop();
    return 0;
}

/* CLI entry point: `service {list|start|stop|status} [name]` or `titan --daemon` */
extern "C" int omni_titan_main(int argc, char **argv) {
    if (argc >= 2 && std::string_view(argv[1]) == "--daemon") {
        return omni_titan_daemon(-1, 0);
    }

    if (argc < 2) {
        dprintf(1, "Usage: service {list|start|stop|status} [service_name]\n");
        return 0;
    }

    TitanRequest req{};
    std::string_view action(argv[1]);

    if (action == "list") {
        req.op = ControlOp::List;
    } else if (action == "start") {
        req.op = ControlOp::Start;
    } else if (action == "stop") {
        req.op = ControlOp::Stop;
    } else if (action == "status") {
        req.op = ControlOp::Status;
    } else {
        dprintf(2, "error: unknown action '%s'\n", argv[1]);
        return 1;
    }

    if (req.op != ControlOp::List) {
        if (argc < 3) {
            dprintf(2, "error: service name required\n");
            return 1;
        }
        std::strncpy(req.target, argv[2], sizeof(req.target) - 1);
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        dprintf(2, "error: socket() failed\n");
        return 1;
    }

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, kSocketPath, sizeof(addr.sun_path) - 1);

    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
        dprintf(2, "error: cannot connect to Titan daemon at %s\n", kSocketPath);
        close(fd);
        return 1;
    }

    ssize_t w = write(fd, &req, sizeof(req));
    (void)w;

    char buf[1024];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        ssize_t out = write(1, buf, static_cast<size_t>(n));
        (void)out;
    }

    close(fd);
    return 0;
}
