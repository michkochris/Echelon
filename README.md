# 🪐 Echelon Init System

> **Solarus (ANSI C89 PID 1 Metal Floor) + Titan (C++20 DAG Service Supervisor)**  
> *A high-reliability, zero-heap, zero-dependency Linux initialization system and daemon supervisor.*

---

## 🏛️ Architecture Overview

Echelon decouples Linux system initialization (`/INIT`) from service supervision by dividing responsibilities into two distinct, isolated tiers connected over a zero-heap `AF_UNIX` `SOCK_SEQPACKET` IPC bus (**OMNI-SPEECH**):

```
                       ┌─────────────────────────────────────────┐
                       │               LINUX KERNEL              │
                       └────────────────────┬────────────────────┘
                                            │ PID 1 Boot
                                            ▼
                       ┌─────────────────────────────────────────┐
                       │          SOLARUS (Tier 1 Floor)         │
                       │           omni_solaris.c (C89)          │
                       │  * Zero Heap (malloc-free)              │
                       │  * Zero stdio (raw POSIX read/write)    │
                       │  * signalfd + epoll Event Pump          │
                       │  * VFS Coldplug & Netlink Hotplug       │
                       │  * 4-Stage Self-Healing Fallback Ladder │
                       └────────────────────┬────────────────────┘
                                            │ OMNI-SPEECH Binary Bus
                                            ▼
                       ┌─────────────────────────────────────────┐
                       │          TITAN (Tier 2 Supervisor)      │
                       │            omni_titan.cc (C++20)        │
                       │  * Parallel DAG Service Supervision     │
                       │  * Service State Machine (*.svc)        │
                       │  * pidfd & timerfd Readiness Tracking   │
                       │  * Control Socket & UNIX IPC Server     │
                       └─────────────────────────────────────────┘
```

---

## 🏛️ The 2-Layer Multi-Repository Architectural Hierarchy

`Echelon` is a downstream Init System & Supervisor in a unified 2-layer, 5-repository modular architecture:

```text
                  +-----------------------------------+
                  |   arch-utils (Layer 0 Bedrock)    |
                  | Pure C89 Bare-Metal Rescue Engine |
                  +-----------------+-----------------+
                                    |
                                    v
+-----------------------+ +--------------------+ +-----------------------+
|  THE LINUX TRIFECTA   | |                    | |   OMNIVAULT FEATURES  |
| (Distro Package Fuel) | |     OMNIVAULT      | | & APPLET CAPABILITIES |
|                       | |      (Layer 1)     | |                       |
|  [1] runepkg (Debian) | |                    | |  * omniash (POSIX Sh) |
|      .deb Payloads    |---> Master Stateful  |--->* tar / ar Streamer |
|                       | |  Package Engine &  | |  * SIMD grep / vi     |
|  [2] util_dvf (RPM)   | | Multicall Applet   | |  * Net Stack / Wget  |
|      .rpm Payloads    |--->   Dispatcher     |--->* Patricia Trie Auto|
|                       | |                    | |  * TUI Interface     |
|  [3] pacfiend (Arch)  | |                    | |                       |
|      .pkg.tar.zst     | |                    | |                       |
+-----------------------+ +---------+----------+ +-----------------------+
                                    |
                                    v
                  +-----------------------------------+
                  |       Echelon (Init Engine)       |
                  |  Solarus PID 1 & Titan Supervisor |
                  +-----------------------------------+
```

