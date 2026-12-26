# IMUS

**IMUS** is a C11 codebase analysis and understanding engine that builds a unified Intermediate Representation (IR), reconciles symbols and calls across translation units, constructs CFG/DFG/PDG program graphs, exports two-tier JSON, and serves an interactive multi-level graph explorer.

---

## Visual Demo (`curl` — 637 Files, 4,896 Functions)

![IMUS interactive walkthrough on curl](docs/assets/curl_demo.gif)

*Walkthrough captured directly from `imus analyse` + `imus visualize` on `curl` (`637/637 COMPLETE`, `402,546` IR entities, `4,896` CFGs/DFGs/PDGs in `29.49 s`): Repository Module Dependencies → `lib/` Inspector & Transitive Focus → 60 FPS `<canvas>` Dependency Matrix (`355` nodes, `2,865` edges) → `lib/urlapi.c` File Dependencies → `curl_url_set()` PDG & CFG.*  
*(Full 1440×900 video: [docs/assets/curl_demo.mp4](docs/assets/curl_demo.mp4) · Stills: [Repository Overview](docs/assets/curl_repo_overview.png) · [`lib/` Matrix DSM](docs/assets/curl_lib_matrix_dsm.png) · [`curl_url_set()` CFG](docs/assets/curl_function_cfg.png))*

---

## Quick Start

```sh
git clone https://github.com/ALHAJ-B/imus.git
cd imus
./install.sh                  # Checks deps, builds, tests, and installs to ~/.local
```

Run IMUS on any C repository:

```sh
imus analyse -d /path/to/repo     # Runs full L3 analysis into <repo>/.imus/
imus visualize -i /path/to/repo/.imus
```

Other build/install modes:
- **Check environment only:** `./install.sh --check` or `make doctor`
- **Build without installing:** `make all imus && make test_all`
- **Install locally / system-wide:** `./install.sh --local` (`./.local`) or `./install.sh --system` (`/usr/local`)
- **Uninstall cleanly:** `./uninstall.sh --user` (or `--local` / `--system`)

See [docs/build_and_install.md](docs/build_and_install.md) for the full dependency matrix, platform setup, and Makefile targets.

---

## What IMUS Builds

IMUS separates source parsing from program analysis through a shared C11 IR:

1. **Repository Discovery & Dual Frontends:** Parallel multi-threaded `libclang` `.c`-only TU ingestion with project-scoped header extraction, system-libc shadowing protection (`-idirafter`), and automatic Tree-sitter syntax-only fallback when Clang encounters missing SDK/generated headers.
2. **IR & `TypeTable` (`libir`, `libtu`):** Canonicalized, interned C type representation (`TypeTable`), LCRS entity trees, source ranges, and syntactic `#include` graph resolution.
3. **Cross-File Reconciliation (`O(1)` indexed):** Links declarations to definitions across translation units, resolves interprocedural calls (`CALL`) and lexical/global references (`DECLARES`, `GLOBAL_REF`, `FUNC_REF`), and runs best-effort reconciliation even on partial repositories.
4. **Intraprocedural Graphs (`libcfg`, `libdfg`, `experiments/pdg_proto/`):** Control Flow Graphs (CFG), Data Flow Graphs (DFG) with alias fixpoint and memory arcs, and Program Dependence Graphs (PDG).
5. **Two-Tier JSON Export (`libexport`):**
   - `project.analysis.json` (schema `v0.2`): repository index, files, directories, symbols, `#include` edges, and cross-file relationships.
   - `functions/fn_<EntityID>.json`: lazy-loaded per-function CFG, DFG, and PDG bundles.
6. **Interactive Explorer (`graph-ui/`):** Hierarchical browser viewer served by `imus visualize` with gzip compression and density-driven layouts.

---

## CLI Reference

```text
imus <command> [OPTIONS]
```

### `imus analyse` (alias: `imus analysis`)
Runs the full analysis pipeline and exports two-tier JSON.

| Option | Description |
| --- | --- |
| `-d, --directory <DIR>` | Target repository directory (default: `.`) |
| `-o, --output <DIR>` | Output directory (default: `<DIR>/.imus`) |
| `-f, --frontend <NAME>` | Frontend: `clang` (default, with Tree-sitter fallback) or `treesitter` |
| `--compile-commands <FILE>` | Extract `-I`/`-isystem`/`-D`/`-U`/`-std=` flags from `compile_commands.json` |
| `--exclude <NAMES>` | Comma-separated directory names to exclude |
| `--include-tests` | Include `test/` and `tests/` directories (excluded by default) |
| `-a, --analysis-level <LVL>` | Analysis depth: `L0`, `L1`, `L2`, or `L3` (default: `L3`) |
| `--no-reconcile` | Disable cross-file symbol reconciliation and call resolution |
| `--no-call-graph` | Disable interprocedural call graph resolution |
| `--allow-partial-reconcile` | Explicitly enable best-effort reconciliation on partial ingestion (enabled by default in CLI unless `--no-reconcile` is set) |
| `-v, --verbose` | Detailed output |
| `-q, --quiet` | Suppress informational output |
| `-h, --help` | Show help message |

