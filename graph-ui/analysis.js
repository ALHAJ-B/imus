const svgNs = "http://www.w3.org/2000/svg";
const canvas = document.getElementById("canvas");
const viewport = document.getElementById("viewport");
const inspector = document.getElementById("inspector");
const status = document.getElementById("status");
const graphSelect = document.getElementById("graph-kind");
const edgeFilter = document.getElementById("edge-filter");
const labelMode = document.getElementById("label-mode");
const fileInput = document.getElementById("file-input");
const symbolSearch = document.getElementById("symbol-search");
const symbolList = document.getElementById("symbol-list");
const nodeElements = new Map();
const nodePositions = new Map();
let bundle = null;
let activeGraph = null;
let activeKind = "";
let transform = { x: 0, y: 0, scale: 1 };
let panStart = null;

function svg(tag, attributes = {}) {
  const element = document.createElementNS(svgNs, tag);
  for (const [key, value] of Object.entries(attributes)) element.setAttribute(key, value);
  return element;
}

function setTransform() {
  viewport.setAttribute("transform", `translate(${transform.x} ${transform.y}) scale(${transform.scale})`);
}

function category(kind) {
  if (kind === "MEMORY_DEPENDENCY") return "memory";
  if (kind === "CONTROL_DEPENDENCY") return "control";
  if (kind === "CONTROL_FLOW") return "flow";
  return "data";
}

function graphNodes(graph) {
  return graph.entities.filter(entity => entity.type !== "FUNCTION_DEF");
}

function locationFor(entity) {
  const range = entity.source_range;
  if (!range) return "No source location";
  const file = bundle.files.find(candidate => Number(candidate.id) === Number(range.file_id));
  if (!file) return `File ${range.file_id}:${range.start_line}`;
  return `${file.path}:${range.start_line}:${range.start_col}`;
}

function addSection(parent, label, content) {
  const section = document.createElement("section");
  section.className = "section";
  const heading = document.createElement("h3");
  heading.textContent = label;
  section.append(heading, content);
  parent.appendChild(section);
}

function addProperties(parent, entries) {
  const list = document.createElement("dl");
  for (const [label, value] of entries) {
    const term = document.createElement("dt");
    const detail = document.createElement("dd");
    term.textContent = label;
    detail.textContent = value == null || value === "" ? "—" : String(value);
    list.append(term, detail);
  }
  parent.appendChild(list);
}

function centerNode(node) {
  const position = nodePositions.get(String(node.id));
  if (!position) return;
  const bounds = canvas.getBoundingClientRect();
  transform.x = bounds.width / 2 - (position.x + position.width / 2) * transform.scale;
  transform.y = bounds.height / 2 - (position.y + position.height / 2) * transform.scale;
  setTransform();
}

function selectEdge(edge, graph = activeGraph) {
  const source = graph.entities.find(entity => String(entity.id) === String(edge.source_id));
  const target = graph.entities.find(entity => String(entity.id) === String(edge.target_id));
  inspector.replaceChildren();
  const title = document.createElement("h2");
  title.textContent = edge.kind || "Edge";
  inspector.appendChild(title);
  addProperties(inspector, [
    ["Edge", edge.id],
    ["Kind", edge.kind],
    ["Certainty", edge.certainty],
    ["Operand", edge.has_operand_index ? edge.operand_index : null],
    ["Back edge", edge.is_back_edge == null ? null : edge.is_back_edge]
  ]);
  const links = document.createElement("div");
  links.className = "links";
  for (const [label, entity] of [["Source", source], ["Target", target]]) {
    if (!entity) continue;
    const button = document.createElement("button");
    button.textContent = `${label}: ${entity.name || entity.type} (#${entity.id})`;
    button.addEventListener("click", () => selectNode(entity, graph, true));
    links.appendChild(button);
  }
  addSection(inspector, "Endpoints", links);
}

