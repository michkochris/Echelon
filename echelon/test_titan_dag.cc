/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Native Zero-Heap C++20 Unit Test Runner for Titan DAG, Layer 0 Config/FSM,
 * A/B Ping-Pong state.shm Torn-Write Recovery, & Post-pidfd_open Ownership
 *
 * - Filename:    test_titan_dag.cc
 * - Language:    C++20 (-std=c++20 -fno-exceptions -fno-rtti -DECHELON_UNIT_TEST)
 * - License:     GNU General Public License v3.0 (GPLv3)
 ******************************************************************************/

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

#include "omni_titan.cc"

static int g_pass = 0;
static int g_fail = 0;

static void check(bool cond, const char *label) {
    if (cond) {
        g_pass++;
        printf("  [PASS] %s\n", label);
    } else {
        g_fail++;
        printf("  [FAIL] %s\n", label);
    }
}

static bool write_text_file(const char *path, const char *content) {
    FILE *fp = fopen(path, "w");
    if (!fp) {
        return false;
    }
    fputs(content, fp);
    fclose(fp);
    return true;
}

static void test_dag_topo_and_wave_fanout() {
    printf("[Test 1] DAG topological order & in_degree == 0 fanout\n");
    echelon::TitanSupervisor sup;

    int a = sup.add_or_get_slot("udev-coldplug");
    int b = sup.add_or_get_slot("net-loopback");
    int c = sup.add_or_get_slot("syslogd");
    int d = sup.add_or_get_slot("sshd");

    echelon::copy_cstr(sup.slot_at(a)->exec_cmd, echelon::MAX_EXEC_LEN, "/bin/true");
    echelon::copy_cstr(sup.slot_at(b)->exec_cmd, echelon::MAX_EXEC_LEN, "/bin/true");
    echelon::copy_cstr(sup.slot_at(c)->exec_cmd, echelon::MAX_EXEC_LEN, "/bin/true");
    echelon::copy_cstr(sup.slot_at(d)->exec_cmd, echelon::MAX_EXEC_LEN, "/bin/true");

    echelon::parse_after_list(sup.slot_at(b), "udev-coldplug");
    echelon::parse_after_list(sup.slot_at(c), "udev-coldplug");
    echelon::parse_after_list(sup.slot_at(d), "net-loopback,syslogd");

    int cycles = sup.build_dag();
    check(cycles == 0, "Acyclic 4-node DAG reports 0 cycles");
    check(sup.topo_count() == 4, "All 4 nodes included in topological order");
    check(sup.slot_at(a)->unmet_deps == 0, "Wave 0 root has unmet_deps == 0");
    check(sup.slot_at(b)->unmet_deps == 1, "net-loopback has 1 unmet dep");
    check(sup.slot_at(d)->unmet_deps == 2, "sshd has 2 unmet deps (fan-in)");
    check(sup.topo_at(0) == a, "udev-coldplug is scheduled first");
    check(sup.topo_at(3) == d, "sshd is scheduled last");
}

static void test_dag_cycle_detection() {
    printf("[Test 2] Kahn's algorithm cycle detection (A -> B -> A)\n");
    echelon::TitanSupervisor sup;

    int ok = sup.add_or_get_slot("root-ok");
    int a  = sup.add_or_get_slot("cycle-a");
    int b  = sup.add_or_get_slot("cycle-b");

    echelon::parse_after_list(sup.slot_at(a), "cycle-b");
    echelon::parse_after_list(sup.slot_at(b), "cycle-a");

    int cycles = sup.build_dag();
    check(cycles == 2, "2 cyclic units detected");
    check(!sup.slot_at(ok)->in_cycle, "Non-cyclic root-ok remains valid");
    check(sup.slot_at(a)->in_cycle && utility_sm_state(&sup.slot_at(a)->sm) == (int)ECHELON_SVC_FAILED,
          "cycle-a transitioned to ECHELON_SVC_FAILED (ELOOP)");
    check(sup.slot_at(b)->in_cycle && utility_sm_state(&sup.slot_at(b)->sm) == (int)ECHELON_SVC_FAILED,
          "cycle-b transitioned to ECHELON_SVC_FAILED (ELOOP)");
    check(sup.topo_count() == 1 && sup.topo_at(0) == ok, "Only acyclic unit enters topo_order");
}

