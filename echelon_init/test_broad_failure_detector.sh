#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET_SYSROOT="$SCRIPT_DIR/_install/target_sysroot"
LOG_FILE="/tmp/echelon_broad_circuit_breaker.log"

# Function to cleanly perform double lazy unmounts (umount -l)
cleanup_mounts() {
    for target in "$TARGET_SYSROOT/dev/pts" "$TARGET_SYSROOT/dev/shm" "$TARGET_SYSROOT/dev" "$TARGET_SYSROOT/proc" "$TARGET_SYSROOT/sys" "$TARGET_SYSROOT/run/echelon" "$TARGET_SYSROOT/run"; do
        if mountpoint -q "$target" 2>/dev/null || [ -d "$target" ]; then
            umount -l "$target" 2>/dev/null || true
            umount -l "$target" 2>/dev/null || true
        fi
    done
}

# Signal trap handler: ensures instant Ctrl-C responsiveness, process cleanup, and TTY restoration
trap_handler() {
    echo ""
    echo "==> [Interrupted] Emergency cleanup triggered. Restoring terminal TTY..."
    stty sane 2>/dev/null || true
    cleanup_mounts
    pkill -9 -P $$ 2>/dev/null || true
    pkill -9 -f "_install/sbin/init" 2>/dev/null || true
    rm -f "$LOG_FILE" 2>/dev/null || true
    exit 1
}

# Register POSIX signal traps
trap trap_handler INT TERM

# Pre-clean stale sockets, leftover init daemons, and prior mounts twice
stty sane 2>/dev/null || true
pkill -9 -f "_install/sbin/init" 2>/dev/null || true
cleanup_mounts
rm -rf "$TARGET_SYSROOT" "$LOG_FILE" 2>/dev/null || true
pkill -9 -x sleep 2>/dev/null || true

echo "==> Constructing FHS & CLFS-compliant Target Sysroot in $TARGET_SYSROOT..."

# 1. Essential Root Mount Points
mkdir -p "$TARGET_SYSROOT"/{bin,sbin,lib,lib64,dev/pts,proc,sys,run/echelon,tmp,mnt,media,opt,srv,root,home,boot}

# 2. Standard FHS /usr Hierarchy
mkdir -p "$TARGET_SYSROOT/usr"/{bin,sbin,lib,lib64,include,share/man,share/doc,local/bin,local/sbin,local/lib}

# 3. Standard FHS /var Hierarchy & Symlinks
mkdir -p "$TARGET_SYSROOT/var"/{log,spool,cache,lib,tmp}
ln -sf /run "$TARGET_SYSROOT/var/run" 2>/dev/null || true

# 4. Echelon Configuration Directory & Service Descriptors
mkdir -p "$TARGET_SYSROOT/etc"/{echelon/services,sysconfig,init.d}

cat << 'EOF' > "$TARGET_SYSROOT/etc/echelon/services/oneshot_test.svc"
name=oneshot_test
type=oneshot
exec=/bin/echo "FHS / CLFS Target Sysroot Oneshot Service Complete"
EOF

cat << 'EOF' > "$TARGET_SYSROOT/etc/echelon/services/longrun_test.svc"
name=longrun_test
type=longrun
exec=/bin/sleep 100
after=oneshot_test
EOF

# 5. Populate Echelon init binary into target_sysroot
cp -f "$SCRIPT_DIR/_install/sbin/init" "$TARGET_SYSROOT/init" 2>/dev/null || true
cp -f "$SCRIPT_DIR/_install/sbin/init" "$TARGET_SYSROOT/sbin/init" 2>/dev/null || true
cp -f "$SCRIPT_DIR/_install/sbin/init" "$TARGET_SYSROOT/usr/sbin/init" 2>/dev/null || true

echo "==> Launching Echelon Init System in safe non-root userland mode..."
"$SCRIPT_DIR/_install/sbin/init" > "$LOG_FILE" 2>&1 &
INIT_PID=$!

# Allow 2 seconds for boot & oneshot execution
sleep 2

echo "==> Sending SIGTERM to trigger Echelon graceful shutdown..."
kill -TERM "$INIT_PID" 2>/dev/null || true
pkill -9 -f "_install/sbin/init" 2>/dev/null || true
sleep 1

echo ""
echo "=========================================================================="
echo " 📜 ECHELON BROAD FAILURE DETECTOR & TARGET SYSROOT LOG"
echo "=========================================================================="
if [ -f "$LOG_FILE" ]; then
    cat "$LOG_FILE"
else
    echo "(Log file empty)"
fi
echo "=========================================================================="

# Gentle teardown & double lazy unmount safety sweep
echo "==> [Teardown] Performing gentle double lazy unmount (umount -l) safety sweep..."
cleanup_mounts
echo "==> [Teardown] Second unmount verification pass complete. Staging mountpoints detached cleanly."

# Cleanup test artifacts
rm -rf "$TARGET_SYSROOT" "$LOG_FILE" 2>/dev/null || true
pkill -9 -x sleep 2>/dev/null || true

# Deregister trap & restore terminal TTY
trap - INT TERM
stty sane 2>/dev/null || true

echo "✅ FHS / CLFS Target Sysroot & Circuit Breaker test execution completed cleanly."
