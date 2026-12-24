# 🛡️ Echelon PID 1 Architectural Guardrails & Engineering Rules

> **File Reference**: `omni_solaris.c` (Solarus — Tier 1 Metal Floor)  
> **Target**: Linux Process ID 1 (`/INIT`)  
> **License**: GNU General Public License v3.0 (GPLv3)

---

## ⚠️ CRITICAL WARNING FOR DEVELOPERS

`omni_solaris.c` runs as **Linux Process ID 1 (PID 1)**. If PID 1 deadlocks, segfaults, leaks descriptors, or exits unexpectedly, the Linux kernel panics or leaves the system unbootable without external rescue.

Solarus is **NOT** a service manager, **NOT** a package updater, and **NOT** a general utility playground. Heavy service supervision belongs in Upper Echelon (`omni_titan.cc`), userland applets, or package managers (`runepkg`).

---

## 🚫 THE 8 NON-NEGOTIABLE PID 1 RULES

### 1. ZERO DYNAMIC HEAP ALLOCATION (`malloc`-Free)
- **Rule**: NEVER call `malloc()`, `calloc()`, `realloc()`, `free()`, `strdup()`, or any API that allocates memory on the heap inside PID 1.
- **Reason**: Heap allocation can fail under memory pressure, fragment over uptime, or deadlock inside heap locks during signal delivery.
- **Requirement**: All state, ring buffers, and IPC frames MUST reside in static `BSS` or stack storage with fixed compile-time bounds.

### 2. ZERO BUFFERED `stdio` (`FILE *`-Free)
- **Rule**: NEVER include `<stdio.h>` or call `printf()`, `fprintf()`, `fopen()`, or `fgets()` inside PID 1.
- **Reason**: `stdio` implicitly allocates hidden heap buffers and acquires internal stream locks that deadlock across signals, forks, or panics.
- **Requirement**: Use raw POSIX `read()` and `write()` system calls with fixed stack/BSS buffers only.

### 3. STRICT ANSI C89 COMPLIANCE (`-std=c89 -pedantic`)
- **Rule**: All PID 1 code MUST compile cleanly under ISO C89 (`-std=c89 -pedantic`).
- **Reason**: Guarantees maximum portability, deterministic stack layouts, and compatibility across legacy, embedded, and minimal toolchains.
- **Requirement**: No C99/C11 VLAs, no mixed declarations and statements, no C++ single-line comments (`//`), and no compiler-specific extensions unless guarded behind portable macros.

### 4. NEVER BLOCK THE `signalfd` + `epoll` EVENT PUMP
- **Rule**: NEVER perform blocking network I/O, synchronous DNS lookups, slow disk scans, or unbounded `waitpid()` calls inside PID 1.
- **Reason**: Blocking the event loop prevents PID 1 from processing signals, reaping orphans, or responding to system events.
- **Requirement**: Always drain `SIGCHLD` child storms via non-blocking `waitpid(-1, &status, WNOHANG)` loops so zombies never accumulate.

### 5. ZERO PACKAGE MANAGERS, UPDATES, OR HEAVY PARSERS IN PID 1
- **Rule**: Package downloads, archive extraction, TLS cryptography, and OS updates MUST NEVER be woven into `/INIT`.
- **Reason**: A failed write, corrupt archive, or hung network call inside PID 1 destroys fault isolation and bricks the system.
- **Requirement**: Keep package management (`runepkg`) and utility tools (`util_dvf`, `arch-utils`) strictly isolated in userland.

### 6. EXPLICIT HFSM LIFECYCLE TRANSITIONS
- **Rule**: NEVER add ad-hoc `if (is_booted && !in_rescue)` spaghetti boolean flags to control PID 1 state.
- **Reason**: Unstructured flags cause state desynchronization and race conditions during system recovery.
- **Requirement**: All lifecycle transitions MUST flow through the Hierarchical Finite State Machine (`SUPER_ACTIVE_CYCLE`, `SUPER_FALLBACK_LADDER`, `SUPER_SHUTDOWN`) with explicit `EV_ENTER` and `EV_EXIT` event handlers.

### 7. ENFORCE FD & SIGNAL HYGIENE ACROSS `execve()`
- **Rule**: Any child process launched from PID 1 MUST pass through `omni_spawn_exec()`.
- **Reason**: Leaked file descriptors and blocked signal masks inherited by child processes corrupt child execution environment.
- **Requirement**: Close leaked file descriptors (`close_range` / `/proc/self/fd`), restore `SIGPIPE` to `SIG_DFL`, and clear blocked signal masks before invoking `execve()`.

### 8. ENFORCE 4-STAGE FALLBACK RECOVERY LADDER
- **Rule**: Transient faults recycle through `SUB_S0_NOMINAL` <-> `SUB_S1_SOFT_QUARANTINE`. If 5 faults occur within `30000ms`, the circuit breaker MUST escalate down the recovery ladder.
- **Recovery Ladder Stages**:
  - `S0_NOMINAL`: Normal system execution.
  - `S1_SOFT_QUARANTINE`: Quarantine failed service and notify Titan supervisor.
  - `S2_GETTY_TRAP`: Spawn emergency getty console trap for operator login.
  - `S3_OMNIASH_RESCUE`: Launch zero-dependency `omniash` survival shell.
  - `S4_SURVIVAL_HALT`: Remount VFS read-only (`MS_REMOUNT | MS_RDONLY`) and halt kernel safely.

---

## 📜 Historical Lineage & Heritage

Echelon carries forward the clean-room Unix heritage established by Bell Labs (1969), Richard Stallman's GNU clean-room userland initiatives, and Sun Microsystems' self-healing Solaris SMF architecture (led in OpenSolaris Indiana by Ian Murdock).

> *"Solarus is the metal floor—built so strong that no matter what fails in userland, the machine remains recoverable."*
