# Graph UI Starter Plan: Headless ELK + Interactive Block Viewer

> **Status:** Saved idea / starter plan for later implementation.
> **Reference:** [headless_graph.md](./headless_graph.md)

---

## 1. Core Idea

Replace or complement force-directed node-link graphs with a **clean, layered, interactive block diagram** powered by **headless `elkjs` + vanilla SVG** (zero framework, zero build step):

- **Each node is an interactive block** (box with concise label, e.g., C summary or IR instruction/entity).
- **Compound grouping (`children`)** natively wraps related nodes inside dashed containers:
  - For LLVM DDG dumps: `pi-block` strongly connected component (SCC) cycles containing `single-instruction` / `multi-instruction` nodes.
  - For our own Core IR / CFG / PDG: `TRANSLATION_UNIT` → `FUNCTION_DEF` → `BasicBlock` (CFG) or SCC cycle groups (DFG/PDG).
- **Typed, orthogonal routed edges** with instant filtering (`def-use`, `memory`, `control`, `call`, `type-ref`) using cached ELK layouts.
- **Click-to-navigate**: clicking a block inspects its details and lets you jump directly to any incoming or outgoing neighbor block (with pan/zoom + highlight).

---

## 2. Adapting the LLVM DDG Model to `ai-code-reviewer`

| LLVM DDG Concept | `ai-code-reviewer` Equivalent | Visual Representation |
| :--- | :--- | :--- |
| `root` | Function entry / Translation Unit | Top-level container / entry block |
| `pi-block` (nested cycle group) | Loop SCC / Basic Block / Function scope | Dashed group container (`isGroup: true`) |
| `single-instruction` / `multi-instruction` | `IREntity` / `BasicBlock` statement slice | Interactive rectangular block |
| `[def-use]` edge | `IR_EDGE_DATA_DEPENDENCY` | Solid orthogonal arrow |
| `[memory]` edge | Memory / alias dependency edge | Dashed red orthogonal arrow |
| `[rooted]` / control edge | CFG branch (`EDGE_TRUE` / `EDGE_FALSE`) / `IR_EDGE_CALL` | Distinct color/style arrow |
| C source vs. LLVM IR toggle | Source snippet (`SourceRange`) vs. IR metadata (`IRType`, `TypeTable`) | Header toggle button |

---

## 3. Target Input Formats

1. **Primary (Core Engine):** Hierarchical JSON emitted by our C exporter (`ir_export_json` / future `cfg_export_json` / `pdg_export_json`), matching ELK's `children` + `edges` structure (or transformed in-browser from `schema.json`).
2. **Optional (Dev/Debug):** A small client-side parser for LLVM `opt -passes="print<ddg>"` text dumps (like `Node Address:0x...:pi-block`, `single-instruction`, `multi-instruction`, `[def-use]`, `[memory]`, `[rooted]`) so we can visually compare our DFG/PDG against LLVM's DDG on the same C fixtures.

---

## 4. Planned Features (Keep It Minimal & Intuitive)

1. **Interactive Block Navigation**
   - Click any block to select it and highlight its 1-hop incoming/outgoing edges (dimming unrelated nodes).
   - Clickable neighbor links inside the Inspector panel to step from node to node (with smooth pan/center).
   - Keyboard navigation (e.g., `Esc` to clear selection, arrow/tab or history back/forward).
2. **Pan & Zoom Viewport**
   - Mouse wheel zoom + click-drag pan on the SVG `<g id="viewport">`, plus a **Fit** button.
3. **Instant Filtering & View Toggles** *(reuses cached ELK layout — no re-layout lag)*
   - Edge kind filters: `All`, `Def-Use`, `Memory`, `Control`, `Call`.
   - Label mode toggle: `C Summary` vs. `IR`.
   - Collapsible group containers (optional v2).
4. **Inspector Sidebar**
   - Full instructions / IR fields (`id`, `type`, `type_repr`, `provenance`, `status`, `source_range`).
   - Clickable **Incoming** and **Outgoing** edge lists to traverse the graph.

---

## 5. Phased Implementation Order (When Ready)

1. **Phase A — Core ELK + SVG Viewer:** Build the `elkjs` + SVG renderer from [headless_graph.md](./headless_graph.md) with pan/zoom, cached layout, edge filtering, and click-to-navigate neighbor jumping.
2. **Phase B — Adapters:**
   - Adapter from our `schema.json` (and future CFG/PDG JSON) → ELK hierarchical graph.
   - Optional parser for raw LLVM `opt` DDG text dumps (paste or drop `.txt`).
3. **Phase C — Core Engine Integration:** Wire `ir_export_json` / `cfg_export_json` from C so running the analyzer can emit JSON directly for the viewer.