static void test_layer0_config_overlay_and_prep_pool() {
    printf("[Test 3] Layer 0 utility_config /etc + /run overlay & bounded prep pool\n");
    char base_dir[] = "/tmp/echelon_test_XXXXXX";
    char *tmp = mkdtemp(base_dir);
    check(tmp != nullptr, "Created temporary test root");
    if (!tmp) {
        return;
    }

    char etc_dir[256];
    char run_dir[256];
    snprintf(etc_dir, sizeof(etc_dir), "%s/etc", tmp);
    snprintf(run_dir, sizeof(run_dir), "%s/run", tmp);
    mkdir(etc_dir, 0755);
    mkdir(run_dir, 0755);

    char f1[300], f2[300], f3[300], f4[300], f5[300];
    snprintf(f1, sizeof(f1), "%s/syslogd.svc", etc_dir);
    snprintf(f2, sizeof(f2), "%s/syslogd.svc", run_dir);
    snprintf(f3, sizeof(f3), "%s/net.svc", etc_dir);
    snprintf(f4, sizeof(f4), "%s/sshd.svc", etc_dir);
    snprintf(f5, sizeof(f5), "%s/cron.svc", etc_dir);

    write_text_file(f1,
        "[Service]\n"
        "name=syslogd\n"
        "exec=/bin/sh -c true\n"
        "type=longrun\n"
        "ready_fd=3\n"
        "memory_max=32M\n"
    );
    /* /run overlay overrides memory_max and adds listen_socket */
    write_text_file(f2,
        "memory_max=64M\n"
        "listen_socket=unix:/run/echelon/syslog.sock\n"
    );
    write_text_file(f3, "name=net\nexec=/bin/sh -c true\ntype=oneshot\n");
    write_text_file(f4, "name=sshd\nexec=/bin/sh -c true\nafter=net,syslogd\nlisten_socket=tcp:2222\n");
    write_text_file(f5, "name=cron\nexec=/bin/sh -c true\nafter=syslogd\n");

    echelon::TitanSupervisor sup;
    sup.load_and_prep_services(etc_dir, run_dir);
    int cycles = sup.build_dag();

    check(sup.node_count() == 4, "Loaded 4 merged services across /etc + /run via worker pool");
    check(cycles == 0, "Overlayed service graph is acyclic");

    int sys_idx = sup.find_slot_by_name("syslogd");
    const echelon::ServiceSlot *s = sup.slot_at(sys_idx);
    check(sys_idx >= 0 && s != nullptr, "Found syslogd unit");
    if (s != nullptr) {
        check(strcmp(s->memory_max, "64M") == 0, "/run overlay overrode memory_max=64M");
        check(strcmp(s->listen_socket, "unix:/run/echelon/syslog.sock") == 0,
              "/run overlay applied listen_socket=unix:/run/echelon/syslog.sock");
        check(s->ready_fd_target == 3, "Base /etc ready_fd=3 preserved under overlay");
        check(s->elf_valid, "Layer 0 utility_antimatter accepted host /bin/sh ELF");
    }

    unlink(f1); unlink(f2); unlink(f3); unlink(f4); unlink(f5);
    rmdir(etc_dir); rmdir(run_dir); rmdir(tmp);
}

