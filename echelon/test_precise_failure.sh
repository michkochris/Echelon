#!/usr/bin/env bash
# ==============================================================================
# Echelon /INIT — Precise Failure (PF-01 .. PF-08) Fault-Injection Test Suite
# ==============================================================================
# Stages a fresh isolated target_sysroot/ per fault case (full FHS layout,
# injected _install/sbin/echelon binary, zero host mount leakage) and asserts
# exact deterministic failure markers, recovery actions, and exit codes.
#
# Execution Modes:
#   --mode=auto    : Uses QEMU cpio initramfs if qemu-system-x86_64 + kernel +
#                    cpio are available; otherwise isolated Linux PID 1 + Mount
#                    Namespace (unshare --user --map-root-user --mount --pid --fork).
#   --mode=qemu    : Forces QEMU initramfs boot (-nographic -no-reboot).
#   --mode=unshare : Forces isolated Linux PID 1 + Mount Namespace chroot.
#
# Output:
#   Writes plain-text line-by-line report to precise_failure_results.txt.
# ==============================================================================
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="auto"
RESULTS_FILE="$SCRIPT_DIR/precise_failure_results.txt"
CASE_TIMEOUT_SEC=15

for arg in "$@"; do
    case "$arg" in
        --mode=*)    MODE="${arg#--mode=}" ;;
        --results=*) RESULTS_FILE="${arg#--results=}" ;;
        --timeout=*) CASE_TIMEOUT_SEC="${arg#--timeout=}" ;;
        --help|-h)
            echo "Usage: $0 [--mode=auto|qemu|unshare] [--results=FILE] [--timeout=SEC]"
            exit 0
            ;;
    esac
done

ECHELON_BIN="$SCRIPT_DIR/_install/sbin/echelon"
if [ ! -x "$ECHELON_BIN" ] && [ -x "$SCRIPT_DIR/echelon" ]; then
    ECHELON_BIN="$SCRIPT_DIR/echelon"
fi
if [ ! -x "$ECHELON_BIN" ]; then
    echo "==> Building standalone Echelon binary (-DECHELON_STANDALONE)..."
    make -C "$SCRIPT_DIR" echelon-standalone || exit 1
fi

# Detect QEMU + Kernel + cpio availability
KERNEL_IMG=""
for k in /boot/vmlinuz-* /vmlinuz; do
    if [ -f "$k" ]; then
        KERNEL_IMG="$k"
        break
    fi
done

HAS_QEMU=0
if command -v qemu-system-x86_64 >/dev/null 2>&1 && \
   command -v cpio >/dev/null 2>&1 && \
   [ -n "$KERNEL_IMG" ]; then
    HAS_QEMU=1
fi

HAS_UNSHARE=0
if command -v unshare >/dev/null 2>&1 && \
   unshare --user --map-root-user --mount --propagation private --net --pid --fork true >/dev/null 2>&1; then
    HAS_UNSHARE=1
fi

if [ "$MODE" = "auto" ]; then
    if [ "$HAS_QEMU" -eq 1 ]; then
        EFFECTIVE_MODE="qemu"
    elif [ "$HAS_UNSHARE" -eq 1 ]; then
        EFFECTIVE_MODE="unshare"
    else
        echo "ERROR: Neither QEMU (+kernel/cpio) nor Linux user/mount/pid unshare is available."
        exit 1
    fi
else
    EFFECTIVE_MODE="$MODE"
fi

if [ "$EFFECTIVE_MODE" = "qemu" ] && [ "$HAS_QEMU" -ne 1 ]; then
    echo "ERROR: --mode=qemu requested, but qemu-system-x86_64, cpio, or /boot/vmlinuz* is missing."
    exit 1
fi

PASS_COUNT=0
FAIL_COUNT=0
ACTIVE_TMP_DIRS=()

cleanup_all() {
    local d
    for d in "${ACTIVE_TMP_DIRS[@]:-}"; do
        if [ -n "$d" ] && [ -d "$d" ]; then
            rm -rf "$d" 2>/dev/null || true
        fi
    done
}
trap cleanup_all EXIT

