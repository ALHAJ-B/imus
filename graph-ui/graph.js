const elk = typeof ELK === "undefined" ? null : new ELK();
const svgNs = "http://www.w3.org/2000/svg";

const ids = {
  root: "0x70cc79cc0",
  branchBack: "0x1010491e0",
  branchBody: "0x1010492a0",
  phi: "0x10104a1c0",
  increment: "0x101049240",
  test: "0x10103e840",
  bAddress: "0x1010422c0",
  aWriteAddress: "0x101041f80",
  aReadAddress: "0x101041550",
  bWriteAddress: "0x101044ce0",
  bLoad: "0x101042140",
  addFive: "0x1010421a0",
  aStore: "0x101041830",
  aLoad: "0x101045e00",
  multiply: "0x101045e60",
  bStore: "0x101047460"
};

const nodes = [
  {
    id: ids.root,
    title: "compute()",
    address: ids.root,
    kind: "root",
    c: "Entry to compute()",
    ir: "root",
    note: "The function entry anchors the loop graph and points to its loop-control blocks and induction cycle."
  },
  {
    id: ids.branchBack,
    title: "Loop backedge",
    address: ids.branchBack,
    kind: "single-instruction",
    c: "Loop increment / backedge",
    ir: "br label %21",
    note: "This branch returns control to the loop header after the current iteration."
  },
  {
    id: ids.branchBody,
    title: "Loop body entry",
    address: ids.branchBody,
    kind: "single-instruction",
    c: "Enter the loop body",
    ir: "br label %4",
    note: "This branch enters the body where the array loads, arithmetic, and stores are performed."
  },
  {
    id: "pi_1",
    title: "Induction Cycle",
    address: "0x101041430",
    kind: "pi-block",
    c: "Loop induction variable cycle",
    ir: "Induction variable phi and increment",
    note: "This strongly connected region carries the loop induction value from one iteration to the next.",
    children: [
      {
        id: ids.phi,
        title: "Induction variable",
        address: ids.phi,
        kind: "single-instruction",
        c: "int i = 1 (phi)",
        ir: "%.0 = phi i32 [ 1, %3 ], [ %22, %21 ]",
        note: "The phi instruction selects the initial value on the first iteration and the incremented value on later iterations."
      },
      {
        id: ids.increment,
        title: "Increment induction variable",
        address: ids.increment,
        kind: "single-instruction",
        c: "i++",
        ir: "%22 = add nsw i32 %.0, 1",
        note: "This increment feeds the induction phi on the next loop iteration, forming a loop-carried def-use cycle."
      }
    ]
  },
  {
    id: ids.test,
    title: "Loop condition",
    address: ids.test,
    kind: "multi-instruction",
    c: "i < n",
    ir: "%5 = icmp slt i32 %.0, %2\nbr i1 %5, label %7, label %6",
    note: "The induction value is compared with the loop bound to decide whether another iteration should run."
  },
  {
    id: ids.bAddress,
    title: "Address of b[i]",
    address: ids.bAddress,
    kind: "multi-instruction",
    c: "&b[i] (read)",
    ir: "%8 = sext i32 %.0 to i64\n%9 = getelementptr inbounds i32, ptr %1, i64 %8",
    note: "The induction variable is extended and used to calculate the address read by the first load."
  },
  {
    id: ids.aWriteAddress,
    title: "Address of a[i] for store",
    address: ids.aWriteAddress,
    kind: "multi-instruction",
    c: "&a[i] (write)",
    ir: "%12 = sext i32 %.0 to i64\n%13 = getelementptr inbounds i32, ptr %0, i64 %12",
    note: "This address calculation supplies the destination pointer for the store to a[i]."
  },
  {
    id: ids.aReadAddress,
    title: "Address of a[i] for load",
    address: ids.aReadAddress,
    kind: "multi-instruction",
    c: "&a[i] (read)",
    ir: "%14 = sext i32 %.0 to i64\n%15 = getelementptr inbounds i32, ptr %0, i64 %14",
    note: "This address calculation supplies the pointer for loading a[i] later in the iteration."
  },
  {
    id: ids.bWriteAddress,
    title: "Address of b[i + 1]",
    address: ids.bWriteAddress,
    kind: "multi-instruction",
    c: "&b[i + 1] (write)",
    ir: "%18 = add nsw i32 %.0, 1\n%19 = sext i32 %18 to i64\n%20 = getelementptr inbounds i32, ptr %1, i64 %19",
    note: "The loop index is advanced and used to form the destination address for b[i + 1]."
  },
  {
    id: "pi_2",
    title: "Memory & Computation Cycle",
    address: "0x101049300",
    kind: "pi-block",
    c: "Array loads, arithmetic, and stores",
    ir: "Loads and stores form memory-dependence cycles",
    note: "This region groups the loop's memory operations and arithmetic. Its red dashed edges represent possible memory hazards and loop-carried dependencies.",
    children: [
      {
        id: ids.bLoad,
        title: "Load b[i]",
        address: ids.bLoad,
        kind: "single-instruction",
        c: "tmp1 = b[i]",
        ir: "%10 = load i32, ptr %9, align 4",
        note: "Loads b[i] through the pointer computed by the b[i] address node."
      },
      {
        id: ids.addFive,
        title: "Add five",
        address: ids.addFive,
        kind: "single-instruction",
        c: "tmp2 = tmp1 + 5",
        ir: "%11 = add nsw i32 %10, 5",
        note: "Adds the constant 5 to the value loaded from b[i]."
      },
      {
        id: ids.aStore,
        title: "Store to a[i]",
        address: ids.aStore,
        kind: "single-instruction",
        c: "a[i] = tmp2",
        ir: "store i32 %11, ptr %13, align 4",
        note: "Writes the computed value to a[i]. Memory edges mark possible ordering and aliasing hazards."
      },
      {
        id: ids.aLoad,
        title: "Load a[i]",
        address: ids.aLoad,
        kind: "single-instruction",
        c: "tmp3 = a[i]",
        ir: "%16 = load i32, ptr %15, align 4",
        note: "Loads a[i] through the address calculated for the read. It participates in memory dependencies with both stores."
      },
      {
        id: ids.multiply,
        title: "Multiply by two",
        address: ids.multiply,
        kind: "single-instruction",
        c: "tmp4 = tmp3 * 2",
        ir: "%17 = mul nsw i32 %16, 2",
        note: "Multiplies the value loaded from a[i] by two before the final store."
      },
      {
        id: ids.bStore,
        title: "Store to b[i + 1]",
        address: ids.bStore,
        kind: "single-instruction",
        c: "b[i + 1] = tmp4",
        ir: "store i32 %17, ptr %20, align 4",
        note: "Writes the multiplied value to the next b element. The memory edges show potential loop-carried and aliasing hazards."
      }
    ]
  }
];