static void test_layer0_fsm_transitions() {
    printf("[Test 4] Layer 0 utility_state service lifecycle FSM\n");
    echelon::ServiceSlot s;
    echelon::TitanSupervisor::init_slot_defaults(&s);

    check(utility_sm_state(&s.sm) == (int)ECHELON_SVC_STOPPED, "Starts in STOPPED");
    check(utility_sm_step(&s.sm, echelon::SVC_EV_LAUNCH) == UTILITY_SUCCESS &&
          utility_sm_state(&s.sm) == (int)ECHELON_SVC_STARTING, "STOPPED -> STARTING");
    check(utility_sm_step(&s.sm, echelon::SVC_EV_READY) == UTILITY_SUCCESS &&
          utility_sm_state(&s.sm) == (int)ECHELON_SVC_READY, "STARTING -> READY");
    check(utility_sm_step(&s.sm, echelon::SVC_EV_RELOAD) == UTILITY_SUCCESS &&
          utility_sm_state(&s.sm) == (int)ECHELON_SVC_RELOADING, "READY -> RELOADING");
    check(utility_sm_step(&s.sm, echelon::SVC_EV_RELOAD_DONE) == UTILITY_SUCCESS &&
          utility_sm_state(&s.sm) == (int)ECHELON_SVC_READY, "RELOADING -> READY");
    check(utility_sm_step(&s.sm, echelon::SVC_EV_CRASH) == UTILITY_SUCCESS &&
          utility_sm_state(&s.sm) == (int)ECHELON_SVC_BACKOFF, "READY -> BACKOFF on crash");
    check(utility_sm_step(&s.sm, echelon::SVC_EV_BACKOFF_RETRY) == UTILITY_SUCCESS &&
          utility_sm_state(&s.sm) == (int)ECHELON_SVC_STARTING, "BACKOFF -> STARTING on retry");
}

static void test_ab_ping_pong_shm_torn_write() {
    printf("[Test 5] Guardrail #3: A/B ping-pong state.shm survives mid-write SIGKILL\n");
    static echelon_shm_table_t tbl;
    memset(&tbl, 0, sizeof(tbl));

    echelon_shm_buffer_t snap1;
    memset(&snap1, 0, sizeof(snap1));
    snap1.active_slots = 1;
    echelon::copy_cstr(snap1.entries[0].name, sizeof(snap1.entries[0].name), "sshd");
    snap1.entries[0].pid = 1042;
    snap1.entries[0].state = ECHELON_SVC_READY;

    int slot_a = echelon_shm_commit(&tbl, &snap1);
    check(slot_a == 0, "First commit lands in slot A (0)");
    check(echelon_shm_pick_latest(&tbl) == 0 && tbl.slots[0].generation == 1,
          "pick_latest selects slot A (gen=1)");

    echelon_shm_buffer_t snap2 = snap1;
    snap2.entries[0].pid = 2042;
    int slot_b = echelon_shm_commit(&tbl, &snap2);
    check(slot_b == 1, "Second commit ping-pongs into slot B (1)");
    check(echelon_shm_pick_latest(&tbl) == 1 && tbl.slots[1].generation == 2,
          "pick_latest selects slot B (gen=2)");

    /* Simulate SIGKILL tearing slot B mid-write by corrupting payload after gen bump */
    tbl.slots[1].entries[0].pid ^= 0xDEAD;
    int recovered = echelon_shm_pick_latest(&tbl);
    check(recovered == 0, "Corrupted slot B rejected; recovery falls back to valid slot A");
    check(tbl.slots[recovered].generation == 1 && tbl.slots[recovered].entries[0].pid == 1042,
          "Recovered intact slot A (gen=1, pid=1042)");

    echelon_shm_buffer_t local_copy;
    check(echelon_shm_read_snapshot(&tbl, 0, &local_copy) == 1 &&
          local_copy.entries[0].pid == 1042,
          "Race-free local-copy snapshot reader validates intact slot A");
    check(echelon_shm_read_snapshot(&tbl, 1, &local_copy) == 0,
          "Race-free local-copy snapshot reader rejects torn slot B");
}

static void test_post_pidfd_ownership_guard() {
    printf("[Test 6] Guardrail #4: /proc/<pid>/stat start_ticks & cgroup ownership guard\n");
    pid_t me = getpid();
    uint64_t ticks = 0;
    int rc = echelon_read_proc_start_ticks(me, &ticks);
    check(rc == 0 && ticks > 0, "Read live process start_ticks from /proc/self/stat");

    int ok = echelon_verify_pid_ownership(me, "self-unit", ticks, 0);
    check(ok == 1, "Matching start_ticks passes ownership verification");

    int bad_ticks = echelon_verify_pid_ownership(me, "self-unit", ticks + 99999ULL, 0);
    check(bad_ticks == 0, "Recycled PID with mismatched start_ticks is rejected");

    int bad_cg = echelon_verify_pid_ownership(me, "nonexistent-cg", ticks, 1);
    check(bad_cg == 0, "Strict cgroup match rejects process outside /echelon/nonexistent-cg");
}

