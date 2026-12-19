# Imus Web — Safe Repository Ingestion & Static Analysis Policy

Because users can submit arbitrary public GitHub URLs for inspection and visualization, the ingestion and analysis pipeline enforces a **strict zero-execution boundary**.

## Core Rules

1. **Zero Code Execution**
   - Never invoke build tools, package managers, test runners, linters that evaluate project configs, or shell hooks from an ingested repository (`npm`, `cargo build`, `make`, `python setup.py`, `proc-macro` expansion via compiler execution, etc.).
   - Never use `git clone` with hooks or submodule checkout scripts enabled. Prefer fetching immutable commit tarballs via the GitHub Archive/REST API (`codeload.github.com`) or bare tree objects into memory / read-only scratch storage.

2. **Strict Input & Archive Validation**
   - Allowlist URL host (`github.com`), owner/repo slug format, and optional commit SHA / ref.
   - Enforce maximum archive download bytes, maximum decompressed size (zip-bomb / tar-bomb protection), and maximum file count.
   - Reject symlinks, hardlinks, device nodes, and path-traversal entries (`..` or leading `/`) while unpacking archives.
   - Skip binary blobs and oversized generated files while recording them explicitly as `skipped` in capability boundaries (never silently dropped).

3. **On-Demand, Budgeted Static Parsing**
   - Layer 0 (Manifest & File Tree): lightweight structural index only.
   - Layer 1+ (Module dependencies, symbol graph, control/data flow): computed only for requested paths/subsystems within explicit CPU, memory, and wall-clock timeouts.
   - If a budget is exceeded or a construct is unsupported, return partial results tagged with explicit epistemic status (`UNKNOWN` / `PARTIAL`, never fabricated `NONE`).