const edges = [];
function addEdge(source, target, kind, note) {
  edges.push({ id: `e${edges.length + 1}`, source, target, kind, note });
}

addEdge(ids.root, ids.branchBack, "rooted", "Function entry reaches the loop backedge block.");
addEdge(ids.root, ids.branchBody, "rooted", "Function entry reaches the loop body entry block.");
addEdge(ids.root, "pi_1", "rooted", "Function entry reaches the induction cycle.");

addEdge(ids.phi, ids.increment, "def-use", "The current induction value is used to calculate i + 1.");
addEdge(ids.increment, ids.phi, "def-use", "The incremented value is carried back to the induction phi.");
addEdge(ids.phi, ids.test, "def-use", "The induction value is used by the loop-bound comparison.");
addEdge(ids.phi, ids.bAddress, "def-use", "The induction value contributes to the address of b[i].");
addEdge(ids.phi, ids.aWriteAddress, "def-use", "The induction value contributes to the address of a[i] for the store.");
addEdge(ids.phi, ids.aReadAddress, "def-use", "The induction value contributes to the address of a[i] for the load.");
addEdge(ids.phi, ids.bWriteAddress, "def-use", "The induction value contributes to the address of b[i + 1].");

addEdge(ids.bAddress, ids.bLoad, "def-use", "The b[i] pointer is consumed by the load.");
addEdge(ids.bLoad, ids.addFive, "def-use", "The loaded b[i] value is consumed by the addition.");
addEdge(ids.addFive, ids.aStore, "def-use", "The computed sum is stored into a[i].");
addEdge(ids.aWriteAddress, ids.aStore, "def-use", "The a[i] destination pointer is consumed by the store.");
addEdge(ids.aReadAddress, ids.aLoad, "def-use", "The a[i] read pointer is consumed by the load.");
addEdge(ids.aLoad, ids.multiply, "def-use", "The loaded a[i] value is consumed by the multiplication.");
addEdge(ids.multiply, ids.bStore, "def-use", "The product is stored into b[i + 1].");
addEdge(ids.bWriteAddress, ids.bStore, "def-use", "The b[i + 1] destination pointer is consumed by the store.");