function selectNode(node, graph = activeGraph, focus = false) {
  for (const element of nodeElements.values()) element.classList.remove("selected");
  nodeElements.get(String(node.id))?.classList.add("selected");
  if (focus) centerNode(node);
  inspector.replaceChildren();
  const title = document.createElement("h2");
  title.textContent = node.name || node.type || `Node ${node.id}`;
  inspector.appendChild(title);
  addProperties(inspector, [
    ["Node", node.id],
    ["Kind", node.type],
    ["Location", locationFor(node)],
    ["Block", node.block_id],
    ["Variable", symbolName(node.variable_id)],
    ["Operation", node.operation || node.pdg_kind || node.block_kind]
  ]);
  if (node.source_text) {
    const source = document.createElement("pre");
    source.textContent = node.source_text.trim();
    addSection(inspector, "Source", source);
  }
  const incoming = graph.edges.filter(edge => String(edge.target_id) === String(node.id));
  const outgoing = graph.edges.filter(edge => String(edge.source_id) === String(node.id));
  for (const [label, edges, otherId] of [
    ["Incoming dependencies", incoming, "source_id"],
    ["Outgoing dependencies", outgoing, "target_id"]
  ]) {
    const links = document.createElement("div");
    links.className = "links";
    if (!edges.length) {
      const empty = document.createElement("span");
      empty.className = "muted";
      empty.textContent = "None";
      links.appendChild(empty);
    }
    for (const edge of edges) {
      const related = graph.entities.find(entity => String(entity.id) === String(edge[otherId]));
      if (!related) continue;
      const button = document.createElement("button");
      button.textContent = `${edge.kind}: ${related.name || related.type} (#${related.id})`;
      button.addEventListener("click", () => selectNode(related, graph, true));
      links.appendChild(button);
    }
    addSection(inspector, label, links);
  }
}

function symbolName(id) {
  if (id == null || Number(id) === 0) return null;
  const symbol = bundle?.symbols?.find(candidate => String(candidate.id) === String(id));
  return symbol?.name || id;
}

function selectSymbol(symbol) {
  inspector.replaceChildren();
  const title = document.createElement("h2");
  title.textContent = symbol.name || `Symbol ${symbol.id}`;
  inspector.appendChild(title);
  addProperties(inspector, [
    ["Symbol ID", symbol.id],
    ["Kind", symbol.type],
    ["Linkage", symbol.linkage],
    ["Storage", symbol.storage_class],
    ["Type ID", symbol.type_id],
    ["Definition", symbol.definition_id],
    ["Location", locationFor(symbol)]
  ]);
  const candidates = graphNodes(activeGraph).filter(node =>
    String(node.variable_id) === String(symbol.id) ||
    String(node.ir_entity_id) === String(symbol.id));
  if (candidates.length) {
    const links = document.createElement("div");
    links.className = "links";
    for (const node of candidates) {
      const button = document.createElement("button");
      button.textContent = `${node.name || node.type} (#${node.id})`;
      button.addEventListener("click", () => selectNode(node, activeGraph, true));
      links.appendChild(button);
    }
    addSection(inspector, "Related graph nodes", links);
  }
}

function renderSymbols() {
  const query = symbolSearch.value.trim().toLowerCase();
  const symbols = (bundle?.symbols || []).filter(symbol =>
    `${symbol.name || ""} ${symbol.type || ""} ${symbol.linkage || ""}`
      .toLowerCase().includes(query));
  symbolList.replaceChildren();
  if (!symbols.length) {
    const empty = document.createElement("p");
    empty.className = "muted";
    empty.style.padding = "0 8px";
    empty.textContent = bundle ? "No matching symbols." : "Load a bundle to list symbols.";
    symbolList.appendChild(empty);
    return;
  }
  for (const symbol of symbols) {
    const row = document.createElement("button");
    row.className = "symbol-row";
    const name = document.createElement("span");
    name.className = "symbol-name";
    name.textContent = symbol.name || `(symbol ${symbol.id})`;
    const meta = document.createElement("span");
    meta.className = "symbol-meta";
    meta.textContent = symbol.type || "";
    row.append(name, meta);
    row.addEventListener("click", () => selectSymbol(symbol));
    symbolList.appendChild(row);
  }
}

function setStatus(text, isError = false) {
  status.textContent = text;
  status.classList.toggle("error", isError);
}

function fitGraph(width, height) {
  const bounds = canvas.getBoundingClientRect();
  const margin = 52;
  transform.scale = Math.min(
    (bounds.width - margin * 2) / Math.max(width, 1),
    (bounds.height - margin * 2) / Math.max(height, 1),
    1
  );
  transform.scale = Math.max(transform.scale, 0.03);
  transform.x = (bounds.width - width * transform.scale) / 2;
  transform.y = (bounds.height - height * transform.scale) / 2;
  setTransform();
}

function labelFor(entity) {
  if (labelMode.value === "source" && entity.source_text) {
    return entity.source_text.trim().replace(/\s+/g, " ");
  }
  return entity.name || entity.operation || entity.type;
}