static void test_watchdog_cgroup_parsing_and_fd_autoassign() {
    printf("[Test 7] .svc watchdog/cgroup limits parsing & watchdog_fd auto-assignment\n");
    char base_dir[] = "/tmp/echelon_wd_XXXXXX";
    char *tmp = mkdtemp(base_dir);
    check(tmp != nullptr, "Created temporary watchdog test root");
    if (!tmp) {
        return;
    }

    char etc_dir[256];
    char run_dir[256];
    snprintf(etc_dir, sizeof(etc_dir), "%s/etc", tmp);
    snprintf(run_dir, sizeof(run_dir), "%s/run", tmp);
    mkdir(etc_dir, 0755);
    mkdir(run_dir, 0755);

    char f_api[300], f_api_ov[300], f_db[300];
    snprintf(f_api, sizeof(f_api), "%s/api.svc", etc_dir);
    snprintf(f_api_ov, sizeof(f_api_ov), "%s/api.svc", run_dir);
    snprintf(f_db, sizeof(f_db), "%s/db.svc", etc_dir);

    write_text_file(f_api,
        "[Service]\n"
        "name=api\n"
        "exec=/bin/sh -c true\n"
        "ready_fd=3\n"
        "listen_socket=tcp:8080\n"
        "watchdog_ms=5000\n"
        "cpu_max=50000 100000\n"
        "pids_max=128\n"
    );
    write_text_file(f_api_ov,
        "watchdog_ms=2500\n"
        "pids_max=256\n"
    );
    write_text_file(f_db,
        "name=db\n"
        "exec=/bin/sh -c true\n"
        "watchdog_ms=4000\n"
        "watchdog_fd=7\n"
        "cpu_max=max 100000\n"
    );

    echelon::TitanSupervisor sup;
    sup.load_and_prep_services(etc_dir, run_dir);

    int api_idx = sup.find_slot_by_name("api");
    int db_idx  = sup.find_slot_by_name("db");
    const echelon::ServiceSlot *api = sup.slot_at(api_idx);
    const echelon::ServiceSlot *db  = sup.slot_at(db_idx);

    check(api != nullptr && db != nullptr, "Loaded api and db units with watchdog/cgroup fields");
    if (api) {
        check(api->watchdog_ms == 2500u, "/run overlay overrode watchdog_ms=2500");
        check(strcmp(api->cpu_max, "50000 100000") == 0, "Parsed cpu_max='50000 100000'");
        check(strcmp(api->pids_max, "256") == 0, "/run overlay overrode pids_max=256");
        check(api->watchdog_fd_target == 5,
              "Auto-assigned watchdog_fd=5 avoiding ready_fd=3 and listen_fd=4");
        check((api->health_flags & ECHELON_HEALTH_WATCHDOG_ON) != 0u,
              "ECHELON_HEALTH_WATCHDOG_ON flag set on api");
    }
    if (db) {
        check(db->watchdog_ms == 4000u && db->watchdog_fd_target == 7,
              "Explicit watchdog_fd=7 preserved on db");
    }

    unlink(f_api); unlink(f_api_ov); unlink(f_db);
    rmdir(etc_dir); rmdir(run_dir); rmdir(tmp);
}