const memoryRelations = [
  [ids.aStore, ids.aLoad, "RAW / WAR on a[i]"],
  [ids.bStore, ids.bLoad, "Loop-carried RAW / WAR on b[i + 1] → b[i]"],
  [ids.aStore, ids.bStore, "Conservative WAW alias between *a and *b"],
  [ids.bLoad, ids.aStore, "Conservative WAR/RAW alias between b[i] and a[i]"],
  [ids.aLoad, ids.bStore, "Conservative WAR/RAW alias between a[i] and b[i + 1]"]
];
for (const [left, right, note] of memoryRelations) {
  addEdge(left, right, "memory", note);
  addEdge(right, left, "memory", note);
}

const state = {
  layout: null,
  filter: "all",
  labelMode: "c",
  selectedId: null,
  hoveredId: null,
  zoom: 1,
  panX: 0,
  panY: 0,
  dragging: false,
  hasPanned: false,
  lastPointerX: 0,
  lastPointerY: 0,
  nodeMap: new Map(),
  positions: new Map()
};

for (const node of nodes) {
  state.nodeMap.set(node.id, node);
  for (const child of node.children || []) state.nodeMap.set(child.id, child);
}

const canvas = document.getElementById("canvas");
const viewport = document.getElementById("viewport");
const inspector = document.getElementById("inspector");
const layoutStatus = document.getElementById("layoutStatus");

function createSvgElement(tag, attributes = {}) {
  const element = document.createElementNS(svgNs, tag);
  for (const [name, value] of Object.entries(attributes)) {
    element.setAttribute(name, String(value));
  }
  return element;
}

function appendSvgText(parent, text, attributes = {}) {
  const element = createSvgElement("text", attributes);
  element.textContent = text;
  parent.appendChild(element);
  return element;
}

function graphNode(node) {
  const size = node.kind === "root"
    ? { width: 310, height: 82 }
    : node.kind === "multi-instruction"
      ? { width: 360, height: 96 }
      : { width: 320, height: 82 };
  const elkNode = {
    id: node.id,
    width: size.width,
    height: size.height
  };
  if (node.children) {
    delete elkNode.width;
    delete elkNode.height;
    elkNode.children = node.children.map(graphNode);
    elkNode.edges = [];
    elkNode.layoutOptions = {
      "elk.padding": "[top=48,left=18,bottom=18,right=18]",
      "elk.spacing.nodeNode": "22"
    };
  }
  return elkNode;
}

function createElkGraph() {
  const children = nodes.map(graphNode);
  const groups = new Map();
  const parentById = new Map();
  for (const [index, node] of nodes.entries()) {
    if (!node.children) continue;
    groups.set(node.id, children[index]);
    for (const child of node.children) parentById.set(child.id, node.id);
  }

  const graphEdges = [];
  for (const edge of edges) {
    const elkEdge = {
      id: edge.id,
      sources: [edge.source],
      targets: [edge.target],
      kind: edge.kind
    };
    const sourceParent = parentById.get(edge.source) || null;
    const targetParent = parentById.get(edge.target) || null;
    if (sourceParent && sourceParent === targetParent) {
      groups.get(sourceParent).edges.push(elkEdge);
    } else {
      graphEdges.push(elkEdge);
    }
  }

  return {
    id: "ddg",
    layoutOptions: {
      "elk.algorithm": "layered",
      "elk.direction": "DOWN",
      "elk.hierarchyHandling": "INCLUDE_CHILDREN",
      "elk.edgeRouting": "ORTHOGONAL",
      "elk.spacing.nodeNode": "34",
      "elk.layered.spacing.nodeNodeBetweenLayers": "58",
      "elk.layered.cycleBreaking.strategy": "GREEDY"
    },
    children,
    edges: graphEdges
  };
}

function indexLayoutNodes(container, offsetX = 0, offsetY = 0) {
  for (const node of container.children || []) {
    const x = offsetX + (node.x || 0);
    const y = offsetY + (node.y || 0);
    state.positions.set(node.id, {
      x,
      y,
      width: node.width || 0,
      height: node.height || 0
    });
    indexLayoutNodes(node, x, y);
  }
}