# Stage a clean, self-contained FHS target_sysroot/ with _install/sbin/echelon
stage_target_sysroot() {
    local pf_id="$1"
    local base_dir="/tmp/echelon_pf_${pf_id}_$$"
    local root="$base_dir/target_sysroot"

    rm -rf "$base_dir"
    ACTIVE_TMP_DIRS+=("$base_dir")

    mkdir -p \
        "$root/bin" \
        "$root/sbin" \
        "$root/dev" \
        "$root/proc" \
        "$root/sys" \
        "$root/sys/fs/cgroup" \
        "$root/run" \
        "$root/run/echelon/services" \
        "$root/tmp" \
        "$root/etc/echelon/services" \
        "$root/lib64"

    cp -f "$ECHELON_BIN" "$root/sbin/echelon"
    chmod 755 "$root/sbin/echelon"
    ln -sf /sbin/echelon "$root/init"
    ln -sf echelon "$root/sbin/init"
    ln -sf echelon "$root/sbin/echelond"
    ln -sf echelon "$root/sbin/echctl"
    ln -sf echelon "$root/sbin/service"

    # Stage minimal POSIX helper binaries needed by fault-injection test services
    local b
    for b in /bin/sh /bin/sleep /bin/echo; do
        if [ -x "$b" ]; then
            cp -fL "$b" "$root/bin/$(basename "$b")"
            chmod 755 "$root/bin/$(basename "$b")"
        fi
    done

    # Automatically copy dynamic linker & shared libs if not STATIC=1 musl
    local target lib
    for target in "$root/sbin/echelon" "$root/bin/sh" "$root/bin/sleep" "$root/bin/echo"; do
        [ -x "$target" ] || continue
        for lib in $(ldd "$target" 2>/dev/null | awk '/=> \//{print $3} /^[[:space:]]*\//{print $1}'); do
            if [ -f "$lib" ]; then
                mkdir -p "$root$(dirname "$lib")"
                cp -fL "$lib" "$root$lib" 2>/dev/null || true
            fi
        done
    done

    echo "$base_dir"
}

# Run staged target_sysroot in isolated PID 1 + Mount Namespace (unshare) or QEMU
# Args: <base_dir> <run_mount_opts> <probe_script_path>
# Sets: CASE_BOOT_LOG, CASE_PROBE_LOG, CASE_EXIT
run_isolated_sysroot() {
    local base_dir="$1"
    local run_mount_opts="$2"
    local probe_script="$3"
    local root="$base_dir/target_sysroot"

    CASE_BOOT_LOG="$base_dir/boot.log"
    CASE_PROBE_LOG="$base_dir/probe.log"
    : > "$CASE_BOOT_LOG"
    : > "$CASE_PROBE_LOG"

    if [ "$EFFECTIVE_MODE" = "qemu" ]; then
        cp -f "$probe_script" "$root/sbin/pf_probe.sh"
        chmod 755 "$root/sbin/pf_probe.sh"
        (cd "$root" && find . | cpio -H newc -o 2>/dev/null | gzip -9 > "$base_dir/initramfs.cpio.gz")
        timeout --signal=KILL "${CASE_TIMEOUT_SEC}s" qemu-system-x86_64 \
            -m 256M \
            -kernel "$KERNEL_IMG" \
            -initrd "$base_dir/initramfs.cpio.gz" \
            -nographic \
            -no-reboot \
            -append "console=ttyS0 panic=1 quiet" \
            > "$CASE_BOOT_LOG" 2>&1
        CASE_EXIT=$?
        return
    fi

    local host_mnt_ns host_mounts_before host_mounts_after leaked_mounts
    host_mnt_ns="$(readlink /proc/self/ns/mnt 2>/dev/null || echo 'host')"
    host_mounts_before="$(wc -l < /proc/self/mountinfo 2>/dev/null || echo 0)"

    # Isolated Linux PID 1 + Private Mount + Isolated Network Namespace
    # Prevents host/WSL2 mount propagation, multiple mounts, and any network interference.
    timeout --signal=KILL "${CASE_TIMEOUT_SEC}s" \
        unshare --user --map-root-user --mount --propagation private --net --pid --fork bash -c '
            set -u
            ROOT="$1"
            RUN_OPTS="$2"
            PROBE="$3"
            BOOT_LOG="$4"
            PROBE_LOG="$5"
            HOST_MNT_NS="$6"

            # Hard invariant: refuse to mount anything if still in host mount namespace
            NS_MNT="$(readlink /proc/self/ns/mnt 2>/dev/null || echo "")"
            if [ -z "$NS_MNT" ] || [ "$NS_MNT" = "$HOST_MNT_NS" ]; then
                echo "FATAL: mount namespace isolation check failed" > "$BOOT_LOG"
                exit 90
            fi

            # Break all shared mount peer-groups (critical on WSL2 & systemd hosts)
            mount --make-rprivate / || exit 90

            # Isolate target_sysroot itself as a private mountpoint so chroot remounts never escape
            mount --bind "$ROOT" "$ROOT" || exit 90
            mount --make-private "$ROOT" || exit 90

            # Single-mount helper: prevents accidental duplicate/stacked mounts
            mount_once() {
                local target="$1"
                shift
                if awk -v t="$target" '\''$5 == t { found=1 } END { exit !found }'\'' /proc/self/mountinfo 2>/dev/null; then
                    return 0
                fi
                mount "$@" "$target"
            }

            mount_once "$ROOT/proc" -t proc proc || exit 91
            # Private /sys bind inside already-rprivate mount+net namespace (zero propagation to host/WSL2)
            if mount_once "$ROOT/sys" --rbind /sys 2>/dev/null; then
                mount --make-rprivate "$ROOT/sys" 2>/dev/null || true
            fi

            mount_once "$ROOT/dev" -t tmpfs -o mode=0755 tmpfs || exit 92
            touch "$ROOT/dev/null" "$ROOT/dev/zero" "$ROOT/dev/urandom" "$ROOT/dev/console"
            mount_once "$ROOT/dev/null" --bind /dev/null
            mount_once "$ROOT/dev/zero" --bind /dev/zero
            mount_once "$ROOT/dev/urandom" --bind /dev/urandom

            if [ -n "$RUN_OPTS" ]; then
                mount_once "$ROOT/run" -t tmpfs -o "$RUN_OPTS" tmpfs || exit 93
            else
                mount_once "$ROOT/run" -t tmpfs -o mode=0755 tmpfs || exit 93
            fi
            mount_once "$ROOT/tmp" -t tmpfs -o mode=1777 tmpfs || exit 94

            # Spawn sidecar probe inside the same isolated mount + net + PID namespace
            (
                bash "$PROBE" "$ROOT" > "$PROBE_LOG" 2>&1
                # Cleanly terminate PID 1 Solarus after assertions complete
                kill -TERM 1 2>/dev/null || true
            ) &

            exec chroot "$ROOT" /sbin/echelon > "$BOOT_LOG" 2>&1
        ' _ "$root" "$run_mount_opts" "$probe_script" "$CASE_BOOT_LOG" "$CASE_PROBE_LOG" "$host_mnt_ns"
    CASE_EXIT=$?

    # Post-case host mount leakage verification (zero tolerance)
    host_mounts_after="$(wc -l < /proc/self/mountinfo 2>/dev/null || echo 0)"
    leaked_mounts="$(grep -c "echelon_pf_" /proc/self/mountinfo 2>/dev/null || true)"
    if [ "${leaked_mounts:-0}" -gt 0 ] || [ "$host_mounts_after" -ne "$host_mounts_before" ]; then
        echo "FATAL: Host mount leakage detected (before=$host_mounts_before, after=$host_mounts_after, leaked=$leaked_mounts)" >&2
        exit 99
    fi
}

