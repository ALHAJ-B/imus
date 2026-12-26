# IMUS — Build, Dependency Management & Installation Guide

This document records the verified repository dependency audit, platform compatibility matrix, modular build/install architecture, and day-to-day build and installation commands for IMUS.

---

## 1. Repository Dependency Audit & Compatibility Matrix

Every dependency below was verified directly against `Makefile`, `CLI/cli.c`, `src/`, `include/`, and `tests/`.

| Dependency | Purpose | Requirement | Min Version | Headers / Libraries / Binaries | macOS (Homebrew) | Ubuntu / Debian (`apt`) | Alpine (`apk`) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **C11 Compiler (`clang`)** | Compiles Core IR, CFG, DFG, PDG, Export, CLI | **Mandatory** | C11 (`clang` 10+ recommended) | `clang` (or `CC`) | `xcode-select --install` or `brew install llvm` | `apt install clang build-essential` | `apk add clang build-base` |
| **GNU Make & `ar`** | Build orchestration and static library archiving (`lib*.a`) | **Mandatory** | `UNKNOWN` (standard POSIX/GNU) | `make`, `ar` | Xcode CLI tools | `build-essential` | `build-base` |
| **LLVM / `libclang`** | Primary C frontend (`src/analysis/frontend_clang.c`) | **Mandatory** | `UNKNOWN` (tested on LLVM 23.1.7) | `clang-c/Index.h`, `libclang.{dylib,so}`, `-print-resource-dir` | `brew install llvm` | `apt install llvm llvm-dev libclang-dev` | `apk add llvm llvm-dev clang-dev` |
| **macOS SDK (`xcrun`)** | System C headers sysroot for `libclang` on Darwin | **Mandatory (macOS only)** | Host SDK | `xcrun --show-sdk-path` | `xcode-select --install` | `NONE` | `NONE` |
| **POSIX Threads (`pthread`)** | Multi-threaded Clang TU parsing (`parse_c_clang_batch`) | **Mandatory** | POSIX.1-2008 | `<pthread.h>`, `-pthread` | Built-in (`libSystem`) | Built-in (`glibc`) | Built-in (`musl`) |
| **`libtree-sitter`** | Optional syntax-only / fallback C frontend (`-f treesitter`) | **Optional** | `>= 0.22.0` (pinned `v0.24.7` on Debian) | `tree_sitter/api.h`, `libtree-sitter.{dylib,so}` | `brew install tree-sitter` | Source build (`v0.24.7`) via `bootstrap.sh` | `apk add tree-sitter-dev` |
| **`libtree-sitter-c`** | C grammar library for Tree-sitter frontend | **Optional** | `>= 0.20.6` (pinned `v0.23.4`) | `libtree-sitter-c.{dylib,so}` | Source build (`v0.23.4`) via `bootstrap.sh` | Source build (`v0.23.4`) via `bootstrap.sh` | `apk add tree-sitter-c` |
| **`python3`** | Local dual-root HTTP server for `imus visualize` | **Optional (Runtime UI)** | Python 3.x | `python3` (`http.server`) | `brew install python3` (or Xcode CLI) | `apt install python3` | `apk add python3` |
| **`git`** | Cloning pinned `tree-sitter` / `tree-sitter-c` when built from source | **Optional (Bootstrap)** | Any | `git` | Xcode CLI tools | `apt install git` | `apk add git` |
| **`node`** | Headless ELK layout benchmark (`tests/bench_visualization.js`) | **Optional (Bench only)** | Node 18+ | `node` | `brew install node` | `apt install nodejs` | `apk add nodejs` |

### Platform Verification Status
> [!IMPORTANT]
> Only platforms where the full build, test, and installation workflow has been executed are marked **VERIFIED**.

| Platform | Package Manager | Build & Install Status |
| :--- | :--- | :--- |
| **macOS (Apple Silicon `arm64`)** | Homebrew (`brew`) | **VERIFIED** (`make doctor`, `make test_all`, `make imus`, `./install.sh`, `./uninstall.sh`, `tests/test_install.sh` 10/10, IMUS & `curl` benchmarks) |
| **Linux: Ubuntu / Debian (`glibc`)** | `apt-get` | **VERIFIED** (exercised on Ubuntu VM with `curl` 637 files and `sqlite`) |
| **Linux: Alpine (`musl`)** | `apk` | **VERIFIED** (exercised in Alpine Lima VM `kernal-dev` with native `apk` packages) |
| **GitHub Codespaces** | `apt-get` (`.devcontainer/`) | **VERIFIED** (full `clone → install → imus analyse → imus visualize` workflow) |
| **Google Cloud VM** | `apt-get` | **PARTIAL** (build, install, and analysis verified; browser graph viewing over GCP proxying is not yet reliable without manual SSH tunneling) |
| **Windows** | `NONE` | **NOT SUPPORTED** (future extension) |