static void test_shm_v2_telemetry_roundtrip() {
    printf("[Test 8] state.shm v2 CRC32 round-trip with boot & watchdog timestamps\n");
    static echelon_shm_table_t tbl;
    memset(&tbl, 0, sizeof(tbl));

    check(ECHELON_SHM_VERSION == 2u, "ECHELON_SHM_VERSION == 2u");
    check(ECHELON_FD_KIND_WATCHDOG == 4u, "ECHELON_FD_KIND_WATCHDOG == 4u");

    echelon_shm_buffer_t snap;
    memset(&snap, 0, sizeof(snap));
    snap.active_slots = 1;
    snap.supervisor_boot_ms = 10000ULL;
    echelon::copy_cstr(snap.entries[0].name, sizeof(snap.entries[0].name), "metricsd");
    snap.entries[0].pid          = 4242;
    snap.entries[0].state        = ECHELON_SVC_READY;
    snap.entries[0].launch_ms    = 10050ULL;
    snap.entries[0].ready_ms     = 10185ULL;
    snap.entries[0].last_wd_ms   = 11200ULL;
    snap.entries[0].watchdog_ms  = 3000u;
    snap.entries[0].health_flags = ECHELON_HEALTH_WATCHDOG_ON;

    int idx = echelon_shm_commit(&tbl, &snap);
    check(idx == 0, "Committed state.shm v2 snapshot into slot 0");

    echelon_shm_buffer_t out;
    int valid = echelon_shm_read_snapshot(&tbl, idx, &out);
    check(valid == 1, "CRC32 validated state.shm v2 snapshot");
    check(out.version == 2u && out.supervisor_boot_ms == 10000ULL,
          "Preserved version=2 and supervisor_boot_ms=10000");
    check(out.entries[0].launch_ms == 10050ULL && out.entries[0].ready_ms == 10185ULL,
          "Preserved launch_ms and ready_ms");
    check(out.entries[0].last_wd_ms == 11200ULL &&
          out.entries[0].watchdog_ms == 3000u &&
          (out.entries[0].health_flags & ECHELON_HEALTH_WATCHDOG_ON) != 0u,
          "Preserved watchdog telemetry and health_flags");
}

static void test_watchdog_pet_and_stall_self_heal() {
    printf("[Test 9] Watchdog pipe petting and active stall self-healing sweep\n");
    echelon::TitanSupervisor sup;
    int idx = sup.add_or_get_slot("wd-worker");
    echelon::ServiceSlot *s = sup.slot_at(idx);
    check(s != nullptr, "Allocated wd-worker slot");
    if (!s) {
        return;
    }

    int pfd[2] = { -1, -1 };
    check(pipe2(pfd, O_CLOEXEC | O_NONBLOCK) == 0, "Created non-blocking watchdog pipe");
    if (pfd[0] < 0) {
        return;
    }

    pid_t dummy = fork();
    if (dummy == 0) {
        setpgid(0, 0);
        execl("/bin/sleep", "sleep", "30", (char *)nullptr);
        _exit(127);
    }
    check(dummy > 0, "Spawned dummy child for watchdog stall test");

    s->pid                = dummy;
    s->watchdog_ms        = 1000u;
    s->watchdog_pipe_read = pfd[0];
    s->launch_ms          = echelon::monotonic_ms_u64();
    s->ready_ms           = s->launch_ms;
    s->last_wd_ms         = s->launch_ms;
    s->health_flags       = ECHELON_HEALTH_WATCHDOG_ON | ECHELON_HEALTH_STALLED;
    (void)utility_sm_force_state(&s->sm, (int)ECHELON_SVC_READY, echelon::SVC_EV_READY);

    /* Pet the watchdog pipe: must clear ECHELON_HEALTH_STALLED */
    const char beat = '1';
    ssize_t wn = write(pfd[1], &beat, 1);
    check(wn == 1, "Wrote heartbeat byte to watchdog pipe");
    sup.handle_watchdog_pipe(idx);
    check((s->health_flags & ECHELON_HEALTH_STALLED) == 0u,
          "Watchdog pet cleared ECHELON_HEALTH_STALLED");

    /* Sweep before deadline: 0 stalled */
    int early = sup.sweep_watchdogs(s->last_wd_ms + 500ULL);
    check(early == 0 && (s->health_flags & ECHELON_HEALTH_STALLED) == 0u,
          "sweep_watchdogs before deadline reports 0 stalled");

    /* Sweep past deadline: marks STALLED and terminates dummy child */
    int late = sup.sweep_watchdogs(s->last_wd_ms + 2500ULL);
    check(late == 1 && (s->health_flags & ECHELON_HEALTH_STALLED) != 0u,
          "sweep_watchdogs past deadline marks ECHELON_HEALTH_STALLED");

    int wstatus = 0;
    pid_t reaped = waitpid(dummy, &wstatus, 0);
    check(reaped == dummy && WIFSIGNALED(wstatus),
          "Stalled child received self-heal termination signal and was reaped cleanly");

    close(pfd[1]);
    if (s->watchdog_pipe_read >= 0) {
        close(s->watchdog_pipe_read);
        s->watchdog_pipe_read = -1;
    }
}

