# Project Analysis Graph Viewer

`index.html` is the interactive LLVM dependence-graph prototype. `analysis.html` displays project-analysis exports, including independent CFG, DFG, and PDG views from a single bundle.

## Run locally

Serve the repository so the page can load ELK.js from its CDN:

```bash
python3 -m http.server 8080
```

Open `http://localhost:8080/graph-ui/analysis.html` and load an exported `.analysis.json` bundle. The graph selector switches among CFG, DFG, and PDG; edge filters and label modes update the current view. Drag the canvas to pan, scroll to zoom, and use Fit/Reset for navigation. Select a node or edge to inspect source details and traverse dependencies. The searchable symbol table is docked at the lower-left of the canvas.

Run `make BUILD_DIR=build-lima OS_PROGRAMS_ROOT=../../os_programs test_os_programs` from the analyzer repository to ingest the target project and export representative bundles under `build-lima/os_programs_graphs/`. A generated bundle can also be opened directly with `analysis.html?graph=../build-lima/os_programs_graphs/clang_my_malloc.analysis.json`. `sample_ir.json` remains a fixture for the earlier generic IR viewer.