record_result() {
    local pf_id="$1"
    local status="$2"
    local title="$3"
    local diag="$4"

    if [ "$status" = "PASS" ]; then
        PASS_COUNT=$((PASS_COUNT + 1))
    else
        FAIL_COUNT=$((FAIL_COUNT + 1))
    fi

    local line="[$status] $pf_id | $title | $diag"
    echo "$line" | tee -a "$RESULTS_FILE"
}

# Helper snippet sourced by probes: wait for Titan control socket up to 5s
write_wait_helper() {
    local dst="$1"
    cat << 'EOF' > "$dst"
wait_for_titan() {
    local root="$1"
    local i=0
    while [ $i -lt 50 ]; do
        if [ -S "$root/run/echelon/titan.sock" ] && [ -f "$root/run/echelon/state.shm" ]; then
            return 0
        fi
        sleep 0.1
        i=$((i + 1))
    done
    return 1
}
EOF
}

# Initialize plain-text verification report
cat << EOF > "$RESULTS_FILE"
================================================================================
ECHELON /INIT — PRECISE FAILURE FAULT-INJECTION VERIFICATION REPORT
Timestamp : $(date -u '+%Y-%m-%d %H:%M:%S UTC')
Mode      : $EFFECTIVE_MODE (timeout=${CASE_TIMEOUT_SEC}s per case)
Binary    : $ECHELON_BIN
================================================================================
EOF

echo "==> Running Echelon Precise Failure Suite (PF-01 .. PF-08) in [$EFFECTIVE_MODE] mode..."