static void test_blame_and_tree_reports() {
    printf("[Test 10] Boot critical-path blame & parallel wave DAG tree reports\n");
    echelon::TitanSupervisor sup;
    int a = sup.add_or_get_slot("fast-root");
    int b = sup.add_or_get_slot("slow-net");
    int c = sup.add_or_get_slot("app-srv");
    int x = sup.add_or_get_slot("loop-x");
    int y = sup.add_or_get_slot("loop-y");

    echelon::parse_after_list(sup.slot_at(c), "fast-root,slow-net");
    echelon::parse_after_list(sup.slot_at(x), "loop-y");
    echelon::parse_after_list(sup.slot_at(y), "loop-x");
    int cycles = sup.build_dag();
    check(cycles == 2, "DAG detected 2 cyclic units alongside 3 healthy units");
    check(sup.slot_at(a)->dag_wave == 0 && sup.slot_at(b)->dag_wave == 0 && sup.slot_at(c)->dag_wave == 1,
          "Computed parallel waves: fast-root/slow-net in wave 0, app-srv in wave 1");

    sup.slot_at(a)->launch_ms = 1000ULL; sup.slot_at(a)->ready_ms = 1040ULL; /* 40ms */
    sup.slot_at(b)->launch_ms = 1000ULL; sup.slot_at(b)->ready_ms = 1320ULL; /* 320ms */
    sup.slot_at(c)->launch_ms = 1320ULL; sup.slot_at(c)->ready_ms = 1420ULL; /* 100ms */
    (void)utility_sm_force_state(&sup.slot_at(a)->sm, (int)ECHELON_SVC_READY, echelon::SVC_EV_READY);
    (void)utility_sm_force_state(&sup.slot_at(b)->sm, (int)ECHELON_SVC_READY, echelon::SVC_EV_READY);
    (void)utility_sm_force_state(&sup.slot_at(c)->sm, (int)ECHELON_SVC_READY, echelon::SVC_EV_READY);

    char blame_buf[4096];
    int failed = 0;
    sup.format_blame_report(blame_buf, sizeof(blame_buf), 0u, &failed);
    const char *p_slow = strstr(blame_buf, "slow-net");
    const char *p_app  = strstr(blame_buf, "app-srv");
    const char *p_fast = strstr(blame_buf, "fast-root");
    check(p_slow != nullptr && p_app != nullptr && p_fast != nullptr &&
          p_slow < p_app && p_app < p_fast,
          "Blame report ranks slowest unit first (slow-net > app-srv > fast-root)");
    check(strstr(blame_buf, "wall_ms=420") != nullptr && strstr(blame_buf, "seq_ms=460") != nullptr,
          "Blame summary computes wall_ms=420 vs seq_ms=460");

    char tree_buf[4096];
    int tree_cycles = 0;
    sup.format_tree_report(tree_buf, sizeof(tree_buf),
                           echelon::CTL_UI_TTY | echelon::CTL_UI_UTF8, &tree_cycles);
    check(tree_cycles == 2, "Tree report reports 2 cyclic units");
    check(strstr(tree_buf, "Wave 0") != nullptr && strstr(tree_buf, "Wave 1") != nullptr,
          "Tree report groups services into Wave 0 and Wave 1");
    check(strstr(tree_buf, "ELOOP") != nullptr && strstr(tree_buf, "[ ! ]") != nullptr,
          "Tree report marks cyclic units with ELOOP and [ ! ] badge");
}

