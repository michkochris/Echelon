#!/usr/bin/env bash
set -e

echo "==> [Omnivault / Echelon] Installing QEMU & Linux Kernel Test Toolchain..."
sudo apt-get update
sudo apt-get install -y \
    qemu-system-x86 \
    qemu-utils \
    cpio \
    busybox \
    linux-image-amd64 || sudo apt-get install -y linux-image-generic

echo "✅ QEMU system emulator and kernel image installed successfully!"