# ==============================================================================
# PF-01: Empty /etc/echelon/services (bare FHS sysroot, zero .svc units)
# ==============================================================================
run_pf_01() {
    local base_dir root probe
    base_dir="$(stage_target_sysroot PF01)"
    root="$base_dir/target_sysroot"
    probe="$base_dir/probe.sh"
    write_wait_helper "$base_dir/wait.sh"

    cat << EOF > "$probe"
source "$base_dir/wait.sh"
wait_for_titan "\$1" || { echo "PROBE_ERR: titan.sock missing"; exit 1; }
LIST_OUT=\$(chroot "\$1" /sbin/echctl list 2>&1)
echo "LIST_BEGIN"
echo "\$LIST_OUT"
echo "LIST_END"
EOF

    run_isolated_sysroot "$base_dir" "" "$probe"

    if [ "$CASE_EXIT" -eq 137 ] || [ "$CASE_EXIT" -eq 124 ]; then
        record_result "PF-01" "FAIL" "Empty /etc/echelon/services" "FAIL: TIMEOUT (${CASE_TIMEOUT_SEC}s)"
        return
    fi

    local svc_rows
    svc_rows=$(awk '/^LIST_BEGIN/{f=1;next}/^LIST_END/{f=0}f' "$CASE_PROBE_LOG" | grep -v '^UNIT' | grep -c '[^[:space:]]' || true)
    if grep -q "SUB_S0_NOMINAL" "$CASE_BOOT_LOG" && \
       grep -q "^UNIT" "$CASE_PROBE_LOG" && \
       [ "$svc_rows" -eq 0 ]; then
        record_result "PF-01" "PASS" "Empty /etc/echelon/services" \
            "Solarus reached SUB_S0_NOMINAL; Titan served 0 units cleanly without panic"
    else
        record_result "PF-01" "FAIL" "Empty /etc/echelon/services" \
            "Expected SUB_S0_NOMINAL + 0 units (rows=$svc_rows, exit=$CASE_EXIT)"
    fi
}

# ==============================================================================
# PF-02: Read-only /run mount (blocks state.shm / titan.sock)
# ==============================================================================
run_pf_02() {
    local base_dir root probe
    base_dir="$(stage_target_sysroot PF02)"
    root="$base_dir/target_sysroot"
    probe="$base_dir/probe.sh"
    write_wait_helper "$base_dir/wait.sh"

    cat << EOF > "$probe"
source "$base_dir/wait.sh"
wait_for_titan "\$1" && echo "TITAN_SOCKET_OK" || echo "TITAN_SOCKET_MISSING"
chroot "\$1" /sbin/echctl list 2>&1 || true
EOF

    # Inject intentional fault: mount /run strictly read-only (ro) before PID 1 starts
    run_isolated_sysroot "$base_dir" "ro,mode=0755" "$probe"

    if [ "$CASE_EXIT" -eq 137 ] || [ "$CASE_EXIT" -eq 124 ]; then
        record_result "PF-02" "FAIL" "Read-only /run mount (EROFS)" "FAIL: TIMEOUT (${CASE_TIMEOUT_SEC}s)"
        return
    fi

    local diag
    diag=$(grep -m1 "EROFS" "$CASE_BOOT_LOG" || true)
    if grep -q "\[ ! \].*EROFS" "$CASE_BOOT_LOG" && \
       grep -q "Fallback /run tmpfs" "$CASE_BOOT_LOG" && \
       grep -q "TITAN_SOCKET_OK" "$CASE_PROBE_LOG" && \
       grep -q "SUB_S0_NOMINAL" "$CASE_BOOT_LOG"; then
        record_result "PF-02" "PASS" "Read-only /run mount (EROFS)" \
            "Detected EROFS & mounted fallback writable tmpfs ($diag)"
    else
        record_result "PF-02" "FAIL" "Read-only /run mount (EROFS)" \
            "Missing EROFS recovery or Titan socket (exit=$CASE_EXIT)"
    fi
}

