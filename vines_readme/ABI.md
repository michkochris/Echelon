# OMNIVAULT / ARCH-UTILS — UNIVERSAL C ABI & API SPECIFICATION
## Masterclass Guide to Systems Binary Interfaces & Polyglot Interoperability

> **Author:** Christopher Michael Michko `<michkochris@gmail.com>` & Gemini AI Architect  
> **Target Audience:** Systems programmers, junior engineers, compiler architects, and polyglot FFI integrators.  
> **License:** GNU General Public License v3.0 (GPLv3)

---

## 1. Executive Summary: API vs. ABI

In systems programming, understanding the distinction between an **API (Application Programming Interface)** and an **ABI (Application Binary Interface)** separates novice scripters from master systems architects:

*   **API (Source-Level Contract):** Governs how source code is written. It defines function signatures, data structures, typedefs, and macros in header files (`omnivault.h`). If you change an API (e.g., rename a function or change a struct field), downstream client source code **must be recompiled**.
*   **ABI (Binary-Level Contract):** Governs how compiled machine code (`.so` shared objects, `.a` static archives) interacts at runtime across compiler boundaries, dynamic linkers (`ld.so`), and foreign languages (Python, Rust, C++). It dictates calling conventions, symbol visibility, struct memory layout (padding and alignment), and type sizing (`uint32_t`, `uint64_t`). If you maintain strict **ABI compatibility**, client binaries can link against new library versions **without recompilation**.

Omnivault and Arch-Utils enforce an uncompromising, zero-dependency **pure ISO C89 ABI** across all layers, allowing untrusted or high-performance runtimes in Python, Rust, and C++ to bind directly into bare-metal system runtimes in-memory.

---

## 2. Symbol Visibility & Export Control

To prevent unintended symbol leakage and ensure fast dynamic linking (`-Bsymbolic`), Omnivault uses strict visibility attributes:

```c
#if defined(_MSC_VER)
  #if defined(OMNIVAULT_BUILD_SHARED)
    #define OMNI_API __declspec(dllexport)
  #else
    #define OMNI_API __declspec(dllimport)
  #endif
#else
  #if defined(OMNIVAULT_BUILD_SHARED)
    #define OMNI_API __attribute__((visibility("default")))
  #else
    #define OMNI_API
  #endif
#endif
```

*   **Hidden by Default (`-fvisibility=hidden`)**: All internal helper functions, static buffers, and private FSM routines are invisible to the dynamic linker (`nm -u` / `nm -g`), preventing symbol collisions with host applications.
*   **Explicit Export (`OMNI_API`)**: Only public entry points (`omni_library_init`, `omni_dispatch_call`, `omni_get_version`, `omni_autocomplete_query`) are exported.
*   **Name Mangling Prevention (`extern "C"`)**: Because library wrappers are compiled as C89 but consumed by C++, Rust, and Python, all public headers wrap their declarations in:
    ```c
    #ifdef __cplusplus
    extern "C" {
    #endif
    /* ... public ABI declarations ... */
    #ifdef __cplusplus
    }
    #endif
    ```
    This ensures C++ compilers do not mangle function symbols (e.g., turning `omni_dispatch_call` into `_Z19omni_dispatch_callPciPPc`).

---

## 3. Calling Conventions & Type Sizing Guarantees

*   **Calling Convention:** Uses the host platform's default C calling convention (`cdecl` on x86_64/ARM64). Arguments are pushed left-to-right/right-to-left via standard registers (`rdi`, `rsi`, `rdx`, `rcx`, `r8`, `r9` on x86_64 System V AMD64 ABI).
*   **Fixed-Width Integer Sizing:** To guarantee identical binary layout across 32-bit and 64-bit architectures, raw `int` or `long` are avoided in public structs in favor of fixed-width types from `<stdint.h>`:
    *   `int32_t`, `uint32_t` (exact 32-bit integers)
    *   `int64_t`, `uint64_t` (exact 64-bit integers)
    *   `size_t` (memory and buffer sizing)