*(Note: `--include <PATTERN>` is accepted for CLI compatibility but is not yet implemented; IMUS prints a warning when it is passed.)*

### `imus visualize`
Serves `graph-ui/` and an exported `.imus` directory over a threaded HTTP server with on-the-fly gzip compression.

| Option | Description |
| --- | --- |
| `-i, --input <PATH>` | Export directory or `project.analysis.json` file (default: `.imus`) |
| `-d, --directory <DIR>` | Alias for `--input` |
| `-H, --host <ADDR>` | Bind address (default: `127.0.0.1`; use `0.0.0.0` in VMs/containers) |
| `-p, --port <PORT>` | HTTP server port (default: `8080`) |
| `--no-open` | Do not automatically launch a browser |
| `-q, --quiet` | Suppress informational output |
| `-h, --help` | Show help message |

### `imus version`
Prints the IMUS CLI version (`IMUS v1.0.0`).

---

## Visualization Guide

`imus visualize` opens a 5-level hierarchical explorer:

```text
Repository (Modules / Includes / Semantic / Calls)
  └── Module (Sub-modules & direct files)
        └── File (Dependencies & file symbols)
              └── Symbol (Call & semantic neighborhood)
                    └── Function (CFG / DFG / PDG)
```

- **Density-Driven View Selector (`View` dropdown):**
  - **Auto (Density)** *(default)*: Uses **ELK Layered Node-Link** for sparse/flow graphs (`CFG`/`DFG`/`PDG`, small modules), **ELK + muted background edges** for medium density, and automatically switches to a 60 FPS Retina `<canvas>` **Dependency Structure Matrix (DSM)** on high-density graphs (`E > 400`, `V > 150`, or `E/V > 4.0` such as `curl/lib/` or `REPO_INCLUDES`).
  - Manual override is always available: `Node-Link (ELK)`, `Focus Grid` (on-demand edge rendering), or `Matrix (DSM)`.
- **Matrix (DSM) Controls:** Scroll to zoom, drag to pan, hover for crosshairs & tooltips, red cell borders flag mutual cycles (`A ↔ B`), click a label/cell to inspect, and double-click a label to drill down.
- **Transitive Dependency Focus (Node-Link / Focus Grid):** Hover any node to preview its upstream + downstream dependency chain; click to pin; click again / empty canvas / `Esc` to unpin.

---

## Verified Environments & Known Limitations

IMUS has been exercised end-to-end (`clone → install → imus analyse → imus visualize`) across:

| Environment | Status | Notes |
| --- | --- | --- |
| **macOS (`arm64`, Homebrew)** | **VERIFIED** | Full build, `make test_all`, `make test_install` (10/10), IMUS & `curl` benchmarks. |
| **Ubuntu / Debian (`apt`)** | **VERIFIED** | Tested on `curl` (637 files) and `sqlite`. |
| **Alpine Linux (`apk` / `musl`)** | **VERIFIED** | Exercised via Lima VM (`kernal-dev`) & native `apk` packages. |
| **GitHub Codespaces** | **VERIFIED** | `.devcontainer/devcontainer.json` + `.devcontainer/setup.sh`. |
| **Google Cloud VM** | **PARTIAL** | CLI build, installation, and analysis verified; opening the generated graphs in a browser via GCP/Cloud Shell proxying is not yet working reliably without manual SSH tunneling (`gcloud compute ssh <VM> -- -N -L 8080:127.0.0.1:8080`). |
| **Windows** | **NOT SUPPORTED** | Future extension. |

**Real-world C repositories tested:** IMUS (`35` files), Redis, SQLite, and `curl` (`637` files).

### What Is Not Included in V1
- **AI / ML / LLM reasoning or defect-prediction models:** V1 is the deterministic static analysis and visualization foundation; no models are trained, bundled, or downloaded.
- **Languages other than C:** Only C (C11 / GNU11) is supported in V1; C++, Rust, Python, and other languages are deferred.
- **Dynamic runtime tracing & concurrency analysis:** V1 is strictly static analysis (no runtime instrumentation, execution traces, or lock/thread-hazard detection).
- **Windows native support:** Supported on macOS, Ubuntu/Debian, Alpine Linux, and GitHub Codespaces only.
- **Incremental / watch-mode re-analysis:** Every `imus analyse` invocation runs a fresh full pass.
- **Per-TU `compile_commands.json` isolation:** `--compile-commands` currently aggregates project-wide `-I`/`-D`/`-std=` flags rather than applying per-file flag maps.
- **CLI `--include <PATTERN>` filtering:** Accepted for compatibility (prints a warning), not yet implemented — use `-d <subdir>` or `--exclude` instead.