# ==============================================================================
# PF-03: Corrupt / non-ELF service binary alongside healthy unit
# ==============================================================================
run_pf_03() {
    local base_dir root probe
    base_dir="$(stage_target_sysroot PF03)"
    root="$base_dir/target_sysroot"
    probe="$base_dir/probe.sh"
    write_wait_helper "$base_dir/wait.sh"

    # Inject corrupt non-ELF garbage binary
    printf 'NOT_AN_ELF_CORRUPT_BINARY_PF03_DEADBEEF_0123456789ABCDEF\n' > "$root/sbin/bad_svc"
    chmod 755 "$root/sbin/bad_svc"

    cat << 'EOF' > "$root/etc/echelon/services/bad_svc.svc"
name=bad_svc
type=longrun
exec=/sbin/bad_svc
EOF

    cat << 'EOF' > "$root/etc/echelon/services/good_svc.svc"
name=good_svc
type=longrun
exec=/bin/sleep 60
EOF

    cat << EOF > "$probe"
source "$base_dir/wait.sh"
wait_for_titan "\$1" || { echo "PROBE_ERR: titan.sock missing"; exit 1; }
sleep 0.5
chroot "\$1" /sbin/echctl list 2>&1
# Inspect state.shm v2 directly via tiny python/od check or TTY check if available
if command -v python3 >/dev/null 2>&1; then
    python3 -c '
import pty, os
pid, fd = pty.fork()
if pid == 0:
    os.execv("/usr/sbin/chroot", ["chroot", "$root", "/sbin/echctl", "list"])
out = b""
while True:
    try:
        chunk = os.read(fd, 4096)
        if not chunk: break
        out += chunk
    except OSError:
        break
os.waitpid(pid, 0)
print("TTY_LIST:" + out.decode("utf-8", "replace"))
' 2>/dev/null || true
fi
EOF

    run_isolated_sysroot "$base_dir" "" "$probe"

    if [ "$CASE_EXIT" -eq 137 ] || [ "$CASE_EXIT" -eq 124 ]; then
        record_result "PF-03" "FAIL" "Corrupt / non-ELF binary (/sbin/bad_svc)" "FAIL: TIMEOUT (${CASE_TIMEOUT_SEC}s)"
        return
    fi

    if grep -qE "^bad_svc[[:space:]]+FAILED" "$CASE_PROBE_LOG" && \
       grep -qE "^good_svc[[:space:]]+READY" "$CASE_PROBE_LOG" && \
       grep -q "BAD_ELF" "$CASE_PROBE_LOG"; then
        record_result "PF-03" "PASS" "Corrupt / non-ELF binary (/sbin/bad_svc)" \
            "Rejected bad_svc (ECHELON_HEALTH_ELF_INVALID / BAD_ELF [ ! ]) while good_svc stayed READY"
    elif grep -qE "^bad_svc[[:space:]]+FAILED" "$CASE_PROBE_LOG" && \
         grep -qE "^good_svc[[:space:]]+READY" "$CASE_PROBE_LOG"; then
        record_result "PF-03" "PASS" "Corrupt / non-ELF binary (/sbin/bad_svc)" \
            "Rejected bad_svc (FAILED, pid=-1) while good_svc stayed READY"
    else
        record_result "PF-03" "FAIL" "Corrupt / non-ELF binary (/sbin/bad_svc)" \
            "Unexpected unit states in probe log (exit=$CASE_EXIT)"
    fi
}

# ==============================================================================
# PF-04: Dependency cycle (svc_a <-> svc_b) alongside acyclic root
# ==============================================================================
run_pf_04() {
    local base_dir root probe
    base_dir="$(stage_target_sysroot PF04)"
    root="$base_dir/target_sysroot"
    probe="$base_dir/probe.sh"
    write_wait_helper "$base_dir/wait.sh"

    cat << 'EOF' > "$root/etc/echelon/services/svc_a.svc"
name=svc_a
type=longrun
exec=/bin/sleep 60
after=svc_b
EOF

    cat << 'EOF' > "$root/etc/echelon/services/svc_b.svc"
name=svc_b
type=longrun
exec=/bin/sleep 60
after=svc_a
EOF

    cat << 'EOF' > "$root/etc/echelon/services/good_root.svc"
name=good_root
type=longrun
exec=/bin/sleep 60
EOF

    cat << EOF > "$probe"
source "$base_dir/wait.sh"
wait_for_titan "\$1" || { echo "PROBE_ERR: titan.sock missing"; exit 1; }
sleep 0.5
echo "=== LIST ==="
chroot "\$1" /sbin/echctl list 2>&1
echo "=== TREE ==="
chroot "\$1" /sbin/echctl tree 2>&1
EOF

    run_isolated_sysroot "$base_dir" "" "$probe"

    if [ "$CASE_EXIT" -eq 137 ] || [ "$CASE_EXIT" -eq 124 ]; then
        record_result "PF-04" "FAIL" "Dependency cycle (svc_a <-> svc_b)" "FAIL: TIMEOUT (${CASE_TIMEOUT_SEC}s)"
        return
    fi

    if grep -qE "^svc_a[[:space:]]+FAILED" "$CASE_PROBE_LOG" && \
       grep -qE "^svc_b[[:space:]]+FAILED" "$CASE_PROBE_LOG" && \
       grep -qE "^good_root[[:space:]]+READY" "$CASE_PROBE_LOG" && \
       grep -q "ELOOP" "$CASE_PROBE_LOG"; then
        record_result "PF-04" "PASS" "Dependency cycle (svc_a <-> svc_b)" \
            "Kahn DAG isolated svc_a/svc_b with ELOOP while good_root booted READY"
    else
        record_result "PF-04" "FAIL" "Dependency cycle (svc_a <-> svc_b)" \
            "Missing ELOOP cycle isolation or good_root READY (exit=$CASE_EXIT)"
    fi
}