async function renderGraph(kind) {
  if (typeof ELK === "undefined") {
    throw new Error("ELK.js did not load; serve the viewer with internet access.");
  }
  const graph = bundle.graphs?.[kind] || bundle;
  if (!graph || !Array.isArray(graph.entities) || !Array.isArray(graph.edges)) {
    throw new Error(`The ${kind} graph is missing nodes or edges.`);
  }
  const entities = graphNodes(graph);
  if (!entities.length) throw new Error(`The ${kind} graph contains no nodes.`);
  const ids = new Set(entities.map(entity => String(entity.id)));
  const edges = graph.edges.filter(edge =>
    ids.has(String(edge.source_id)) && ids.has(String(edge.target_id)));
  const categories = [...new Set(edges.map(edge => category(edge.kind)))];
  edgeFilter.replaceChildren();
  const allOption = document.createElement("option");
  allOption.value = "all";
  allOption.textContent = "All edges";
  edgeFilter.appendChild(allOption);
  for (const key of categories) {
    const option = document.createElement("option");
    option.value = key;
    option.textContent = ({
      data: "Data dependencies",
      memory: "Memory dependencies",
      control: "Control dependencies",
      flow: "Control flow"
    })[key];
    edgeFilter.appendChild(option);
  }
  edgeFilter.disabled = categories.length === 0;
  labelMode.disabled = false;
  graphSelect.disabled = false;
  document.getElementById("fit-button").disabled = false;
  document.getElementById("reset-button").disabled = false;

  const elkGraph = {
    id: kind.toLowerCase(),
    layoutOptions: {
      "elk.algorithm": "layered",
      "elk.direction": "RIGHT",
      "elk.edgeRouting": "ORTHOGONAL",
      "elk.spacing.nodeNode": "22",
      "elk.layered.spacing.nodeNodeBetweenLayers": "44"
    },
    children: entities.map(entity => ({
      id: String(entity.id),
      width: kind === "CFG" ? 205 : 225,
      height: 72
    })),
    edges: edges.map(edge => ({
      id: String(edge.id),
      sources: [String(edge.source_id)],
      targets: [String(edge.target_id)]
    }))
  };
  const layout = await new ELK().layout(elkGraph);
  viewport.replaceChildren();
  nodeElements.clear();
  nodePositions.clear();
  const laidOutNodes = new Map((layout.children || []).map(node => [node.id, node]));
  const entityById = new Map(entities.map(entity => [String(entity.id), entity]));
  const edgeById = new Map(edges.map(edge => [String(edge.id), edge]));

  for (const laidOutEdge of layout.edges || []) {
    const edge = edgeById.get(laidOutEdge.id);
    if (!edge) continue;
    const edgeCategory = category(edge.kind);
    for (const section of laidOutEdge.sections || []) {
      const points = [section.startPoint, ...(section.bendPoints || []), section.endPoint];
      const d = points.map((point, index) =>
        `${index ? "L" : "M"} ${point.x} ${point.y}`).join(" ");
      const path = svg("path", {
        d,
        class: `edge ${edgeCategory}`,
        "marker-end": `url(#arrow-${edgeCategory})`
      });
      path.addEventListener("click", event => {
        event.stopPropagation();
        selectEdge(edge, graph);
      });
      viewport.appendChild(path);
    }
  }

  for (const entity of entities) {
    const position = laidOutNodes.get(String(entity.id));
    if (!position) continue;
    const isEntry = entity.type.includes("ENTRY");
    const isControl = entity.type.includes("CONTROL") ||
      entity.type === "CFG_BLOCK" && entity.block_kind !== "BASIC";
    const group = svg("g", {
      class: `node${isEntry ? " entry" : ""}${isControl ? " control" : ""}`,
      transform: `translate(${position.x} ${position.y})`,
      tabindex: "0",
      role: "button",
      "aria-label": `${entity.type}: ${entity.name || entity.id}`
    });
    group.appendChild(svg("rect", { width: position.width, height: position.height, rx: 6 }));
    const kindText = svg("text", { x: 10, y: 18, class: "node-kind" });
    kindText.textContent = `${entity.id} · ${entity.type}`;
    group.appendChild(kindText);
    const label = svg("text", { x: 10, y: 42, class: "node-label" });
    const fullLabel = labelFor(entity);
    label.textContent = fullLabel.length > 34 ? `${fullLabel.slice(0, 31)}…` : fullLabel;
    group.appendChild(label);
    const extra = svg("text", { x: 10, y: 59, class: "node-kind" });
    extra.textContent = locationFor(entity);
    group.appendChild(extra);
    const tooltip = svg("title");
    tooltip.textContent = `${entity.name || entity.type}${entity.source_text ? `\n${entity.source_text.trim()}` : ""}`;
    group.appendChild(tooltip);
    group.addEventListener("click", event => {
      event.stopPropagation();
      selectNode(entity, graph);
    });
    group.addEventListener("keydown", event => {
      if (event.key === "Enter" || event.key === " ") selectNode(entity, graph);
    });
    viewport.appendChild(group);
    nodeElements.set(String(entity.id), group);
    nodePositions.set(String(entity.id), position);
  }

  activeGraph = graph;
  activeKind = kind;
  graphSelect.value = kind;
  document.getElementById("empty").hidden = true;
  edgeFilter.value = "all";
  const functionName = bundle.function?.name;
  document.getElementById("page-title").textContent =
    `${functionName || "Project"} · ${kind}`;
  setStatus(`${entities.length} nodes · ${edges.length} edges`);
  fitGraph(layout.width || 1, layout.height || 1);
}