| Global Layer | Repository / Component | Primary Role & Modules | Precise Architecture & Design Purpose |
| :--- | :--- | :--- | :--- |
| **Layer 0: Bare-Metal Rescue Bedrock** | **`arch-utils`** | Pure ANSI C89 Rescue Suite (`utility_psychic`, `utility_*matter`, `utility_pack`, `utility_hash`, `utility_defensive`, `utility_util`). | **The Bare-Metal Foundation:** Zero external library dependencies, zero state/DB requirements, strict C89 purity (`make check-purity`). Holds all low-level filesystem primitives, archive unpacking, `usrmerge` alignment, and memory safety. Runs in standalone emergency recovery mode or initramfs. |
| **Layer 1: Multicall Applet Engine & Stateful Floor** | **`omnivault`** | **1. C89 Applet Floor:** `init`, `mount`, `cp`, `mv`, `rm`, `mkdir`, `tar`, `ar`, `gzip`, `xz`, `zstd`, `grep`, `vi`, `omni_solaris`.<br>**2. Stateful Engine:** `omni_state`, `omni_storage`, `omni_config`, `omni_completion`.<br>**3. Export Pipeline:** `export_>_arch-utils.sh`, `export_>_runepkg.sh`, `export_>_util_dvf.sh`, `export_>_echelon.sh`. | **Master Multicall Engine & Directional Sync Source:** Powers 50+ full-featured desktop applets, zero-heap PID 1 init floor, 8-state transactional FSM engine, and multi-format package database. Houses the automated `export_>_*` directional pipeline that syncs updated code downstream. |
| **Layer 2: Downstream Package Managers & Source Forges** | **`runepkg`**, **`util_dvf`**, **`pacfiend`** | **1. Debian:** `runepkg` (binary CLI) + **`runas`** (Debian Source Mana Fiend for CLFS builds).<br>**2. RPM:** `dvf` (manager) + **`util_dvf`** (RPM/CPIO builder).<br>**3. Arch:** `pacfiend` (ALPM manager) + **`crackpkg`** (Arch `makepkg` source builder). | **Indefinitely Separated Distro Package Managers & Toolchain Forges:** Independent distribution-specific package managers and source package build engines. Consumes Layer 0 (`arch-utils`) and Layer 1 (`omnivault`) via compatibility shims without dragging in unused distribution tools, fueling `omnivault`'s engine growth. |
| **Layer 3: Extended C++20 FFI Performance Engines** | **`omnivault`** / **`runepkg`** | `omniash` POSIX shell, `omni_nebula.cc` (multi-threaded streaming), SIMD `grep`, `omni_index.cc` (Patricia Trie), `omni_titan.cc` (supervisor), `omni_tui.cc`, parallel HTTP downloader (`libcurl` on host builds). | **High-Level Performance Weaved via C ABI:** High-level C++20 engines weaved back into Layer 1 (`omnivault`) and Layer 2 (`runepkg` / `runas`) across the flat `extern "C"` ABI bridge (`omni_bridge.h`). Provides multi-threading, SIMD pattern matching, parallel downloads, and Patricia Trie lookup while preserving pure C89 minimal mode (`WITH_CPP=0`). |
| **Layer 4: Dedicated Init System & Supervisor** | **`Echelon`** | Solarus zero-heap ANSI C89 PID 1 floor (`omni_solaris.c`) + Titan C++20 DAG supervisor (`omni_titan.cc`). | **The Apex Dedicated Init System:** Fully isolated, self-healing init system and daemon supervisor (`_install/sbin/init`), completely decoupled from package managers (`-DECHELON_STANDALONE_INIT`), growing independently into the ultimate system boot architecture. |

---

## ⚙️ Core Technical Capabilities

- **Zero-Heap ANSI C89 PID 1 Floor (`omni_solaris.c`)**: Executes as Linux Process ID 1 with **zero dynamic heap allocation** (`malloc`-free) and **zero `stdio` buffered file descriptors**, preventing deadlocks and memory leaks during early boot or recovery.
- **Hierarchical Finite State Machine (HFSM)**:
  - `SUPER_ACTIVE_CYCLE`: Nominal execution (`S0_NOMINAL` <-> `S1_SOFT_QUARANTINE`).
  - `SUPER_FALLBACK_LADDER`: Deterministic recovery ladder (`S2_GETTY_TRAP` -> `S3_OMNIASH_RESCUE` -> `S4_SURVIVAL_HALT`).
  - `SUPER_SHUTDOWN`: Ordered VFS unmount, filesystem `sync()`, and kernel shutdown/reboot.
- **`signalfd` + `epoll` Event Pump**: Reaps `SIGCHLD` signals asynchronously using non-blocking `waitpid(-1, &status, WNOHANG)` loops to eliminate zombie processes.
- **Coldplug & Hotplug Device Management**: Zero-heap kernel `SYS_getdents64` VFS discovery and Netlink kernel uevent listener.
- **Parallel DAG Service Supervision (`omni_titan.cc`)**: C++20 service supervisor (`-fno-exceptions -fno-rtti`) managing service dependency graphs and daemon lifecycles over Linux `pidfd` and `timerfd`.
- **Directional Outward Export (`echelon_>_omnivault_export.sh`)**: Direct code synchronization with the Omnivault master architecture repository.

---

## 🛠️ Build & Installation

Echelon provides a clean, staged build system outputting to `_install/`:

```bash
cd echelon_init

# Build full init suite (staged under _install/):
make all

# Clean build artifacts:
make clean
```

### Staging Layout (`_install/`):
- **`_install/sbin/init`**: PID 1 Init & Titan Supervisor executable.
- **`_install/bin/echelon_init`**: Symlink pointing to `../sbin/init`.
- **`_install/include/`**: C89 API headers.

---

## 📜 Architectural Guardrails & Rules

All PID 1 development must comply strictly with the non-negotiable rules documented in [vines_readme/INIT_RULES.md](vines_readme/INIT_RULES.md):
1. Zero Dynamic Heap Allocation (`malloc`-free).
2. Zero Buffered `stdio` (`FILE *`-free).
3. Pure ANSI C89 Compliance (`-std=c89 -pedantic`).
4. Non-Blocking Event Pump (`signalfd` + `epoll`).
5. Zero Package Managers or Heavy Parsers in PID 1.
6. Explicit HFSM Lifecycle Transitions.
7. File Descriptor & Signal Hygiene across `execve()`.
8. Enforced 4-Stage Fallback Escalation.

---

## ⚖️ License & Heritage

- **License**: GNU General Public License v3.0 (GPLv3).
- **Heritage**: Built on Unix process isolation principles, Solaris SMF self-healing design, and Debian/OpenSolaris Indiana standards.
- **Maintainer**: Christopher Michael Michko `<michkochris@gmail.com>` & Gemini AI Architect.