# ==============================================================================
# PF-05: Frozen daemon (watchdog_ms=1000, sleeps without petting watchdog_fd)
# ==============================================================================
run_pf_05() {
    local base_dir root probe
    base_dir="$(stage_target_sysroot PF05)"
    root="$base_dir/target_sysroot"
    probe="$base_dir/probe.sh"
    write_wait_helper "$base_dir/wait.sh"

    cat << 'EOF' > "$root/etc/echelon/services/frozen_svc.svc"
name=frozen_svc
type=longrun
exec=/bin/sleep 60
watchdog_ms=1000
restart=always
EOF

    cat << EOF > "$probe"
source "$base_dir/wait.sh"
wait_for_titan "\$1" || { echo "PROBE_ERR: titan.sock missing"; exit 1; }
sleep 0.3
PID1=\$(chroot "\$1" /sbin/echctl list 2>&1 | awk '/^frozen_svc/{print \$3}')
echo "BEFORE_PID=\$PID1"
sleep 2.6
echo "=== AFTER_WATCHDOG ==="
chroot "\$1" /sbin/echctl list 2>&1
EOF

    run_isolated_sysroot "$base_dir" "" "$probe"

    if [ "$CASE_EXIT" -eq 137 ] || [ "$CASE_EXIT" -eq 124 ]; then
        record_result "PF-05" "FAIL" "Frozen daemon (watchdog_ms=1000)" "FAIL: TIMEOUT (${CASE_TIMEOUT_SEC}s)"
        return
    fi

    local wd_line
    wd_line=$(grep -m1 "Watchdog timeout on 'frozen_svc'" "$CASE_BOOT_LOG" || true)
    local after_row
    after_row=$(grep -A3 "AFTER_WATCHDOG" "$CASE_PROBE_LOG" | grep "^frozen_svc" || true)
    if [ -n "$wd_line" ] && echo "$after_row" | grep -qE "restarts=[1-9]"; then
        record_result "PF-05" "PASS" "Frozen daemon (watchdog_ms=1000)" \
            "Watchdog detected stall & self-healed via backoff ($wd_line)"
    else
        record_result "PF-05" "FAIL" "Frozen daemon (watchdog_ms=1000)" \
            "Expected watchdog timeout + restart (wd='$wd_line', row='$after_row')"
    fi
}