### Known Limitations & Issues You May Face
- **Missing generated or external SDK headers (`sqlite3.h`, `curl_config.h`, `tcl.h`, `windows.h`):** Unconfigured repositories trigger Clang include errors and fall back to Tree-sitter (syntax-only, without full macro expansion or semantic type info). Run the project's `./configure` or `cmake -DCMAKE_EXPORT_COMPILE_COMMANDS=ON` first for highest fidelity.
- **Google Cloud VM / remote proxy viewing:** Opening graphs through GCP / Cloud Shell web proxying is not yet reliable; use SSH port forwarding (`gcloud compute ssh <VM> -- -N -L 8080:127.0.0.1:8080`) with `imus visualize --host 0.0.0.0 --no-open`.
- **Offline browser use for Node-Link views:** `graph-ui/analysis.html` loads `ELK.js 0.9.3` from `cdn.jsdelivr.net` (the `<canvas>` Matrix DSM works without ELK, but Node-Link layouts require browser internet access).
- **Very large functions & browser memory:** Giant C functions (2,000+ AST nodes) dominate Phase 7 PDG build time, and `app.functionCache` in `graph-ui/analysis.js` is unbounded within a single tab session (refresh the tab to clear).
- **C11 semantic edge cases:** CFG, DFG, and PDG correctness is verified against IMUS's unit and integration test suites; exhaustive conformance across obscure GNU/C11 extensions remains `UNKNOWN`.

---

## Performance Summary

| Benchmark | Before Optimizations | Current (`v1.0.0`) | Speedup |
| --- | ---: | ---: | ---: |
| **IMUS self-analysis** (`35` files, `58,335` entities) | `14.86 s` | **`1.65 s`** | **`9.0×`** |
| **IMUS Phases 4a–4c** (Reconciliation + Calls + Refs) | `1,839.87 ms` | **`8.57 ms`** | **`214.7×`** |
| **IMUS Phase 6** (DFG & Alias Fixpoint) | `4,489.36 ms` | **`37.03 ms`** | **`121.2×`** |
| **IMUS Phase 8a** (Two-Tier JSON Export) | `8,245.11 ms` | **`337.44 ms`** | **`24.4×`** |
| **`curl` full analysis** (`637` files, `402,546` entities, `4,896` fns) | Hung `> 25 min` (`PARTIAL`) | **`29.49 s`** (`637/637 COMPLETE`) | **`> 50×`** |

See [docs/optimizations.md](docs/optimizations.md) and [docs/imus_performance_benchmark.md](docs/imus_performance_benchmark.md) for methodology and full per-phase breakdowns.

---

## Repository Structure

```text
imus/
├── Makefile                    # C11 libraries, CLI, tests, benchmark & install targets
├── install.sh / uninstall.sh   # Guided installer and manifest-scoped uninstaller
├── scripts/                    # Environment diagnostics (doctor.sh) & OS bootstrap (bootstrap.sh)
├── CLI/                        # Standalone CLI (`imus analyse` / `imus visualize`)
├── include/                    # Public C11 headers (ir, tu, cfg, dfg, export, frontend)
├── src/                        # Core C11 subsystems
│   ├── ir/                     # Core IR, LCRS entity tree, TypeTable, O(1) reconciliation
│   ├── tu/                     # Translation Unit membership table
│   ├── cfg/                    # Intraprocedural Control Flow Graph builder & validator
│   ├── dfg/                    # Intraprocedural Data Flow Graph & alias fixpoint
│   ├── export/                 # Two-tier JSON serializer & read-once source cache
│   ├── analysis/               # Clang (parallel) & Tree-sitter C frontends, ingestion
│   └── reconciliation/         # Standalone SymbolRegistry
├── experiments/                # Research prototypes (includes active `pdg_proto/` PDG engine)
├── graph-ui/                   # Interactive multi-level explorer (ELK Node-Link + Canvas DSM)
├── tests/                      # Unit, frontend, ingestion, CLI, benchmark & install tests
└── docs/                       # Architecture, build/install, optimizations, benchmarks & ADRs
```

---

## Troubleshooting

- **`imus: command not found` after `./install.sh`:** Add `~/.local/bin` to your `PATH` (`export PATH="$HOME/.local/bin:$PATH"` in `~/.bashrc` or `~/.zshrc`), or install system-wide with `./install.sh --system`.
- **Viewing graphs from a remote VM:** Start the visualizer with `imus visualize -i <export-dir> --host 0.0.0.0 -p 8080 --no-open`, then forward port `8080` from your local machine (`ssh -N -L 8080:127.0.0.1:8080 <user>@<vm-ip>` or `gcloud compute ssh <VM> -- -N -L 8080:127.0.0.1:8080`) and open `http://127.0.0.1:8080`.
- **Missing generated headers (e.g., `sqlite3.h`):** Run the target project's configure step (e.g., `./configure && make sqlite3.h`) or pass `--compile-commands build/compile_commands.json`.

---

## License

IMUS is licensed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE) for the full license text.