function drawGroup(node, x, y, isSelected) {
  const group = createSvgElement("g", {
    class: `graph-node pi-group ${isSelected ? "selected" : ""}`,
    transform: `translate(${x} ${y})`,
    tabindex: "0",
    role: "button",
    "aria-label": `${node.title}, pi-block ${node.address}`
  });
  group.appendChild(createSvgElement("rect", {
    class: "group-boundary",
    width: node.width,
    height: node.height,
    rx: 10
  }));
  const pillWidth = 75 + node.address.length * 5.2;
  group.appendChild(createSvgElement("rect", {
    class: "group-pill",
    x: 14,
    y: 10,
    width: pillWidth,
    height: 22,
    rx: 11
  }));
  appendSvgText(group, `pi-block • ${node.address}`, {
    class: "group-pill-text",
    x: 24,
    y: 24
  });
  appendSvgText(group, node.title, {
    class: "group-address",
    x: 18,
    y: 43
  });
  addNodeInteractions(group, node);
  viewport.appendChild(group);
  for (const child of node.children || []) drawNode(child, x, y);
}

function drawNode(node, offsetX = 0, offsetY = 0) {
  const position = state.positions.get(node.id);
  if (!position) return;
  const x = position.x;
  const y = position.y;
  if (node.kind === "pi-block") {
    drawGroup(node, x, y, state.selectedId === node.id);
    return;
  }

  const kindClass = node.kind === "root"
    ? "root-node"
    : node.kind === "multi-instruction"
      ? "multi-instruction"
      : "single-instruction";
  const group = createSvgElement("g", {
    class: `graph-node ${kindClass} ${state.selectedId === node.id ? "selected" : ""}`,
    transform: `translate(${x} ${y})`,
    tabindex: "0",
    role: "button",
    "aria-label": `${node.title}, ${node.address}`
  });
  const width = position.width;
  const height = position.height;
  group.appendChild(createSvgElement("rect", {
    class: "node-card",
    x: 0,
    y: 0,
    width,
    height,
    rx: 6
  }));
  if (node.kind !== "root") {
    group.appendChild(createSvgElement("rect", {
      class: "node-stripe",
      x: 0,
      y: 5,
      width: 4,
      height: height - 10,
      rx: 2
    }));
  }

  appendSvgText(group, node.address, {
    class: "node-address-svg",
    x: 13,
    y: 20
  });
  const category = node.kind === "root"
    ? "root"
    : node.kind === "multi-instruction" ? "multi" : "single";
  const badgeWidth = category === "multi" ? 43 : 39;
  const badgeX = width - badgeWidth - 11;
  const badge = createSvgElement("g", { class: "node-category" });
  const badgeFill = node.kind === "root"
    ? "#334155"
    : node.kind === "multi-instruction" ? "#f3e8ff" : "#e0f2fe";
  badge.appendChild(createSvgElement("rect", {
    x: badgeX,
    y: 8,
    width: badgeWidth,
    height: 17,
    rx: 8.5,
    fill: badgeFill
  }));
  appendSvgText(badge, category, {
    class: "node-kind-svg",
    x: badgeX + badgeWidth / 2,
    y: 19.5,
    "text-anchor": "middle",
    fill: node.kind === "root" ? "#cbd5e1" : node.kind === "multi-instruction" ? "#7e22ce" : "#0369a1"
  });
  group.appendChild(badge);

  const label = state.labelMode === "c" ? node.c : node.ir;
  const maxLength = Math.floor((width - 26) / 6.8);
  const visibleLabel = label.length > maxLength
    ? `${label.slice(0, Math.max(1, maxLength - 1))}…`
    : label;
  appendSvgText(group, visibleLabel, {
    class: "node-label-svg",
    x: 13,
    y: node.kind === "root" ? 55 : 58
  });
  addNodeInteractions(group, node);
  viewport.appendChild(group);
}

function addNodeInteractions(element, node) {
  element.addEventListener("mouseenter", () => {
    state.hoveredId = node.id;
    updateEdgeEmphasis();
  });
  element.addEventListener("mouseleave", () => {
    state.hoveredId = null;
    updateEdgeEmphasis();
  });
  element.addEventListener("click", event => {
    event.stopPropagation();
    selectNode(node.id);
  });
  element.addEventListener("keydown", event => {
    if (event.key === "Enter" || event.key === " ") {
      event.preventDefault();
      selectNode(node.id);
    }
  });
}

