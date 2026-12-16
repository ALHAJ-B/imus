# Headless ELK + SVG Dependency Graph Starter Template

A minimal, framework-free starter template for visualizing **Program / Data Dependence Graphs (PDG / DDG)** with nested `pi-block` cycle containers, edge type filtering (`def-use` vs. `memory`), label toggling (C source vs. LLVM IR), and a click-to-inspect detail panel.

---

## 1. Architecture Overview

* **Layout Engine (`elkjs`):** Runs headlessly on a hierarchical JSON graph (`children` inside `pi-block` groups) to compute `(x, y)` coordinates, group bounding boxes, and orthogonal edge bend points.
* **Renderer (Vanilla SVG):** Maps ELK's computed coordinates directly into `<rect>`, `<text>`, and `<path>` elements with zero UI framework dependencies.

---

## 2. Project Setup

Create a folder with two files (`index.html` and `graph.js`):

```bash
mkdir pdg-viewer && cd pdg-viewer
touch index.html graph.js
```

---

## 3. `index.html`

Save the following in `index.html`:

```html
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8" />
  <title>Headless ELK + SVG Dependency Graph</title>
  <style>
    body { font-family: system-ui, sans-serif; margin: 0; display: grid; grid-template-columns: 1fr 300px; height: 100vh; }
    main { display: flex; flex-direction: column; border-right: 1px solid #ddd; }
    header { padding: 10px; border-bottom: 1px solid #ddd; display: flex; gap: 8px; }
    svg { flex: 1; width: 100%; height: 100%; background: #fafafa; }
    aside { padding: 14px; font-size: 13px; overflow-y: auto; }
    pre { background: #f0f0f0; padding: 8px; border-radius: 4px; white-space: pre-wrap; }
    .node rect { fill: #fff; stroke: #333; stroke-width: 1.5; cursor: pointer; }
    .node.selected rect { stroke: #0066cc; stroke-width: 2.5; fill: #eef6ff; }
    .group rect { fill: rgba(0, 102, 204, 0.05); stroke: #0066cc; stroke-dasharray: 4 3; }
    .edge { fill: none; stroke: #555; stroke-width: 1.5; }
    .edge.memory { stroke: #c92a2a; stroke-dasharray: 5 4; }
    .edge.hidden { opacity: 0.08; }
    text { font-size: 12px; pointer-events: none; }
  </style>
</head>
<body>
  <main>
    <header>
      <button data-filter="all">All Edges</button>
      <button data-filter="def-use">Def-Use Only</button>
      <button data-filter="memory">Memory Only</button>
      <button id="toggle-label">Toggle C / IR</button>
    </header>
    <svg id="canvas">
      <defs>
        <marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="6" markerHeight="6" orient="auto">
          <path d="M 0 0 L 10 5 L 0 10 z" fill="#555" />
        </marker>
      </defs>
      <g id="viewport"></g>
    </svg>
  </main>

  <aside id="inspector">
    <strong>Inspector</strong>
    <p>Click any node to inspect its IR and dependencies.</p>
  </aside>

  <script src="https://cdn.jsdelivr.net/npm/elkjs@0.9.3/lib/elk.bundled.js"></script>
  <script src="./graph.js"></script>
</body>
</html>
```

---

## 4. `graph.js`

Save the following in `graph.js` (includes cached layout rendering so filter and label toggles run instantly without recomputing positions):