---

## 2. Build & Installation Architecture

Responsibilities are intentionally separated across four small, auditable components:

```mermaid
flowchart LR
    U["User: ./install.sh"] --> D["scripts/doctor.sh<br/>(Read-Only Diagnostics)"]
    U --> B["scripts/bootstrap.sh<br/>(Consent-Gated OS Deps)"]
    U --> M["Makefile<br/>(Build, Test, Manifest Install)"]
    M --> V["Post-Install Smoke Check<br/>(&lt;PREFIX&gt;/bin/imus)"]
    UN["./uninstall.sh"] --> MAN["share/imus/install-manifest.txt"]
```

1. **Diagnostics (`scripts/doctor.sh`):** Read-only inspection of compiler, `libclang`, `tree-sitter`, `python3`, runtime `graph-ui/` assets, and installed `imus` binaries. Distinguishes `OK`, `MISSING`, `INCOMPATIBLE`, `UNKNOWN`, and `NONE`.
2. **Bootstrap (`scripts/bootstrap.sh`):** Platform-specific dependency installer (macOS / Ubuntu-Debian / Alpine). Supports `--check` (no changes) and requires explicit user confirmation (or `--yes`) before invoking package managers or `sudo`.
3. **Build System (`Makefile`):** Extends the existing C11 Makefile without rewriting core build rules. Produces `build/lib{ir,tu,cfg,dfg,export}.a`, `build/imus`, and writes an exact `install-manifest.txt` during `make install`.
4. **Relocatable Runtime Assets (`CLI/cli.c`):** `imus visualize` resolves `graph-ui/` dynamically relative to the running executable (`<exe_dir>/../share/imus/graph-ui`), with `$IMUS_GRAPH_UI_DIR` override and `./graph-ui` in-repo fallback—no hardcoded machine-specific paths required after installation.
5. **Safe Uninstaller (`uninstall.sh`):** Deletes **only** paths recorded in `<PREFIX>/share/imus/install-manifest.txt` and removes only empty IMUS-owned subdirectories.

### Installed Prefix Layout (`<PREFIX>`)
```text
<PREFIX>/
├── bin/
│   └── imus
├── lib/
│   ├── libir.a
│   ├── libtu.a
│   ├── libcfg.a
│   ├── libdfg.a
│   └── libexport.a
├── include/imus/
│   └── *.h  (cfg/, dfg/, export/, reconciliation/, translation/)
└── share/imus/
    ├── install-manifest.txt
    └── graph-ui/
        ├── analysis.html
        ├── analysis.js
        └── ...
```

---

## 3. Quick Start & Commands

### One-Command Setup & Install
```sh
git clone <repository>
cd ai-code-reviewer
./install.sh              # User-level install to ~/.local (default for non-root)
```

### Common Install Modes
```sh
./install.sh --check          # Inspect environment & planned actions without modifying anything
./install.sh --local          # Install locally inside ./.local (zero system writes)
./install.sh --user           # Install to ~/.local
./install.sh --system         # Install system-wide to /usr/local (asks before sudo)
./install.sh --prefix /opt/imus
./uninstall.sh --user         # Remove IMUS from ~/.local (preserves unrelated files)
```

### Makefile Targets
```sh
make doctor                   # Run environment diagnostics
make bootstrap-check          # Inspect missing dependencies without installing
make bootstrap                # Interactive dependency installation
make all                      # Build static libraries (libir, libtu, libcfg, libdfg, libexport)
make imus                     # Build standalone CLI (build/imus)
make rebuild                  # Clean and rebuild all libraries + CLI
make test_all                 # Run all unit, Clang, Tree-sitter, and ingestion tests
make test_install             # Run build/install/uninstall workflow verification suite
make install-local            # Install into ./.local
make install-user             # Install into ~/.local
make install PREFIX=/usr/local
make uninstall PREFIX=~/.local
```