function drawEdges(container, offsetX = 0, offsetY = 0) {
  const x = offsetX + (container.x || 0);
  const y = offsetY + (container.y || 0);
  for (const edge of container.edges || []) {
    for (const section of edge.sections || []) {
      const points = [section.startPoint, ...(section.bendPoints || []), section.endPoint];
      const d = points
        .map((point, index) => `${index === 0 ? "M" : "L"} ${x + point.x} ${y + point.y}`)
        .join(" ");
      const path = createSvgElement("path", {
        id: edge.id,
        d,
        class: `graph-edge ${edge.kind}`,
        "data-source": edge.sources?.[0] || "",
        "data-target": edge.targets?.[0] || "",
        "data-kind": edge.kind,
        "marker-end": `url(#arrowhead-${edge.kind})`
      });
      path.addEventListener("click", event => {
        event.stopPropagation();
        const detail = edges.find(item => item.id === edge.id);
        if (detail) showEdgeInspector(detail);
      });
      viewport.appendChild(path);
    }
  }
  for (const child of container.children || []) drawEdges(child, x, y);
}

function render(layout) {
  if (!layout) return;
  viewport.replaceChildren();
  drawEdges(layout);
  for (const node of nodes) drawNode(node);
  updateViewport();
  applyEdgeFilter();
  updateEdgeEmphasis();
}

function updateViewport() {
  const width = canvas.clientWidth || 1;
  const height = canvas.clientHeight || 1;
  canvas.setAttribute("viewBox", `0 0 ${width} ${height}`);
  viewport.setAttribute("transform", `translate(${state.panX} ${state.panY}) scale(${state.zoom})`);
}

function fitGraph() {
  if (!state.layout) return;
  const width = canvas.clientWidth || 1;
  const height = canvas.clientHeight || 1;
  const padding = 44;
  state.zoom = Math.max(.12, Math.min(
    1.15,
    (width - padding * 2) / Math.max(state.layout.width, 1),
    (height - padding * 2) / Math.max(state.layout.height, 1)
  ));
  state.panX = (width - state.layout.width * state.zoom) / 2;
  state.panY = (height - state.layout.height * state.zoom) / 2;
  render(state.layout);
}

function zoomAt(factor, x, y) {
  const nextZoom = Math.min(3, Math.max(.12, state.zoom * factor));
  const graphX = (x - state.panX) / state.zoom;
  const graphY = (y - state.panY) / state.zoom;
  state.zoom = nextZoom;
  state.panX = x - graphX * nextZoom;
  state.panY = y - graphY * nextZoom;
  updateViewport();
  updateZoomButtons();
}

function updateZoomButtons() {
  document.getElementById("zoomOut").disabled = state.zoom <= .12;
  document.getElementById("zoomIn").disabled = state.zoom >= 3;
}

function applyEdgeFilter() {
  for (const path of viewport.querySelectorAll(".graph-edge")) {
    path.classList.toggle("hidden", state.filter !== "all" && path.dataset.kind !== state.filter);
  }
  updateEdgeEmphasis();
}

function updateEdgeEmphasis() {
  const hovered = state.hoveredId ? new Set([state.hoveredId]) : null;
  if (hovered) {
    function addDescendants(node) {
      for (const child of node.children || []) {
        hovered.add(child.id);
        addDescendants(child);
      }
    }
    addDescendants(state.nodeMap.get(state.hoveredId));
  }
  for (const path of viewport.querySelectorAll(".graph-edge")) {
    const visible = !path.classList.contains("hidden");
    const incident = visible && hovered
      && (hovered.has(path.dataset.source) || hovered.has(path.dataset.target));
    path.classList.toggle("highlighted", Boolean(incident));
    path.classList.toggle("dimmed", Boolean(state.hoveredId && visible && !incident));
  }
}

function selectNode(id, focus = false) {
  const node = state.nodeMap.get(id);
  if (!node) return;
  state.selectedId = id;
  renderInspector(node);
  render(state.layout);
  if (focus) focusNode(id);
}

function focusNode(id) {
  const position = state.positions.get(id);
  if (!position) return;
  const centerX = canvas.clientWidth / 2;
  const centerY = canvas.clientHeight / 2;
  state.panX = centerX - (position.x + position.width / 2) * state.zoom;
  state.panY = centerY - (position.y + position.height / 2) * state.zoom;
  updateViewport();
}

function nodeLabel(node) {
  if (!node) return "Unknown node";
  return node.kind === "pi-block" ? `pi-block · ${node.title}` : node.title;
}