*   **Pointer Guarantees:** Pointers (`void *`, `char *`) are strictly 4 bytes on 32-bit systems and 8 bytes on 64-bit systems.

---

## 4. Memory Management & Ownership Rules

Memory corruption across FFI boundaries is the #1 source of security vulnerabilities in systems software. Omnivault enforces strict memory ownership contracts:

1.  **Caller-Allocated / Caller-Freed:** Unless explicitly documented otherwise, if a function accepts a pointer to a buffer or struct, the caller is responsible for allocating and freeing the memory (e.g., `utility_tri_cfg_t`).
2.  **Library-Allocated / Library-Freed:** If a library function returns a dynamically allocated structure or string (e.g., `omni_get_version()` returning a static `.rodata` pointer or dynamically allocated handle), the documentation explicitly owns the pointer.
3.  **Zero-Copy Mmap Databases:** Package indices (`pkginfo.bin`, `installed_pkg.bin`) and autocomplete tries (`autocomplete.bin`) use read-only POSIX `mmap()` under `/srv/lib`. Memory is managed directly by the kernel's virtual memory subsystem, avoiding user-space heap allocation overhead during high-speed package lookups.

---

## 5. Opaque Pointers & Encapsulation

To maintain ABI stability when internal data structures evolve, complex subsystems use **opaque pointer handles**. 

*   **Example (`horizon_session_t`):**
    ```c
    typedef struct horizon_session horizon_session_t;

    horizon_session_t *horizon_session_create(void);
    void horizon_session_destroy(horizon_session_t *session);
    ```
*   **Why this is a Masterclass Technique:** The client holds only a pointer (`horizon_session_t *`). The actual struct definition (`struct horizon_session`) resides entirely within the private C/C++ implementation file. You can add 50 fields, change internal networking buffers, or upgrade FSM states without changing a single byte of the public ABI or forcing client recompilation.

---

## 6. Error Handling & Return Codes

Omnivault avoids exceptions (which cannot cross C ABI boundaries safely) in favor of standardized integer error codes and return conventions:

*   `0` (`UTILITY_SUCCESS` / `HZN_OK`): Operation completed successfully.
*   Negative Integers (`-1`, `-2`, etc.): Standardized error codes (`HZN_ERR_INVALID_ARG`, `HZN_ERR_OUT_OF_MEMORY`, `HZN_ERR_SOCKET`).
*   Errno Preservation: System-level failures preserve standard POSIX `errno` values across function returns.

---

## 7. Thread Safety & Reentrancy

*   **Reentrant Codecs & Parsers:** Clean-room codecs (`zstd`, `xz`, `deflate`, `cpio`) are strictly reentrant and stack-based, allowing multiple threads to decompress archives concurrently without lock contention.
*   **Mutex-Protected State:** Shared mmap database engines and config singletons use internal POSIX mutexes (`pthread_mutex_t`) when multi-threaded workers are active.
*   **PID 1 Isolation:** Zero dynamic heap allocation (`malloc`-free) is enforced in the Tier 1 PID 1 metal floor (`omni_solaris.c`), guaranteeing immunity against heap fragmentation or allocator locks during kernel panic or early boot recovery.

---

## 8. Polyglot Interoperability Proofs

Because the ABI is strictly defined, binding into foreign languages requires zero wrapper generators (`SWIG`):

### Python (`ctypes`)
```python
import ctypes
lib = ctypes.CDLL("./_install/lib/libarchutils.so")
lib.omni_library_init.restype = ctypes.c_int
lib.omni_library_init()
```

### Rust (`extern "C"`)
```rust
#[link(name = "archutils")]
extern "C" {
    fn omni_library_init() -> i32;
}
```

---
*Maintained by the Omnivault Architecture Team. Designed for ultimate binary reliability and zero-dependency systems sovereignty.* 🧙