```javascript
const elk = new ELK();

const state = {
  filter: "all",
  labelMode: "c", // "c" | "ir"
  selectedId: null,
  cachedLayout: null
};

// 1. Hierarchical graph input (supports nested pi-blocks natively)
const elkGraph = {
  id: "root",
  layoutOptions: {
    "elk.algorithm": "layered",
    "elk.direction": "DOWN",
    "elk.hierarchyHandling": "INCLUDE_CHILDREN",
    "elk.spacing.nodeNode": "30",
    "elk.layered.spacing.nodeNodeBetweenLayers": "45"
  },
  children: [
    {
      id: "pi_1",
      label: "pi-block: Induction Cycle",
      isGroup: true,
      layoutOptions: { "elk.padding": "[top=28,left=14,bottom=14,right=14]" },
      children: [
        { id: "n1", width: 185, height: 38, c: "i = phi(1, i_next)", ir: "%.0 = phi i32 [1, %3], [%22, %21]" },
        { id: "n2", width: 185, height: 38, c: "i_next = i + 1", ir: "%22 = add nsw i32 %.0, 1" }
      ]
    },
    { id: "n3", width: 185, height: 38, c: "&b[i], &a[i], &b[i+1]", ir: "getelementptr inbounds i32..." },
    {
      id: "pi_2",
      label: "pi-block: Memory & Math",
      isGroup: true,
      layoutOptions: { "elk.padding": "[top=28,left=14,bottom=14,right=14]" },
      children: [
        { id: "n4", width: 185, height: 38, c: "a[i] = b[i] + 5", ir: "%10 = load; %11 = add; store" },
        { id: "n5", width: 185, height: 38, c: "b[i+1] = a[i] * 2", ir: "%16 = load; %17 = mul; store" }
      ]
    }
  ],
  edges: [
    { id: "e1", sources: ["n1"], targets: ["n2"], kind: "def-use" },
    { id: "e2", sources: ["n2"], targets: ["n1"], kind: "def-use" },
    { id: "e3", sources: ["n1"], targets: ["n3"], kind: "def-use" },
    { id: "e4", sources: ["n3"], targets: ["n4"], kind: "def-use" },
    { id: "e5", sources: ["n3"], targets: ["n5"], kind: "def-use" },
    { id: "e6", sources: ["n4"], targets: ["n5"], kind: "memory" },
    { id: "e7", sources: ["n5"], targets: ["n4"], kind: "memory" }
  ]
};

// 2. Render SVG from ELK's computed coordinates
function render(layout) {
  const vp = document.getElementById("viewport");
  vp.innerHTML = "";

  // Recursively draw groups and leaf nodes using accumulated (ox, oy)
  function drawNode(node, ox = 0, oy = 0) {
    const x = ox + (node.x || 0);
    const y = oy + (node.y || 0);

    if (node.id !== "root") {
      const g = document.createElementNS("http://www.w3.org/2000/svg", "g");
      g.setAttribute("class", `${node.isGroup ? "group" : "node"} ${state.selectedId === node.id ? "selected" : ""}`);
      g.setAttribute("transform", `translate(${x}, ${y})`);

      const rect = document.createElementNS("http://www.w3.org/2000/svg", "rect");
      rect.setAttribute("width", node.width);
      rect.setAttribute("height", node.height);
      rect.setAttribute("rx", 4);
      g.appendChild(rect);

      const text = document.createElementNS("http://www.w3.org/2000/svg", "text");
      text.setAttribute("x", node.isGroup ? 8 : node.width / 2);
      text.setAttribute("y", node.isGroup ? 16 : node.height / 2 + 4);
      if (!node.isGroup) text.setAttribute("text-anchor", "middle");
      text.textContent = node.isGroup ? node.label : node[state.labelMode];
      g.appendChild(text);

      if (!node.isGroup) {
        g.addEventListener("click", () => {
          state.selectedId = node.id;
          updateInspector(node);
          render(layout);
        });
      }
      vp.appendChild(g);
    }

    (node.children || []).forEach((child) => drawNode(child, x, y));
  }

  // Draw routed orthogonal edges
  function drawEdges(container, ox = 0, oy = 0) {
    const x = ox + (container.x || 0);
    const y = oy + (container.y || 0);

    (container.edges || []).forEach((edge) => {
      const sec = edge.sections?.[0];
      if (!sec) return;
      const pts = [sec.startPoint, ...(sec.bendPoints || []), sec.endPoint];
      const d = pts.map((p, i) => `${i === 0 ? "M" : "L"} ${x + p.x} ${y + p.y}`).join(" ");

      const path = document.createElementNS("http://www.w3.org/2000/svg", "path");
      const hidden = state.filter !== "all" && edge.kind !== state.filter;
      path.setAttribute("d", d);
      path.setAttribute("class", `edge ${edge.kind} ${hidden ? "hidden" : ""}`);
      path.setAttribute("marker-end", "url(#arrow)");
      vp.appendChild(path);
    });

    (container.children || []).forEach((child) => drawEdges(child, x, y));
  }

  drawNode(layout);
  drawEdges(layout);
}

// 3. Update Inspector Panel
function updateInspector(node) {
  const incoming = elkGraph.edges.filter((e) => e.targets[0] === node.id).map((e) => `${e.sources[0]} (${e.kind})`);
  const outgoing = elkGraph.edges.filter((e) => e.sources[0] === node.id).map((e) => `${e.targets[0]} (${e.kind})`);

  document.getElementById("inspector").innerHTML = `
    <strong>Node: ${node.id}</strong>
    <p><b>C Summary:</b> ${node.c}</p>
    <p><b>LLVM IR:</b></p><pre>${node.ir}</pre>
    <p><b>Incoming:</b> ${incoming.join(", ") || "None"}</p>
    <p><b>Outgoing:</b> ${outgoing.join(", ") || "None"}</p>
  `;
}

// 4. Wire Controls & Run Initial Layout
document.querySelectorAll("button[data-filter]").forEach((btn) => {
  btn.addEventListener("click", () => {
    state.filter = btn.dataset.filter;
    if (state.cachedLayout) render(state.cachedLayout);
  });
});

document.getElementById("toggle-label").addEventListener("click", () => {
  state.labelMode = state.labelMode === "c" ? "ir" : "c";
  if (state.cachedLayout) render(state.cachedLayout);
});

elk.layout(elkGraph).then((layout) => {
  state.cachedLayout = layout;
  render(layout);
});
```

---

## 5. How to Run & Extend

1. **Serve Locally:**
   ```bash
   python3 -m http.server 8080
   ```
   Open `http://localhost:8080` in your browser.
2. **Generate Graph Data from LLVM `opt`:**
   * Compile C to unoptimized IR:
     ```bash
     clang -O1 -Xclang -disable-llvm-passes -S -emit-llvm test.c -o test.ll
     ```
   * Dump DDG in `.dot` format:
     ```bash
     opt -passes="mem2reg,loop-simplify,dot-ddg" -disable-output test.ll
     ```
   * Convert the resulting `.dot` file into the `{ children, edges }` JSON schema above to visualize your own loops.
3. **Add Pan & Zoom:** Wrap `<g id="viewport">` with a lightweight pan/zoom helper (such as `svg-pan-zoom` or a `wheel` + `pointermove` SVG transform matrix) when working with larger functions.