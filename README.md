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

## 🔌 Polyglot FFI & Developer Integration (`omnivault.h`)

Echelon exports a clean C89 / C99 ABI via `_install/include/omnivault.h` and libraries (`libarchutils.a`, `libarchutils.so`), enabling C, C++, Python, and Rust developers to embed rescue utilities and tri-distro package engines directly in-memory.

### 💻 1. C / C++ Integration Example

```c
#include <stdio.h>
#include <stdlib.h>
#include "omnivault.h"

int main(int argc, char **argv) {
    char *grep_args[] = { "grep", "-n", "Echelon", "README.md" };
    int status;

    /* Initialize library subsystems */
    omni_library_init();
    printf("Echelon / Arch-Utils Runtime: %s\n", omni_get_version());

    /* Dispatch applets in-memory */
    status = omni_dispatch_call("grep", 4, grep_args);
    return (status == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
```

### 🐍 2. Python Polyglot FFI (`ctypes`) Example

```python
import ctypes
import os

lib_path = os.path.abspath("_install/lib/libarchutils.so")
echelon = ctypes.CDLL(lib_path)

echelon.omni_library_init.restype = ctypes.c_int
echelon.omni_get_version.restype = ctypes.c_char_p
echelon.omni_dispatch_call.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_char_p)]
echelon.omni_dispatch_call.restype = ctypes.c_int

echelon.omni_library_init()
print(f"Loaded: {echelon.omni_get_version().decode('utf-8')}")

def run_applet(name, args):
    cmd_args = [name.encode('utf-8')] + [a.encode('utf-8') for a in args]
    argv_type = ctypes.c_char_p * (len(cmd_args) + 1)
    argv = argv_type(*cmd_args, None)
    return echelon.omni_dispatch_call(name.encode('utf-8'), len(cmd_args), argv)

run_applet("md5sum", ["README.md"])
```

### 🦀 3. Rust FFI Integration Example

```rust
use std::ffi::CString;
use std::os::raw::{c_char, c_int};

#[link(name = "archutils")]
extern "C" {
    fn omni_library_init() -> c_int;
    fn omni_get_version() -> *const c_char;
    fn omni_dispatch_call(applet: *const c_char, argc: c_int, argv: *const *const c_char) -> c_int;
}

pub fn dispatch(applet: &str, args: &[&str]) -> i32 {
    unsafe {
        omni_library_init();
        let c_applet = CString::new(applet).unwrap();
        let mut c_args: Vec<CString> = vec![c_applet.clone()];
        for arg in args {
            c_args.push(CString::new(*arg).unwrap());
        }
        let argv: Vec<*const c_char> = c_args.iter().map(|s| s.as_ptr()).chain(std::iter::once(std::ptr::null())).collect();
        omni_dispatch_call(c_applet.as_ptr(), (argv.len() - 1) as c_int, argv.as_ptr())
    }
}

fn main() {
    dispatch("sha256sum", &["README.md"]);
}
```

---

## 🛠️ Build & Installation

Echelon provides a clean, staged build system outputting to `_install/`:

```bash
cd echelon_init

# Build full init suite & master libraries (staged under _install/):
make all -j4

# Clean build artifacts:
make clean
```

### Staging Layout (`_install/`):
- **`_install/sbin/init`**: PID 1 Init & Titan Supervisor executable.
- **`_install/lib/libarchutils.a`**: Master static library.
- **`_install/lib/libarchutils.so`**: Master shared library.
- **`_install/include/omnivault.h`**: Master umbrella API header.
- **`_install/bin/`**: Standalone executables (`arch-utils`, `deb-pkg`, `rpm-pkg`, `arch-pkg`, `echelon_init`, `service`, `echctl`).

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