async function loadBundle(data) {
  if (!data || data.version !== "0.1" || !Array.isArray(data.files)) {
    throw new Error("Unsupported analysis JSON; expected version 0.1.");
  }
  bundle = data;
  if (!bundle.graphs) {
    if (!Array.isArray(bundle.entities) || !Array.isArray(bundle.edges)) {
      throw new Error("The JSON does not contain a graph.");
    }
    bundle.graphs = { [bundle.graph_kind || "PDG"]: bundle };
  }
  const kinds = Object.keys(bundle.graphs).filter(kind =>
    bundle.graphs[kind] && Array.isArray(bundle.graphs[kind].entities));
  if (!kinds.length) throw new Error("The bundle contains no CFG, DFG, or PDG graphs.");
  graphSelect.replaceChildren();
  for (const kind of kinds) {
    const option = document.createElement("option");
    option.value = kind;
    option.textContent = kind;
    graphSelect.appendChild(option);
  }
  renderSymbols();
  await renderGraph(kinds.includes("PDG") ? "PDG" : kinds[0]);
}

function setEdgeFilter() {
  const value = edgeFilter.value;
  for (const path of viewport.querySelectorAll(".edge")) {
    path.style.display = value === "all" || path.classList.contains(value) ? "" : "none";
  }
}

fileInput.addEventListener("change", async () => {
  const file = fileInput.files?.[0];
  if (!file) return;
  try {
    await loadBundle(JSON.parse(await file.text()));
  } catch (error) {
    setStatus(error.message, true);
  }
});

graphSelect.addEventListener("change", () => {
  renderGraph(graphSelect.value).catch(error => setStatus(error.message, true));
});
edgeFilter.addEventListener("change", setEdgeFilter);
labelMode.addEventListener("change", () => {
  if (activeKind) renderGraph(activeKind).catch(error => setStatus(error.message, true));
});
symbolSearch.addEventListener("input", renderSymbols);

document.getElementById("fit-button").addEventListener("click", () => {
  const bounds = viewport.getBBox();
  fitGraph(bounds.width, bounds.height);
});
document.getElementById("reset-button").addEventListener("click", () => {
  transform = { x: 0, y: 0, scale: 1 };
  setTransform();
});

canvas.addEventListener("wheel", event => {
  event.preventDefault();
  const factor = event.deltaY < 0 ? 1.1 : 0.9;
  transform.scale = Math.min(4, Math.max(0.03, transform.scale * factor));
  setTransform();
}, { passive: false });
canvas.addEventListener("pointerdown", event => {
  if (event.target.closest(".node, .edge")) return;
  panStart = { x: event.clientX, y: event.clientY, tx: transform.x, ty: transform.y };
  canvas.classList.add("dragging");
  canvas.setPointerCapture(event.pointerId);
});
canvas.addEventListener("pointermove", event => {
  if (!panStart) return;
  transform.x = panStart.tx + event.clientX - panStart.x;
  transform.y = panStart.ty + event.clientY - panStart.y;
  setTransform();
});
canvas.addEventListener("pointerup", () => {
  panStart = null;
  canvas.classList.remove("dragging");
});
window.addEventListener("resize", () => {
  if (!activeGraph) return;
  const bounds = viewport.getBBox();
  fitGraph(bounds.width, bounds.height);
});

if (typeof ELK === "undefined") setStatus("ELK.js did not load; check network access.", true);
const graphUrl = new URLSearchParams(window.location.search).get("graph");
if (graphUrl) {
  fetch(graphUrl)
    .then(response => {
      if (!response.ok) throw new Error(`Could not load graph: HTTP ${response.status}`);
      return response.json();
    })
    .then(loadBundle)
    .catch(error => setStatus(error.message, true));
}
