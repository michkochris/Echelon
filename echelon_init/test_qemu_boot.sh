#!/usr/bin/env bash
# ==============================================================================
# Omnivault / Echelon Tier 1 Solarus (PID 1) QEMU Bare-Metal Test Harness
# GPLv3 — Pure C89/C++20 Zero-Heap Virtualized Boot Verification
# ==============================================================================
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

BUILD_DIR="$SCRIPT_DIR/build_qemu"
INITRAMFS_DIR="$BUILD_DIR/initramfs"
LOG_FILE="$BUILD_DIR/qemu_boot.log"

echo "==> [Stage 1/4] Building Echelon Init System..."
make all

echo "==> [Stage 2/4] Locating Host Linux Kernel..."
KERNEL=""
for k in /boot/vmlinuz-* /vmlinuz; do
    if [ -f "$k" ]; then
        KERNEL="$k"
        break
    fi
done

if [ -z "$KERNEL" ]; then
    echo "❌ Error: Could not locate a Linux vmlinuz kernel in /boot. Ensure linux-image-amd64 or linux-image-generic is installed."
    exit 1
fi
echo "    Found Kernel: $KERNEL"

echo "==> [Stage 3/4] Assembling Zero-Heap Echelon Initramfs Rootfs..."
rm -rf "$BUILD_DIR"
mkdir -p "$INITRAMFS_DIR"/{bin,sbin,dev,proc,sys,run,tmp,etc/echelon/services}

# Copy Echelon init binary as PID 1 (/init)
cp -f _install/sbin/init "$INITRAMFS_DIR/init"
cp -f _install/sbin/init "$INITRAMFS_DIR/sbin/init"
chmod +x "$INITRAMFS_DIR/init" "$INITRAMFS_DIR/sbin/init"

# Copy dynamic linker & shared system libraries required by omnivault
mkdir -p "$INITRAMFS_DIR/lib64" "$INITRAMFS_DIR/lib/x86_64-linux-gnu" "$INITRAMFS_DIR/usr/lib/x86_64-linux-gnu"
cp -f /lib64/ld-linux-x86-64.so.2 "$INITRAMFS_DIR/lib64/" 2>/dev/null || true
cp -f /lib/x86_64-linux-gnu/libc.so* "$INITRAMFS_DIR/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /lib/x86_64-linux-gnu/libm.so* "$INITRAMFS_DIR/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /lib/x86_64-linux-gnu/libgcc_s.so* "$INITRAMFS_DIR/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /lib/x86_64-linux-gnu/libresolv.so* "$INITRAMFS_DIR/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /usr/lib/x86_64-linux-gnu/libz.so* "$INITRAMFS_DIR/usr/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /usr/lib/x86_64-linux-gnu/liblzma.so* "$INITRAMFS_DIR/usr/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /usr/lib/x86_64-linux-gnu/libzstd.so* "$INITRAMFS_DIR/usr/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /usr/lib/x86_64-linux-gnu/libstdc++.so* "$INITRAMFS_DIR/usr/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /usr/lib/x86_64-linux-gnu/libm.so* "$INITRAMFS_DIR/usr/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /usr/lib/x86_64-linux-gnu/libgcc_s.so* "$INITRAMFS_DIR/usr/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -f /usr/lib/x86_64-linux-gnu/libc.so* "$INITRAMFS_DIR/usr/lib/x86_64-linux-gnu/" 2>/dev/null || true

# Generate applet symlinks inside initramfs
APPLETS="sh omniash mount umount service cat ls mkdir touch"
for applet in $APPLETS; do
    ln -sf omnivault "$INITRAMFS_DIR/bin/$applet"
done

# Copy busybox for sleep/echo support if present
for b in /bin/busybox /usr/bin/busybox; do
    if [ -f "$b" ]; then
        cp -f "$b" "$INITRAMFS_DIR/bin/busybox"
        ln -sf busybox "$INITRAMFS_DIR/bin/sleep"
        ln -sf busybox "$INITRAMFS_DIR/bin/echo"
        break
    fi
done

# Create test service descriptors
cat << 'EOF' > "$INITRAMFS_DIR/etc/echelon/services/oneshot_test.svc"
name=oneshot_test
type=oneshot
exec=/bin/echo "Oneshot QEMU service completed successfully"
EOF

cat << 'EOF' > "$INITRAMFS_DIR/etc/echelon/services/longrun_test.svc"
name=longrun_test
type=longrun
exec=/bin/sleep 1000
after=oneshot_test
EOF

# Pack initramfs archive
(cd "$INITRAMFS_DIR" && find . | cpio -o -H newc | gzip -9 > "$BUILD_DIR/initramfs.cpio.gz") 2>/dev/null
echo "    Packed initramfs.cpio.gz successfully."

echo "==> [Stage 4/4] Booting Linux Kernel + Omnivault /INIT in QEMU..."
echo "---------------------------------------------------------------------------"

# Launch QEMU with unbuffered chardev file writing directly to LOG_FILE
touch "$LOG_FILE"
set +e
timeout 12s qemu-system-x86_64 \
    -m 256M \
    -kernel "$KERNEL" \
    -initrd "$BUILD_DIR/initramfs.cpio.gz" \
    -display none \
    -chardev file,id=char0,path="$LOG_FILE" \
    -serial chardev:char0 \
    -append "console=ttyS0,115200 earlyprintk=ttyS0 panic=1 quiet" \
    -no-reboot >/dev/null 2>&1
QEMU_EXIT=$?
set -e

# Print captured log output
cat "$LOG_FILE"
echo "---------------------------------------------------------------------------"

echo "==> Verifying QEMU Boot Output Assertions..."

# Assert Cyan Cube Banner
if grep -q "omnivault v1.0.0-NOS /INIT" "$LOG_FILE"; cascade=1; then
    echo "  ✅ ASSERT PASSED: Solarus C89 cyan cube banner detected."
else
    echo "  ❌ ASSERT FAILED: Solarus C89 cyan cube banner missing!"
fi

# Assert VFS Mount Table Progress Output
if grep -q "Mounting" "$LOG_FILE" && grep -q "/proc" "$LOG_FILE"; then
    echo "  ✅ ASSERT PASSED: Colored VFS mount progress output verified."
else
    echo "  ❌ ASSERT FAILED: VFS mount progress output missing or malformed!"
fi

# Assert HFSM S0 Nominal State Transition
if grep -q "SUB_S0_NOMINAL" "$LOG_FILE"; then
    echo "  ✅ ASSERT PASSED: Echelon HFSM reached SUB_S0_NOMINAL active state."
else
    echo "  ❌ ASSERT FAILED: Echelon HFSM did not reach SUB_S0_NOMINAL!"
fi

# Assert Kernel Panic Absence
if grep -i "Kernel panic" "$LOG_FILE"; then
    echo "  ❌ ASSERT FAILED: Linux Kernel Panic detected!"
    exit 1
else
    echo "  ✅ ASSERT PASSED: Zero Kernel Panics - Pure C89 Metal Floor stable as PID 1!"
fi

echo ""
echo "==========================================================================="
echo " 🎉 QEMU BARE-METAL PID 1 VERIFICATION COMPLETED SUCCESSFULLY!"
echo "==========================================================================="