function dependencyEdges(node, direction) {
  const related = new Set([node.id]);
  function addDescendants(item) {
    for (const child of item.children || []) {
      related.add(child.id);
      addDescendants(child);
    }
  }
  addDescendants(node);
  return edges.filter(edge => direction === "incoming"
    ? related.has(edge.target) && !related.has(edge.source)
    : related.has(edge.source) && !related.has(edge.target)
  );
}

function makeSection(title) {
  const section = document.createElement("section");
  section.className = "inspector-section";
  const heading = document.createElement("h3");
  heading.className = "section-label";
  heading.textContent = title;
  section.appendChild(heading);
  return section;
}

function makeCodeCard(label, code, variant) {
  const card = document.createElement("div");
  card.className = `code-card ${variant}`;
  const header = document.createElement("div");
  header.className = "code-card-header";
  header.textContent = label;
  const content = document.createElement("code");
  content.textContent = code;
  card.append(header, content);
  return card;
}

function makeDependencies(node, direction) {
  const title = direction === "incoming" ? "Incoming dependencies" : "Outgoing dependencies";
  const section = makeSection(title);
  const list = document.createElement("ul");
  list.className = "dependency-list";
  const relatedEdges = dependencyEdges(node, direction);

  if (relatedEdges.length === 0) {
    const empty = document.createElement("span");
    empty.className = "dependency-empty";
    empty.textContent = "None";
    section.appendChild(empty);
    return section;
  }

  for (const edge of relatedEdges) {
    const relatedId = direction === "incoming" ? edge.source : edge.target;
    const relatedNode = state.nodeMap.get(relatedId);
    const item = document.createElement("li");
    const button = document.createElement("button");
    button.className = "dependency-link";
    button.type = "button";
    button.title = `${edge.kind}: ${nodeLabel(relatedNode)}`;
    const name = document.createElement("span");
    name.className = "dependency-name";
    name.textContent = nodeLabel(relatedNode);
    const meta = document.createElement("span");
    meta.className = "dependency-meta";
    meta.textContent = `${edge.kind} · ${relatedNode?.address || relatedId}`;
    button.append(name, meta);
    button.addEventListener("click", () => selectNode(relatedId, true));
    item.appendChild(button);
    list.appendChild(item);
  }
  section.appendChild(list);
  return section;
}

function renderInspector(node) {
  inspector.replaceChildren();
  const header = document.createElement("div");
  header.className = "inspector-header";
  const titleRow = document.createElement("div");
  titleRow.className = "inspector-title-row";
  const title = document.createElement("h2");
  title.className = "inspector-title";
  title.textContent = node.title;
  const badge = document.createElement("span");
  badge.className = "category-badge";
  badge.textContent = node.kind;
  titleRow.append(title, badge);
  const address = document.createElement("code");
  address.className = "node-address";
  address.textContent = node.address;
  header.append(titleRow, address);
  inspector.appendChild(header);

  const source = makeSection("C source equivalent");
  source.appendChild(makeCodeCard("C SOURCE", node.c, "source"));
  inspector.appendChild(source);

  const ir = makeSection("LLVM IR instructions");
  ir.appendChild(makeCodeCard("LLVM IR", node.ir, "ir"));
  inspector.appendChild(ir);

  const note = makeSection("Why it matters / compiler note");
  const noteContent = document.createElement("div");
  noteContent.className = "compiler-note";
  noteContent.textContent = node.note;
  note.appendChild(noteContent);
  inspector.appendChild(note);

  const dependencies = document.createElement("div");
  dependencies.className = "dependency-columns";
  dependencies.append(
    makeDependencies(node, "incoming"),
    makeDependencies(node, "outgoing")
  );
  inspector.appendChild(dependencies);
}

function showEdgeInspector(edge) {
  inspector.replaceChildren();
  const header = document.createElement("div");
  header.className = "inspector-header";
  const title = document.createElement("h2");
  title.className = "inspector-title";
  title.textContent = `${edge.kind} dependency`;
  header.appendChild(title);
  inspector.appendChild(header);

  const note = makeSection("Dependency meaning");
  const explanation = document.createElement("div");
  explanation.className = "compiler-note";
  explanation.textContent = edge.note;
  note.appendChild(explanation);
  inspector.appendChild(note);

  for (const [label, id] of [["Source", edge.source], ["Target", edge.target]]) {
    const section = makeSection(label);
    const node = state.nodeMap.get(id);
    const button = document.createElement("button");
    button.className = "dependency-link";
    button.type = "button";
    const name = document.createElement("span");
    name.className = "dependency-name";
    name.textContent = nodeLabel(node);
    const address = document.createElement("span");
    address.className = "dependency-meta";
    address.textContent = node?.address || id;
    button.append(name, address);
    button.addEventListener("click", () => selectNode(id, true));
    section.appendChild(button);
    inspector.appendChild(section);
  }
}