# ==============================================================================
# PF-06: Sudden SIGKILL on Titan mid-run while steady_svc is active
# ==============================================================================
run_pf_06() {
    local base_dir root probe
    base_dir="$(stage_target_sysroot PF06)"
    root="$base_dir/target_sysroot"
    probe="$base_dir/probe.sh"
    write_wait_helper "$base_dir/wait.sh"

    cat << 'EOF' > "$root/etc/echelon/services/steady_svc.svc"
name=steady_svc
type=longrun
exec=/bin/sleep 60
EOF

    cat << EOF > "$probe"
source "$base_dir/wait.sh"
wait_for_titan "\$1" || { echo "PROBE_ERR: titan.sock missing"; exit 1; }
sleep 0.5
SVC_PID=\$(chroot "\$1" /sbin/echctl list 2>&1 | awk '/^steady_svc/{sub(/^pid=/,"",\$3); print \$3}')
echo "ORIG_SVC_PID=\$SVC_PID"

# Locate Titan (child of PID 1 inside isolated namespace /proc, distinct from steady_svc)
TITAN_PID=""
for p in "\$1"/proc/[0-9]*; do
    pid="\${p##*/}"
    [ "\$pid" = "1" ] && continue
    [ "\$pid" = "\$SVC_PID" ] && continue
    ppid=\$(awk '/^PPid:/{print \$2}' "\$p/status" 2>/dev/null || true)
    comm=\$(cat "\$p/comm" 2>/dev/null || true)
    if [ "\$ppid" = "1" ] && { [ "\$comm" = "echelond" ] || [ "\$comm" = "echelon" ]; }; then
        TITAN_PID="\$pid"
        break
    fi
done
echo "KILLED_TITAN_PID=\$TITAN_PID"
if [ -n "\$TITAN_PID" ]; then
    kill -KILL "\$TITAN_PID" 2>/dev/null || true
fi

# Wait for Solarus PID 1 to detect SIGCHLD, quarantine, and respawn Titan in recover mode
sleep 2.5
kill -0 1 2>/dev/null && echo "PID1_ALIVE=1" || echo "PID1_ALIVE=0"
wait_for_titan "\$1" && echo "TITAN_RECOVERED=1" || echo "TITAN_RECOVERED=0"
AFTER_PID=\$(chroot "\$1" /sbin/echctl list 2>&1 | awk '/^steady_svc/{sub(/^pid=/,"",\$3); print \$3}')
echo "AFTER_SVC_PID=\$AFTER_PID"
chroot "\$1" /sbin/echctl list 2>&1
EOF

    run_isolated_sysroot "$base_dir" "" "$probe"

    if [ "$CASE_EXIT" -eq 137 ] || [ "$CASE_EXIT" -eq 124 ]; then
        record_result "PF-06" "FAIL" "Sudden SIGKILL on Titan mid-run" "FAIL: TIMEOUT (${CASE_TIMEOUT_SEC}s)"
        return
    fi

    local orig_pid after_pid killed_titan
    orig_pid=$(awk -F= '/^ORIG_SVC_PID=/{print $2}' "$CASE_PROBE_LOG" | tail -n1)
    after_pid=$(awk -F= '/^AFTER_SVC_PID=/{print $2}' "$CASE_PROBE_LOG" | tail -n1)
    killed_titan=$(awk -F= '/^KILLED_TITAN_PID=/{print $2}' "$CASE_PROBE_LOG" | tail -n1)

    if [ -n "$killed_titan" ] && [ -n "$orig_pid" ] && [ "$orig_pid" = "$after_pid" ] && \
       grep -q "PID1_ALIVE=1" "$CASE_PROBE_LOG" && \
       grep -q "TITAN_RECOVERED=1" "$CASE_PROBE_LOG" && \
       grep -q "re-attached 1 live daemon" "$CASE_BOOT_LOG"; then
        record_result "PF-06" "PASS" "Sudden SIGKILL on Titan mid-run" \
            "Solarus PID 1 survived SIGKILL(pid=$killed_titan), respawned Titan & re-attached steady_svc pid=$after_pid"
    else
        record_result "PF-06" "FAIL" "Sudden SIGKILL on Titan mid-run" \
            "Recovery mismatch (killed=$killed_titan, orig_svc=$orig_pid, after_svc=$after_pid)"
    fi
}

# ==============================================================================
# PF-07: Torn A/B state.shm write (corrupt active slot bytes on disk)
# ==============================================================================
run_pf_07() {
    local base_dir root probe
    base_dir="$(stage_target_sysroot PF07)"
    root="$base_dir/target_sysroot"
    probe="$base_dir/probe.sh"
    write_wait_helper "$base_dir/wait.sh"

    cat << 'EOF' > "$root/etc/echelon/services/steady_svc.svc"
name=steady_svc
type=longrun
exec=/bin/sleep 60
EOF

    cat << EOF > "$probe"
source "$base_dir/wait.sh"
wait_for_titan "\$1" || { echo "PROBE_ERR: titan.sock missing"; exit 1; }
sleep 0.5
# Trigger a reload commit so both Slot A and Slot B hold valid consecutive generations
chroot "\$1" /sbin/echctl reload steady_svc >/dev/null 2>&1 || true
sleep 0.3

SHM="\$1/run/echelon/state.shm"
cp -f "\$SHM" "\$1/tmp/torn_state.shm"
TORN="\$1/tmp/torn_state.shm"

# Determine half-size (sizeof(echelon_shm_buffer_t)) and active slot with highest generation
SZ=\$(wc -c < "\$TORN")
HALF=\$((SZ / 2))
GEN0=\$(od -An -tu8 -j 8 -N 8 "\$TORN" | tr -d ' ')
GEN1=\$(od -An -tu8 -j \$((HALF + 8)) -N 8 "\$TORN" | tr -d ' ')
echo "SHM_SIZE=\$SZ GEN0=\$GEN0 GEN1=\$GEN1"

if [ "\$GEN1" -ge "\$GEN0" ]; then
    ACTIVE_OFF=\$HALF
    CLEAN_SLOT=0
else
    ACTIVE_OFF=0
    CLEAN_SLOT=1
fi
echo "CORRUPTING_SLOT_OFFSET=\$ACTIVE_OFF CLEAN_FALLBACK_SLOT=\$CLEAN_SLOT"

# Flip payload bytes inside active slot (simulating mid-write SIGKILL tear)
printf '\xDE\xAD\xBE\xEF\xBA\xAD\xF0\x0D' | dd of="\$TORN" bs=1 seek=\$((ACTIVE_OFF + 64)) conv=notrunc 2>/dev/null

# Verify echctl pulse seamlessly rejects torn active slot via CRC32 and reads clean alternate slot
PULSE_OUT=\$(chroot "\$1" /sbin/echctl pulse 1 --shm /tmp/torn_state.shm 2>&1)
PULSE_RC=\$?
echo "PULSE_RC=\$PULSE_RC"
echo "PULSE_OUT=\$PULSE_OUT"
EOF

    run_isolated_sysroot "$base_dir" "" "$probe"

    if [ "$CASE_EXIT" -eq 137 ] || [ "$CASE_EXIT" -eq 124 ]; then
        record_result "PF-07" "FAIL" "Torn A/B state.shm write (CRC32 fallback)" "FAIL: TIMEOUT (${CASE_TIMEOUT_SEC}s)"
        return
    fi

    local prc pout
    prc=$(awk -F= '/^PULSE_RC=/{print $2}' "$CASE_PROBE_LOG" | tail -n1)
    pout=$(grep "^PULSE_OUT=" "$CASE_PROBE_LOG" | head -n1 | cut -d= -f2-)
    if [ "$prc" = "0" ] && echo "$pout" | grep -q "Pulse nominal"; then
        record_result "PF-07" "PASS" "Torn A/B state.shm write (CRC32 fallback)" \
            "CRC32 rejected torn active slot & read intact alternate slot ($pout)"
    else
        record_result "PF-07" "FAIL" "Torn A/B state.shm write (CRC32 fallback)" \
            "Fallback failed (rc=$prc, out='$pout')"
    fi
}

