# OMNIVAULT / ARCH-UTILS / ECHELON — MASTER API REFERENCE & DEVELOPER GUIDE
## A Junior Developer's Guide to Interfacing with C89 System Substrates

> **Author:** Christopher Michael Michko `<michkochris@gmail.com>` & Gemini AI Architect  
> **Target Audience:** Junior and senior developers integrating Omnivault, Arch-Utils, and Echelon into C, C++, Python, and Rust applications.  
> **License:** GNU General Public License v3.0 (GPLv3)

---

## 1. Introduction to the API

When building software with Omnivault, Arch-Utils, and Echelon, you are interacting with a **unifying C89 systems substrate**. Instead of relying on external shared libraries (`libz`, `liblzma`, `librpm`, `libalpm`, `libcurl`), this entire suite provides its own clean-room implementations accessible through a single master umbrella header:

```c
#include "omnivault.h"
```

By including `omnivault.h`, your application gains direct, typed access to configuration engines, tri-distro package managers (Debian `.deb`, RPM, Arch `.pkg.tar.*`), zero-dependency codecs (`zstd`, `xz`, `deflate`, `cpio`), HTTP/1.1-2-3 networking, and Echelon daemon supervision.

---

## 2. Core API Subsystems

### Subsystem A: Configuration Management (`utility_config.h`)
The configuration engine handles cascading key-value configurations (`/etc/arch-utils/arch-utils-config` and downstream overlays like `runepkgconfig`, `pacfiendconfig`, `dvfconfig`).

*   **Loading Default Config:**
    ```c
    utility_tri_cfg_t cfg;
    utility_error_t rc = utility_tri_cfg_load_default(&cfg);
    if (rc == UTILITY_SUCCESS) {
        printf("Target Arch: %s\nTarget Root: %s\n", cfg.target_arch, cfg.target_root);
    }
    ```
*   **Loading Custom Config Files:**
    ```c
    utility_error_t rc = utility_tri_cfg_load_file(&cfg, "/etc/pacfiend/pacfiendconfig");
    ```
*   **Overriding Target Architecture & Root:**
    ```c
    /* Cross-compile target specification (e.g. arm64:aarch64-linux-gnu) */
    utility_tri_cfg_set_target_spec(&cfg, "arm64:aarch64-linux-gnu", 1);
    
    /* Explicit install root override */
    utility_tri_cfg_set_kv(&cfg, "target_root", "/mnt/sysroot", NULL);
    ```

---

### Subsystem B: Tri-Distro Package Management (`utility_tri_pkg.h`)
Omnivault unifies Debian, Fedora/RHEL, and Arch Linux package operations behind a strict C89 VTable (`utility_tri_repo_ops_t`).

*   **Selecting Distro VTables:**
    *   `UTILITY_DISTRO_DEBIAN` (`deb-pkg` / `.deb`)
    *   `UTILITY_DISTRO_FEDORA` (`rpm-pkg` / `.rpm`)
    *   `UTILITY_DISTRO_ARCH` (`arch-pkg` / `.pkg.tar.zst`)
*   **Programmatically Syncing Repos & Installing Packages:**
    ```c
    const utility_tri_repo_ops_t *ops = utility_tri_pkg_get_ops(UTILITY_DISTRO_ARCH);
    utility_repo_paths_t paths;
    
    /* Resolve database paths under /srv/lib */
    utility_tri_cfg_resolve_paths(&cfg, UTILITY_DISTRO_ARCH, &paths);
    
    /* Sync remote repository index */
    uint32_t pkg_count = 0;
    ops->sync_index(&cfg, NULL, NULL, &pkg_count);
    
    /* Install local or downloaded package into target root */
    ops->install_primitive(&cfg, "/path/to/package.pkg.tar.zst", NULL, cfg.arch);
    
    /* LIFO uninstall */
    ops->remove_primitive(&cfg, "hello-world");
    ```

---