function clearSelection() {
  state.selectedId = null;
  inspector.innerHTML = "";
  const empty = document.createElement("div");
  empty.className = "empty-state";
  const icon = document.createElement("div");
  icon.className = "empty-icon";
  icon.setAttribute("aria-hidden", "true");
  icon.textContent = "⌘";
  const prompt = document.createElement("p");
  prompt.textContent = "Click any node or pi-block to inspect its LLVM IR, C mapping, and dependency edges.";
  empty.append(icon, prompt);
  inspector.appendChild(empty);
  render(state.layout);
}

function setSegmentedActive(container, attribute, value) {
  for (const button of container.querySelectorAll("button")) {
    const active = button.dataset[attribute] === value;
    button.classList.toggle("active", active);
    button.setAttribute("aria-pressed", String(active));
  }
}

document.querySelectorAll("#edgeFilter button").forEach(button => {
  button.addEventListener("click", () => {
    state.filter = button.dataset.filter;
    setSegmentedActive(document.getElementById("edgeFilter"), "filter", state.filter);
    applyEdgeFilter();
  });
});

document.querySelectorAll("#labelMode button").forEach(button => {
  button.addEventListener("click", () => {
    state.labelMode = button.dataset.label;
    setSegmentedActive(document.getElementById("labelMode"), "label", state.labelMode);
    render(state.layout);
  });
});

document.getElementById("zoomIn").addEventListener("click", () => {
  zoomAt(1.2, canvas.clientWidth / 2, canvas.clientHeight / 2);
});
document.getElementById("zoomOut").addEventListener("click", () => {
  zoomAt(1 / 1.2, canvas.clientWidth / 2, canvas.clientHeight / 2);
});
document.getElementById("resetZoom").addEventListener("click", fitGraph);

canvas.addEventListener("wheel", event => {
  event.preventDefault();
  const bounds = canvas.getBoundingClientRect();
  zoomAt(
    event.deltaY < 0 ? 1.1 : 1 / 1.1,
    event.clientX - bounds.left,
    event.clientY - bounds.top
  );
}, { passive: false });

canvas.addEventListener("pointerdown", event => {
  if (event.button !== 0 || event.target.closest(".graph-node, .graph-edge")) return;
  state.dragging = true;
  state.hasPanned = false;
  state.lastPointerX = event.clientX;
  state.lastPointerY = event.clientY;
  canvas.classList.add("panning");
  canvas.setPointerCapture(event.pointerId);
});
canvas.addEventListener("pointermove", event => {
  if (!state.dragging) return;
  if (event.clientX !== state.lastPointerX || event.clientY !== state.lastPointerY) {
    state.hasPanned = true;
  }
  state.panX += event.clientX - state.lastPointerX;
  state.panY += event.clientY - state.lastPointerY;
  state.lastPointerX = event.clientX;
  state.lastPointerY = event.clientY;
  updateViewport();
});
function stopPanning() {
  state.dragging = false;
  canvas.classList.remove("panning");
}
canvas.addEventListener("pointerup", stopPanning);
canvas.addEventListener("pointercancel", stopPanning);
canvas.addEventListener("click", event => {
  if (event.target === canvas || event.target === viewport) {
    if (!state.hasPanned) clearSelection();
    state.hasPanned = false;
  }
});

async function loadGraph() {
  if (!elk) throw new Error("ELK.js failed to load. Check network access and reload.");
  layoutStatus.textContent = "Calculating hierarchical layout…";
  state.layout = await elk.layout(createElkGraph());
  state.positions.clear();
  indexLayoutNodes(state.layout);
  layoutStatus.textContent = `${state.nodeMap.size} nodes · ${edges.length} dependencies`;
  fitGraph();
}

loadGraph().catch(error => {
  layoutStatus.textContent = error instanceof Error ? error.message : String(error);
  layoutStatus.classList.add("error");
  console.error(error);
});
window.addEventListener("resize", fitGraph);
