# IMUS Hierarchical Program Analysis Graph Explorer

`analysis.html` is the multi-level repository, module, file, symbol, and function graph explorer powered by `elkjs` and vanilla SVG. (`index.html` remains the standalone hardcoded LLVM DDG prototype.)

## Exploration Hierarchy

1. **Repository Overview:** Directory-derived module dependencies, syntactic `#include` file graphs, cross-file semantic dependency graphs, and the repository-wide interprocedural call graph.
2. **Module Relationships:** Compound module containers showing internal `.h`/`.c` files alongside 1-hop external neighbor files/modules and module-scoped call subgraphs.
3. **File & Symbol Relationships:** 1-hop file dependency neighborhoods (including system `<...>` and `UNRESOLVED` `#include`s), file symbol/record containers (`STRUCT_DEF` / `UNION_DEF` / `ENUM_DEF` with member fields), `DECLARES` reconciliation links, `TYPE_REF` edges, `GLOBAL_REF` / `FUNC_REF` uses, and caller/callee neighborhoods.
4. **Function-Level Analysis:** Intraprocedural **CFG**, **DFG**, and **PDG** views loaded on demand from `functions/fn_<EntityID>.json`, with cross-function `"Open Callee Graph"` drill-through and context-preserving breadcrumb / `← Back` navigation (`Alt+Left`).

Only graph views backed by extracted/analyzed data are offered in the `Graph` selector (`UNKNOWN` / `UNANALYZED` passes stay hidden rather than appearing as empty graphs).

## Run Locally

Serve the repository so the page can load `elkjs` from its CDN:

```bash
python3 -m http.server 8080
```

Open `http://localhost:8080/graph-ui/analysis.html` and load data in any of three ways:

- **Open Folder (Two-Tier Export Directory):** Click **Open Folder** and select an output directory emitted by `analysis_export_directory()` (containing `project.analysis.json` and `functions/fn_<EntityID>.json`).
- **URL Parameter:** Open `analysis.html?project=../build-lima/os_programs_graphs/clang/project.analysis.json` (or `?graph=...` for a single-function bundle).
- **Open JSON (Single File):** Click **Open JSON** to inspect a standalone `.analysis.json` function bundle, legacy `.pdg.json` export, or `sample_ir.json`.