static void test_dual_identity_and_column0_planet_rule() {
    printf("[Test 11] Dual-identity branding & strict column-0 planet discipline\n");
    char line[256];

    /* 1. Omnivault master build (standalone=0): cyan '+' prefix, no planet */
    ech_ui_style_t omni_st = { 1, 1, 0 };
    ech_fmt_title_line(line, sizeof(line), &omni_st, "Omnivault Solarus Stage 0", 0);
    check(strstr(line, ECH_PLANET_UTF8) == nullptr && strstr(line, "+ ") != nullptr,
          "Omnivault master title uses '+' and never emits planet emoji");

    /* 2. Standalone Echelon UTF-8 TTY (standalone=1): planet strictly at column 0 */
    ech_ui_style_t stand_utf8 = { 1, 1, 1 };
    ech_fmt_title_line(line, sizeof(line), &stand_utf8, "Echelon Solarus Stage 0", 0);
    check(strncmp(line, ECH_PLANET_UTF8, strlen(ECH_PLANET_UTF8)) == 0,
          "Standalone Echelon UTF-8 title places ringed planet at exact column 0");

    /* 3. Standalone ASCII fallback (use_utf8=0): [OK] prefix, no UTF-8 planet */
    ech_ui_style_t stand_ascii = { 0, 0, 1 };
    ech_fmt_title_line(line, sizeof(line), &stand_ascii, "Echelon Solarus Stage 0", 0);
    check(strncmp(line, "[OK] ", 5) == 0 && strstr(line, ECH_PLANET_UTF8) == nullptr,
          "ASCII fallback emits [OK] without UTF-8 planet");

    /* 4. Alert mode: [ ! ] prefix, never planet */
    ech_fmt_title_line(line, sizeof(line), &stand_utf8, "Degraded boot", 1);
    check(strstr(line, "[ ! ]") != nullptr && strstr(line, ECH_PLANET_UTF8) == nullptr,
          "Alert title uses [ ! ] and never emits planet emoji");

    /* 5. echctl list TTY vs piped TSV: planet ONLY at column 0 of title/footer, NEVER on service rows */
    echelon::TitanSupervisor sup;
    int a = sup.add_or_get_slot("svc-alpha");
    int b = sup.add_or_get_slot("svc-beta");
    (void)utility_sm_force_state(&sup.slot_at(a)->sm, (int)ECHELON_SVC_READY, echelon::SVC_EV_READY);
    (void)utility_sm_force_state(&sup.slot_at(b)->sm, (int)ECHELON_SVC_READY, echelon::SVC_EV_READY);

    char list_tty[4096];
    int degraded = -1;
    sup.format_list_report(list_tty, sizeof(list_tty),
                           echelon::CTL_UI_TTY | echelon::CTL_UI_UTF8 | echelon::CTL_UI_COLOR,
                           -1, &degraded);
    check(degraded == 0, "Healthy list report reports 0 degraded services");

    bool row_has_planet = false;
    int col0_planets = 0;
    const char *p = list_tty;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? static_cast<size_t>(nl - p) : strlen(p);
        if (len > 0) {
            bool starts_planet = (len >= strlen(ECH_PLANET_UTF8) &&
                                  memcmp(p, ECH_PLANET_UTF8, strlen(ECH_PLANET_UTF8)) == 0);
            if (starts_planet) {
                col0_planets++;
            }
            /* Check if any service row contains planet anywhere */
            if (len >= 4 && p[0] == ' ' && p[1] == ' ') {
                for (size_t k = 0; k + strlen(ECH_PLANET_UTF8) <= len; ++k) {
                    if (memcmp(p + k, ECH_PLANET_UTF8, strlen(ECH_PLANET_UTF8)) == 0) {
                        row_has_planet = true;
                    }
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    check(col0_planets == 2 && !row_has_planet,
          "TTY list has planet strictly at col 0 of header & footer, zero on service rows");

    /* 6. Piped / non-TTY mode: strict TSV, zero ANSI escapes, zero planet */
    char list_tsv[4096];
    sup.format_list_report(list_tsv, sizeof(list_tsv), 0u, -1, &degraded);
    check(strchr(list_tsv, '\033') == nullptr && strstr(list_tsv, ECH_PLANET_UTF8) == nullptr,
          "Piped echctl list emits pure TSV with zero ANSI escapes and zero planet");
}

int main() {
    printf("=== Echelon Titan Sovereign Unit Test Suite ===\n");
    test_dag_topo_and_wave_fanout();
    test_dag_cycle_detection();
    test_layer0_config_overlay_and_prep_pool();
    test_layer0_fsm_transitions();
    test_ab_ping_pong_shm_torn_write();
    test_post_pidfd_ownership_guard();
    test_watchdog_cgroup_parsing_and_fd_autoassign();
    test_shm_v2_telemetry_roundtrip();
    test_watchdog_pet_and_stall_self_heal();
    test_blame_and_tree_reports();
    test_dual_identity_and_column0_planet_rule();
    printf("=== Results: %d passed, %d failed ===\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