# ==============================================================================
# PF-08: echctl pulse 5 during PF-05 (soak test catches live watchdog stall)
# ==============================================================================
run_pf_08() {
    local base_dir root probe
    base_dir="$(stage_target_sysroot PF08)"
    root="$base_dir/target_sysroot"
    probe="$base_dir/probe.sh"
    write_wait_helper "$base_dir/wait.sh"

    cat << 'EOF' > "$root/etc/echelon/services/frozen_svc.svc"
name=frozen_svc
type=longrun
exec=/bin/sleep 60
watchdog_ms=1000
restart=always
EOF

    cat << EOF > "$probe"
source "$base_dir/wait.sh"
wait_for_titan "\$1" || { echo "PROBE_ERR: titan.sock missing"; exit 1; }
sleep 0.2
# Run echctl pulse 5 live while frozen_svc hits its 1000ms watchdog stall
PULSE_OUT=\$(chroot "\$1" /sbin/echctl pulse 5 2>&1)
PULSE_RC=\$?
echo "PULSE_RC=\$PULSE_RC"
echo "PULSE_OUT=\$PULSE_OUT"
EOF

    run_isolated_sysroot "$base_dir" "" "$probe"

    if [ "$CASE_EXIT" -eq 137 ] || [ "$CASE_EXIT" -eq 124 ]; then
        record_result "PF-08" "FAIL" "echctl pulse 5 catches live PF-05 stall" "FAIL: TIMEOUT (${CASE_TIMEOUT_SEC}s)"
        return
    fi

    local prc pout
    prc=$(awk -F= '/^PULSE_RC=/{print $2}' "$CASE_PROBE_LOG" | tail -n1)
    pout=$(grep "^PULSE_OUT=" "$CASE_PROBE_LOG" | head -n1 | cut -d= -f2-)
    if [ "$prc" != "0" ] && [ -n "$prc" ] && \
       echo "$pout" | grep -q "\[ ! \]" && \
       echo "$pout" | grep -q "frozen_svc" && \
       ! echo "$pout" | grep -q "🪐"; then
        record_result "PF-08" "PASS" "echctl pulse 5 catches live PF-05 stall" \
            "Exited rc=$prc with [ ! ] fault naming frozen_svc and zero planet emoji ($pout)"
    else
        record_result "PF-08" "FAIL" "echctl pulse 5 catches live PF-05 stall" \
            "Expected non-zero + [ ! ] + frozen_svc + no planet (rc=$prc, out='$pout')"
    fi
}

run_pf_01
run_pf_02
run_pf_03
run_pf_04
run_pf_05
run_pf_06
run_pf_07
run_pf_08

{
    echo "================================================================================"
    echo "SUMMARY: $PASS_COUNT passed, $FAIL_COUNT failed (mode=$EFFECTIVE_MODE)"
    echo "================================================================================"
} | tee -a "$RESULTS_FILE"

echo "Report written to: $RESULTS_FILE"
[ "$FAIL_COUNT" -eq 0 ]