### Subsystem C: Clean-Room Codecs & Archives (`utility_zstd.h`, `utility_xz.h`, `utility_deflate.h`, `utility_cpio.h`)
Decompress and unpack archives in-memory without linking against external compression libraries:

*   **Zstandard Decompression (`utility_zstd.h`):**
    ```c
    /* Decode zstd compressed data buffer */
    size_t decompressed_size = 0;
    utility_zstd_decode(src_buf, src_len, dest_buf, dest_max, &decompressed_size);
    ```
*   **CPIO Archive Extraction (`utility_cpio.h`):**
    ```c
    /* Iterate and extract SVR4 / SVR5 CPIO archives */
    utility_cpio_iterate(archive_fd, extract_callback_fn, user_data);
    ```

---

### Subsystem D: High-Performance Networking (`utility_net.h`, `utility_http_fsm.h`)
Zero-dependency HTTP/1.1-2-3 client network stack with Range header support and TLS hooks:

*   **Executing HTTP GET Requests:**
    ```c
    omni_beacon_get(
        "mirror.archlinux.org", "80", "/archlinux/core/os/x86_64/core.db",
        header_callback, data_sink_callback, user_data, 5000
    );
    ```

---

## 3. Complete Working Integration Examples

### 💻 C / C++ Developer Example
```c
#include <stdio.h>
#include <stdlib.h>
#include "omnivault.h"

int main(int argc, char **argv) {
    utility_tri_cfg_t cfg;
    int status;

    /* 1. Initialize subsystem library */
    if (omni_library_init() != 0) {
        fprintf(stderr, "Failed to initialize Omnivault library\n");
        return EXIT_FAILURE;
    }

    printf("==> Running %s\n", omni_get_version());

    /* 2. Load default configuration and inspect paths */
    if (utility_tri_cfg_load_default(&cfg) == UTILITY_SUCCESS) {
        printf("Loaded master config successfully.\n");
        printf("Target Root: %s\n", cfg.target_root);
        printf("Target Arch: %s\n", cfg.target_arch);
    }

    /* 3. Dispatch any applet programmatically in-memory */
    {
        char *args[] = { "tar", "-tvf", "archive.tar" };
        status = omni_dispatch_call("tar", 3, args);
    }

    return (status == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
```

### 🐍 Python (`ctypes`) Developer Example
```python
import ctypes
import os

# Load shared library
lib_path = os.path.abspath("_install/lib/libarchutils.so")
omni = ctypes.CDLL(lib_path)

# Bind FFI signatures
omni.omni_library_init.restype = ctypes.c_int
omni.omni_get_version.restype = ctypes.c_char_p
omni.omni_dispatch_call.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_char_p)]
omni.omni_dispatch_call.restype = ctypes.c_int

# Initialize
omni.omni_library_init()
print(f"Loaded Runtime: {omni.omni_get_version().decode('utf-8')}")

# Helper to run applets
def run_applet(name, args):
    cmd_args = [name.encode('utf-8')] + [a.encode('utf-8')] + [a.encode('utf-8') for a in args]
    argv_type = ctypes.c_char_p * (len(cmd_args) + 1)
    argv = argv_type(*cmd_args, None)
    return omni.omni_dispatch_call(name.encode('utf-8'), len(cmd_args), argv)

# Run md5sum via Python
run_applet("md5sum", ["README.md"])
```

### 🦀 Rust FFI Developer Example
```rust
use std::ffi::CString;
use std::os::raw::{c_char, c_int};

#[link(name = "archutils")]
extern "C" {
    fn omni_library_init() -> c_int;
    fn omni_get_version() -> *const c_char;
    fn omni_dispatch_call(applet: *const c_char, argc: c_int, argv: *const *const c_char) -> c_int;
}

pub fn call_applet(applet: &str, args: &[&str]) -> i32 {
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
    let result = call_applet("sha256sum", &["README.md"]);
    println!("Applet exited with: {}", result);
}
```

---
*Maintained by the Omnivault Architecture Team. Designed to empower developers with clean-room systems building blocks.* 🧙
