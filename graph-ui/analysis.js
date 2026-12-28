const svgNs = "http://www.w3.org/2000/svg";
const canvas = document.getElementById("canvas");
const canvasPane = document.getElementById("canvas-pane");
const matrixCanvas = document.getElementById("matrix-canvas");
const matrixTooltip = document.getElementById("matrix-tooltip");
const viewport = document.getElementById("viewport");
const workspace = document.getElementById("workspace");
const inspector = document.getElementById("inspector-body");
const toggleNavBtn = document.getElementById("toggle-nav-btn");
const toggleInspectorBtn = document.getElementById("toggle-inspector-btn");
const collapseNavBtn = document.getElementById("collapse-nav-btn");
const collapseInspectorBtn = document.getElementById("collapse-inspector-btn");
const edgeOpenNav = document.getElementById("edge-open-nav");
const edgeOpenInspector = document.getElementById("edge-open-inspector");
const statusEl = document.getElementById("status");
const emptyEl = document.getElementById("empty");
const pageTitle = document.getElementById("page-title");
const levelPill = document.getElementById("level-pill");
const graphSelect = document.getElementById("graph-kind");
const viewMode = document.getElementById("view-mode");
const edgeFilter = document.getElementById("edge-filter");
const labelMode = document.getElementById("label-mode");
const fileInput = document.getElementById("file-input");
const folderInput = document.getElementById("folder-input");
const backButton = document.getElementById("back-button");
const breadcrumbsEl = document.getElementById("breadcrumbs");
const capabilityBadges = document.getElementById("capability-badges");
const tabFiles = document.getElementById("tab-files");
const tabSymbols = document.getElementById("tab-symbols");
const navSearch = document.getElementById("nav-search");
const navList = document.getElementById("nav-list");
const symbolScopeBar = document.getElementById("symbol-scope-bar");
const allSymbolsToggle = document.getElementById("all-symbols-toggle");

/* ============================================================================
 * Application State
 * ============================================================================ */

const app = {
  project: null,              /* Loaded project.analysis.json (PROJECT_INDEX) */
  projectBaseUrl: null,       /* Base URL when loaded via ?project= or ?graph= */
  localBundleFiles: new Map(),/* Map<"functions/fn_X.json", File> from Open Folder */
  functionCache: new Map(),   /* Map<String(fnId), bundleJson> */
  standaloneBundle: null,     /* Loaded standalone BUNDLE or single-graph JSON */

  navTab: "files",            /* "files" | "symbols" */
  preferredFnGraph: "PDG",    /* Sticky preference across function jumps */

  /* Current view descriptor */
  view: {
    level: "NONE",            /* "REPOSITORY" | "MODULE" | "FILE" | "SYMBOL" | "FUNCTION" | "LEGACY" */
    scopeId: null,            /* dir.id, file.id, symbol.id, or function.id */
    graphKind: "",
    selectedNodeId: null
  },
  history: [],                /* Stack of saved view + viewport snapshots */

  /* Active rendered graph model */
  lastModel: null,            /* Most recent model passed to renderGraphModel() */
  activeRepresentation: "node-link", /* "node-link" | "focus-grid" | "matrix" */
  matrixState: null,          /* Active DSM canvas state when activeRepresentation === "matrix" */
  renderedGraph: null,        /* { nodes: Map, edges: Map, rawNodes: [], rawEdges: [] } */
  nodeElements: new Map(),
  edgeElements: new Map(),    /* Map<edgeId, { paths: [], labels: [] }> */
  outgoingAdj: new Map(),     /* Map<nodeId, Edge[]> */
  incomingAdj: new Map(),     /* Map<nodeId, Edge[]> */
  nodePositions: new Map(),
  pinnedNodeId: null,         /* Click-pinned node ID for transitive focus highlight */
  hoveredNodeId: null,        /* Hover-preview node ID (ignored while pinnedNodeId is set) */
  didDrag: false,
  transform: { x: 0, y: 0, scale: 1 },
  panStart: null
};

const GRAPH_LABELS = {
  REPO_MODULES: "Module Dependencies",
  REPO_INCLUDES: "File Include Graph",
  REPO_SEMANTIC: "File Semantic Dependencies",
  REPO_CALLS: "Repository Call Graph",
  MODULE_INTERNAL: "Module Files & Neighbors",
  MODULE_CALLS: "Module Call Graph",
  FILE_DEPS: "File Dependency Neighborhood",
  FILE_SYMBOLS: "File Symbols & Types",
  SYMBOL_RELATIONS: "Symbol & Type Relationships",
  SYMBOL_CALLS: "Caller / Callee Neighborhood",
  CFG: "CFG (Control Flow)",
  DFG: "DFG (Data Flow)",
  PDG: "PDG (Program Dependence)",
  IR: "IR Entity Graph"
};

const EDGE_CATEGORY_LABELS = {
  include: "File #include",
  call: "Direct calls",
  unresolved: "Unresolved / indirect",
  decl: "Decl ↔ Def / Global ref",
  type: "Type references",
  flow: "Control flow",
  control: "Control dependencies",
  data: "Data dependencies",
  memory: "Memory dependencies"
};

/* ============================================================================
 * Utilities & Lookup Indexes
 * ============================================================================ */

function svg(tag, attrs = {}) {
  const el = document.createElementNS(svgNs, tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (v != null) el.setAttribute(k, String(v));
  }
  return el;
}

function setStatus(text, isError = false) {
  statusEl.textContent = text;
  statusEl.classList.toggle("error", isError);
}

function setTransform() {
  viewport.setAttribute("transform", `translate(${app.transform.x} ${app.transform.y}) scale(${app.transform.scale})`);
}

function edgeCategory(kind) {
  switch (kind) {
    case "INCLUDE": return "include";
    case "CALL": return "call";
    case "UNRESOLVED_CALL":
    case "INDIRECT_CALL": return "unresolved";
    case "DECLARES":
    case "GLOBAL_REF":
    case "FUNC_REF": return "decl";
    case "TYPE_REF":
    case "TYPE_REFERENCE": return "type";
    case "MEMORY_DEPENDENCY": return "memory";
    case "CONTROL_DEPENDENCY": return "control";
    case "CONTROL_FLOW": return "flow";
    default: return "data";
  }
}

function indexProject(project) {
  project._fileById = new Map((project.files || []).map(f => [Number(f.id), f]));
  project._dirById = new Map((project.directories || []).map(d => [Number(d.id), d]));
  project._dirByPath = new Map((project.directories || []).map(d => [d.path, d]));
  project._symById = new Map((project.symbols || []).map(s => [Number(s.id), s]));
  project._childrenByDir = new Map();
  for (const d of project.directories || []) {
    if (d.parent_id != null) {
      const list = project._childrenByDir.get(Number(d.parent_id)) || [];
      list.push(d);
      project._childrenByDir.set(Number(d.parent_id), list);
    }
  }
}

function getActiveFiles() {
  return app.project?.files || app.standaloneBundle?.files || [];
}

function fileById(fileId) {
  if (fileId == null || Number(fileId) === 0) return null;
  if (app.project) return app.project._fileById.get(Number(fileId)) || null;
  return getActiveFiles().find(f => Number(f.id) === Number(fileId)) || null;
}

function formatLocation(range) {
  if (!range || !range.file_id) return "No source location";
  const file = fileById(range.file_id);
  const path = file ? (file.rel_path || file.path) : `file#${range.file_id}`;
  return range.start_line ? `${path}:${range.start_line}:${range.start_col || 1}` : path;
}

function findDirForFile(file) {
  if (!app.project || !file) return null;
  return app.project._dirByPath.get(file.dir_path || ".") || app.project._dirByPath.get(".") || null;
}

function isPathUnderDir(candidateDirPath, ancestorDirPath) {
  if (ancestorDirPath === ".") return true;
  return candidateDirPath === ancestorDirPath || candidateDirPath.startsWith(`${ancestorDirPath}/`);
}

function topModuleAncestor(dirPath, baseDirPath = ".") {
  if (!app.project) return null;
  if (dirPath === baseDirPath) return app.project._dirByPath.get(baseDirPath) || null;
  if (!isPathUnderDir(dirPath, baseDirPath)) {
    const topSeg = dirPath.split("/")[0];
    return app.project._dirByPath.get(topSeg) || app.project._dirByPath.get(dirPath) || null;
  }
  const suffix = baseDirPath === "." ? dirPath : dirPath.slice(baseDirPath.length + 1);
  const firstSeg = suffix.split("/")[0];
  const childPath = baseDirPath === "." ? firstSeg : `${baseDirPath}/${firstSeg}`;
  return app.project._dirByPath.get(childPath) || app.project._dirByPath.get(dirPath) || null;
}

function findSymbol(symId, fnBundle = null) {
  if (symId == null || Number(symId) === 0) return null;
  const local = fnBundle?.symbols?.find(s => Number(s.id) === Number(symId));
  if (local) return local;
  return app.project?._symById.get(Number(symId)) || null;
}

/* ============================================================================
 * Available Graph Kinds per Level (Capability-Gated: UNKNOWN != NONE)
 * ============================================================================ */

function availableGraphsForView(level, scopeId, fnBundle = null) {
  if (level === "LEGACY") {
    const b = app.standaloneBundle;
    if (!b?.graphs) return [];
    return Object.keys(b.graphs).filter(k => Array.isArray(b.graphs[k]?.entities));
  }

  if (level === "FUNCTION") {
    if (fnBundle?.graphs) {
      return ["CFG", "DFG", "PDG"].filter(k => Array.isArray(fnBundle.graphs[k]?.entities));
    }
    const sym = findSymbol(scopeId);
    return sym?.available_graphs || [];
  }

  const st = app.project?.analysis_state || {};
  if (level === "REPOSITORY") {
    const kinds = ["REPO_MODULES"];
    if (st.includes_extracted) kinds.push("REPO_INCLUDES");
    if (st.symbols_reconciled || st.calls_resolved) kinds.push("REPO_SEMANTIC");
    if (st.calls_resolved) kinds.push("REPO_CALLS");
    return kinds;
  }

  if (level === "MODULE") {
    const kinds = ["MODULE_INTERNAL"];
    if (st.calls_resolved) kinds.push("MODULE_CALLS");
    return kinds;
  }

  if (level === "FILE") {
    const kinds = [];
    if (st.includes_extracted || st.symbols_reconciled || st.calls_resolved) {
      kinds.push("FILE_DEPS");
    }
    kinds.push("FILE_SYMBOLS");
    return kinds;
  }

  if (level === "SYMBOL") {
    const sym = findSymbol(scopeId);
    const kinds = ["SYMBOL_RELATIONS"];
    if (st.calls_resolved && sym && (sym.type === "FUNCTION_DEF" || sym.type === "FUNCTION_DECL")) {
      kinds.unshift("SYMBOL_CALLS");
    }
    return kinds;
  }

  return [];
}

/* ============================================================================
 * Graph Builders for Levels 1–3 (From Project Index)
 * ============================================================================ */

function buildRepoModulesGraph() {
  const p = app.project;
  const rootDir = p._dirByPath.get(".");
  const childDirs = (rootDir ? (p._childrenByDir.get(rootDir.id) || []) : []);

  /* If flat single-directory repository, show files inside root directory directly */
  if (childDirs.length === 0) {
    return buildModuleInternalGraph(rootDir ? rootDir.id : 1);
  }

  const nodes = [];
  const nodeMap = new Map();

  for (const d of childDirs) {
    const id = `dir:${d.id}`;
    const n = {
      id,
      rawId: d.id,
      entityKind: "DIRECTORY",
      badge: "MODULE",
      cssClass: "module",
      title: `${d.name}/`,
      subtitle: `${d.total_file_count} files · ${d.function_count} fns`,
      sourceLabel: d.path,
      data: d
    };
    nodes.push(n);
    nodeMap.set(id, n);
  }

  /* Include root-level files if any sit directly in "." */
  for (const fid of rootDir?.file_ids || []) {
    const f = p._fileById.get(Number(fid));
    if (!f) continue;
    const id = `file:${f.id}`;
    const n = makeFileGraphNode(f);
    nodes.push(n);
    nodeMap.set(id, n);
  }

  const edgeAgg = new Map();
  for (const fe of p.file_edges || []) {
    const sf = p._fileById.get(Number(fe.source_file_id));
    const tf = p._fileById.get(Number(fe.target_file_id));
    if (!sf || !tf) continue;
    const sEndpoint = sf.dir_path === "." ? `file:${sf.id}` : `dir:${topModuleAncestor(sf.dir_path, ".")?.id}`;
    const tEndpoint = tf.dir_path === "." ? `file:${tf.id}` : `dir:${topModuleAncestor(tf.dir_path, ".")?.id}`;
    if (!nodeMap.has(sEndpoint) || !nodeMap.has(tEndpoint) || sEndpoint === tEndpoint) continue;
    const key = `${sEndpoint}->${tEndpoint}:${fe.kind}`;
    const cur = edgeAgg.get(key) || {
      id: `me:${edgeAgg.size + 1}`,
      source_id: sEndpoint,
      target_id: tEndpoint,
      kind: fe.kind,
      certainty: "CONFIRMED",
      weight: 0
    };
    cur.weight += fe.weight || 1;
    edgeAgg.set(key, cur);
  }

  return {
    direction: "RIGHT",
    nodes,
    edges: [...edgeAgg.values()].map(e => ({
      ...e,
      label: e.weight > 1 ? `${e.kind} (×${e.weight})` : e.kind
    })),
    emptyMessage: "0 cross-module dependencies confirmed."
  };
}

function makeFileGraphNode(file, parentGroupId = null) {
  const isHdr = file.role === "HEADER";
  return {
    id: `file:${file.id}`,
    parentId: parentGroupId,
    rawId: file.id,
    entityKind: "FILE",
    badge: `${file.role}${file.status !== "VALID" ? ` · ${file.status}` : ""}`,
    cssClass: file.status === "FAILED" ? "external" : (isHdr ? "file-hdr" : "file-src"),
    title: file.rel_path.split("/").pop(),
    subtitle: `${file.rel_path} (${file.function_count} fn, ${file.symbol_count} sym)`,
    sourceLabel: file.rel_path,
    data: file
  };
}

function buildRepoFileGraph(mode) {
  const p = app.project;
  const nodes = (p.files || []).map(f => makeFileGraphNode(f));
  const edges = [];

  if (mode === "INCLUDE") {
    const extNodes = new Map();
    for (const inc of p.file_includes || []) {
      const srcId = `file:${inc.source_file_id}`;
      if (inc.resolution === "RESOLVED" && inc.target_file_id) {
        edges.push({
          id: `inc:${inc.id}`,
          source_id: srcId,
          target_id: `file:${inc.target_file_id}`,
          kind: "INCLUDE",
          certainty: "CONFIRMED",
          label: `#include (L${inc.line})`,
          data: inc
        });
      } else {
        const extKey = `extinc:${inc.resolution}:${inc.raw_path}`;
        if (!extNodes.has(extKey)) {
          const n = {
            id: extKey,
            entityKind: "EXTERNAL_HEADER",
            badge: inc.resolution === "EXTERNAL_SYSTEM" ? "SYSTEM HEADER" : "UNRESOLVED INCLUDE",
            cssClass: "external",
            title: inc.include_kind === "SYSTEM" ? `<${inc.raw_path}>` : `"${inc.raw_path}"`,
            subtitle: inc.resolution,
            sourceLabel: inc.raw_path,
            data: inc
          };
          extNodes.set(extKey, n);
          nodes.push(n);
        }
        edges.push({
          id: `inc:${inc.id}`,
          source_id: srcId,
          target_id: extKey,
          kind: inc.resolution === "UNRESOLVED" ? "UNRESOLVED_CALL" : "INCLUDE",
          certainty: inc.resolution === "UNRESOLVED" ? "UNRESOLVED" : "CONFIRMED",
          label: inc.resolution === "UNRESOLVED" ? "UNRESOLVED" : "SYSTEM",
          data: inc
        });
      }
    }
  } else {
    for (const fe of p.file_edges || []) {
      if (fe.kind === "INCLUDE") continue;
      edges.push({
        id: `fe:${fe.id}`,
        source_id: `file:${fe.source_file_id}`,
        target_id: `file:${fe.target_file_id}`,
        kind: fe.kind,
        certainty: "CONFIRMED",
        weight: fe.weight,
        label: fe.weight > 1 ? `${fe.kind} (×${fe.weight})` : fe.kind,
        data: fe
      });
    }
  }

  return {
    direction: "RIGHT",
    nodes,
    edges,
    emptyMessage: mode === "INCLUDE"
      ? "0 #include directives found across scanned files (NONE)."
      : "0 cross-file semantic dependencies confirmed (NONE)."
  };
}

function makeSymbolGraphNode(sym, parentGroupId = null) {
  const file = fileById(sym.file_id);
  const isFn = sym.type === "FUNCTION_DEF" || sym.type === "FUNCTION_DECL";
  const isType = sym.type === "STRUCT_DEF" || sym.type === "UNION_DEF" ||
                 sym.type === "ENUM_DEF" || sym.type === "TYPEDEF";
  let css = "";
  if (sym.resolution_status === "UNRESOLVED") css = "external";
  else if (isFn) css = "fn-def";
  else if (isType) css = "type-def";

  return {
    id: `sym:${sym.id}`,
    parentId: parentGroupId,
    rawId: sym.id,
    entityKind: "SYMBOL",
    badge: `${sym.type}${sym.linkage && sym.linkage !== "NONE" ? ` · ${sym.linkage}` : ""}`,
    cssClass: css,
    title: sym.name || `<anon #${sym.id}>`,
    subtitle: sym.type_repr || (file ? file.rel_path : ""),
    sourceLabel: `${file ? file.rel_path : ""}:${sym.source_range?.start_line || ""}`,
    data: sym
  };
}

function buildCallGraph(filterFn) {
  const p = app.project;
  const nodes = [];
  const includedIds = new Set();

  for (const sym of p.symbols || []) {
    if ((sym.type === "FUNCTION_DEF" || sym.type === "FUNCTION_DECL") && filterFn(sym)) {
      includedIds.add(Number(sym.id));
    }
  }

  /* Include 1-hop call neighbors */
  const relevantEdges = [];
  for (const se of p.symbol_edges || []) {
    if (se.kind !== "CALL" && se.kind !== "UNRESOLVED_CALL" && se.kind !== "INDIRECT_CALL") continue;
    const srcIn = includedIds.has(Number(se.source_id));
    const dstIn = se.target_id != null && includedIds.has(Number(se.target_id));
    if (!srcIn && !dstIn) continue;
    relevantEdges.push(se);
    includedIds.add(Number(se.source_id));
    if (se.target_id != null) includedIds.add(Number(se.target_id));
  }

  for (const id of includedIds) {
    const sym = p._symById.get(id);
    if (sym) nodes.push(makeSymbolGraphNode(sym));
  }

  const extTargets = new Map();
  const edges = [];
  for (const se of relevantEdges) {
    let targetNodeId;
    if (se.target_id != null && p._symById.has(Number(se.target_id))) {
      targetNodeId = `sym:${se.target_id}`;
    } else {
      const key = `extfn:${se.kind}:${se.target_name || "indirect"}`;
      if (!extTargets.has(key)) {
        const extNode = {
          id: key,
          entityKind: "EXTERNAL_CALLEE",
          badge: se.kind === "INDIRECT_CALL" ? "INDIRECT CALL" : "EXTERNAL / UNRESOLVED",
          cssClass: "external",
          title: `${se.target_name || "<indirect>"}()`,
          subtitle: se.certainty,
          sourceLabel: se.target_name || "<indirect>",
          data: se
        };
        extTargets.set(key, extNode);
        nodes.push(extNode);
      }
      targetNodeId = key;
    }
    edges.push({
      id: `se:${se.id}`,
      source_id: `sym:${se.source_id}`,
      target_id: targetNodeId,
      kind: se.kind,
      certainty: se.certainty,
      label: se.kind === "CALL" ? "" : se.kind,
      data: se
    });
  }

  return {
    direction: "RIGHT",
    nodes,
    edges,
    emptyMessage: "0 call relationships found in this scope."
  };
}

function buildModuleInternalGraph(dirId) {
  const p = app.project;
  const dir = p._dirById.get(Number(dirId)) || p._dirByPath.get(".");
  if (!dir) return { direction: "RIGHT", nodes: [], edges: [] };

  const groupId = `group:dir:${dir.id}`;
  const groups = [{
    id: groupId,
    title: dir.path === "." ? "Repository Root (.)" : `Module: ${dir.path}/`,
    subtitle: `${dir.total_file_count} files · ${dir.function_count} functions`,
    data: dir,
    entityKind: "DIRECTORY"
  }];

  const childDirs = p._childrenByDir.get(Number(dir.id)) || [];
  const nodes = [];
  const nodeIds = new Set();

  /* Collapse immediate child subdirectories into clickable module nodes */
  for (const cd of childDirs) {
    const id = `dir:${cd.id}`;
    nodes.push({
      id,
      parentId: groupId,
      rawId: cd.id,
      entityKind: "DIRECTORY",
      badge: "MODULE",
      cssClass: "module",
      title: `${cd.name}/`,
      subtitle: `${cd.total_file_count} files · ${cd.function_count} fns`,
      sourceLabel: cd.path,
      data: cd
    });
    nodeIds.add(id);
  }

  /* Include only direct files in this directory (subdirectories are collapsed above) */
  const directFiles = (p.files || []).filter(f => (f.dir_path || ".") === dir.path);
  for (const f of directFiles) {
    const n = makeFileGraphNode(f, groupId);
    nodes.push(n);
    nodeIds.add(n.id);
  }

  const mapFileToEndpoint = f => {
    const fDir = f.dir_path || ".";
    if (fDir === dir.path) return `file:${f.id}`;
    if (isPathUnderDir(fDir, dir.path)) {
      const sub = topModuleAncestor(fDir, dir.path);
      if (sub && nodeIds.has(`dir:${sub.id}`)) return `dir:${sub.id}`;
    }
    return null;
  };

  const edgeAgg = new Map();
  for (const fe of p.file_edges || []) {
    const sf = p._fileById.get(Number(fe.source_file_id));
    const tf = p._fileById.get(Number(fe.target_file_id));
    if (!sf || !tf) continue;

    let sEp = mapFileToEndpoint(sf);
    let tEp = mapFileToEndpoint(tf);
    if (!sEp && !tEp) continue;

    if (!sEp) {
      sEp = `file:${sf.id}`;
      if (!nodeIds.has(sEp)) {
        nodes.push(makeFileGraphNode(sf, null));
        nodeIds.add(sEp);
      }
    }
    if (!tEp) {
      tEp = `file:${tf.id}`;
      if (!nodeIds.has(tEp)) {
        nodes.push(makeFileGraphNode(tf, null));
        nodeIds.add(tEp);
      }
    }
    if (sEp === tEp) continue;

    const key = `${sEp}->${tEp}:${fe.kind}`;
    const cur = edgeAgg.get(key) || {
      id: `me:${edgeAgg.size + 1}`,
      source_id: sEp,
      target_id: tEp,
      kind: fe.kind,
      certainty: "CONFIRMED",
      weight: 0,
      data: fe
    };
    cur.weight += fe.weight || 1;
    edgeAgg.set(key, cur);
  }

  const edges = [...edgeAgg.values()].map(e => ({
    ...e,
    label: e.weight > 1 ? `${e.kind} (×${e.weight})` : e.kind
  }));

  return {
    direction: "RIGHT",
    groups,
    nodes,
    edges,
    emptyMessage: "No files in this module."
  };
}

function buildFileDepsGraph(fileId) {
  const p = app.project;
  const centerFile = p._fileById.get(Number(fileId));
  if (!centerFile) return { direction: "RIGHT", nodes: [], edges: [] };

  const nodes = [makeFileGraphNode(centerFile)];
  const nodeIds = new Set([`file:${centerFile.id}`]);
  const edges = [];

  const ensureFile = fid => {
    const key = `file:${fid}`;
    if (!nodeIds.has(key)) {
      const f = p._fileById.get(Number(fid));
      if (f) {
        nodes.push(makeFileGraphNode(f));
        nodeIds.add(key);
      }
    }
    return key;
  };

  /* Syntactic includes in/out */
  for (const inc of p.file_includes || []) {
    if (Number(inc.source_file_id) === Number(fileId)) {
      if (inc.resolution === "RESOLVED" && inc.target_file_id) {
        const dst = ensureFile(inc.target_file_id);
        edges.push({
          id: `inc:${inc.id}`,
          source_id: `file:${fileId}`,
          target_id: dst,
          kind: "INCLUDE",
          certainty: "CONFIRMED",
          label: `#include L${inc.line}`,
          data: inc
        });
      } else {
        const extId = `extinc:${inc.id}`;
        nodes.push({
          id: extId,
          entityKind: "EXTERNAL_HEADER",
          badge: inc.resolution,
          cssClass: "external",
          title: inc.include_kind === "SYSTEM" ? `<${inc.raw_path}>` : `"${inc.raw_path}"`,
          subtitle: `Line ${inc.line}`,
          sourceLabel: inc.raw_path,
          data: inc
        });
        edges.push({
          id: `inc:${inc.id}`,
          source_id: `file:${fileId}`,
          target_id: extId,
          kind: inc.resolution === "UNRESOLVED" ? "UNRESOLVED_CALL" : "INCLUDE",
          certainty: inc.resolution === "UNRESOLVED" ? "UNRESOLVED" : "CONFIRMED",
          label: inc.resolution,
          data: inc
        });
      }
    } else if (Number(inc.target_file_id) === Number(fileId)) {
      const src = ensureFile(inc.source_file_id);
      edges.push({
        id: `inc:${inc.id}`,
        source_id: src,
        target_id: `file:${fileId}`,
        kind: "INCLUDE",
        certainty: "CONFIRMED",
        label: `#include L${inc.line}`,
        data: inc
      });
    }
  }

  /* Semantic cross-file edges in/out */
  for (const fe of p.file_edges || []) {
    if (fe.kind === "INCLUDE") continue;
    if (Number(fe.source_file_id) === Number(fileId) || Number(fe.target_file_id) === Number(fileId)) {
      const s = ensureFile(fe.source_file_id);
      const t = ensureFile(fe.target_file_id);
      edges.push({
        id: `fe:${fe.id}`,
        source_id: s,
        target_id: t,
        kind: fe.kind,
        certainty: "CONFIRMED",
        weight: fe.weight,
        label: fe.weight > 1 ? `${fe.kind} (×${fe.weight})` : fe.kind,
        data: fe
      });
    }
  }

  return { direction: "RIGHT", nodes, edges };
}

function buildSymbolNeighborhoodGraph(seedSymIds, titleGroupFile = null) {
  const p = app.project;
  const seedSet = new Set(seedSymIds.map(Number));
  const groups = [];
  const groupSet = new Set();
  const nodeMap = new Map();
  const edges = [];

  /* Add top-level symbols & record containers */
  const addSymNode = sym => {
    if (!sym) return null;
    if (sym.parent_id != null && p._symById.has(Number(sym.parent_id))) {
      const parentSym = p._symById.get(Number(sym.parent_id));
      const gid = `group:sym:${parentSym.id}`;
      if (!groupSet.has(gid)) {
        groupSet.add(gid);
        groups.push({
          id: gid,
          title: `${parentSym.type}: ${parentSym.name}`,
          subtitle: formatLocation(parentSym.source_range),
          entityKind: "SYMBOL",
          rawId: parentSym.id,
          data: parentSym
        });
      }
      const n = makeSymbolGraphNode(sym, gid);
      nodeMap.set(n.id, n);
      return n.id;
    }
    const n = makeSymbolGraphNode(sym, null);
    nodeMap.set(n.id, n);
    return n.id;
  };

  for (const id of seedSet) {
    const sym = p._symById.get(id);
    if (!sym) continue;
    /* Check if this record has fields/members */
    const members = (p.symbols || []).filter(s => Number(s.parent_id) === id);
    if (members.length > 0) {
      for (const m of members) addSymNode(m);
    } else {
      addSymNode(sym);
    }
  }

  const endpointIdFor = symId => {
    const gid = `group:sym:${symId}`;
    if (groupSet.has(gid)) return gid;
    const sym = p._symById.get(Number(symId));
    return sym ? addSymNode(sym) : null;
  };

  const extCalleeMap = new Map();
  for (const se of p.symbol_edges || []) {
    const sMatch = seedSet.has(Number(se.source_id));
    const tMatch = se.target_id != null && seedSet.has(Number(se.target_id));
    if (!sMatch && !tMatch) continue;

    const srcId = endpointIdFor(se.source_id);
    let dstId = se.target_id != null ? endpointIdFor(se.target_id) : null;
    if (!dstId) {
      const key = `extsym:${se.kind}:${se.target_name || "indirect"}`;
      if (!extCalleeMap.has(key)) {
        const ext = {
          id: key,
          entityKind: "EXTERNAL_CALLEE",
          badge: se.kind,
          cssClass: "external",
          title: `${se.target_name || "<indirect>"}()`,
          subtitle: se.certainty,
          sourceLabel: se.target_name || "<indirect>",
          data: se
        };
        extCalleeMap.set(key, ext);
        nodeMap.set(key, ext);
      }
      dstId = key;
    }
    if (srcId && dstId && srcId !== dstId) {
      edges.push({
        id: `se:${se.id}`,
        source_id: srcId,
        target_id: dstId,
        kind: se.kind,
        certainty: se.certainty,
        label: se.kind,
        data: se
      });
    }
  }

  return {
    direction: "RIGHT",
    groups,
    nodes: [...nodeMap.values()],
    edges,
    emptyMessage: titleGroupFile
      ? `No symbols extracted in ${titleGroupFile.rel_path}.`
      : "No symbol relationships found."
  };
}

/* ============================================================================
 * Level 4 / Legacy Intraprocedural Graph Builder (CFG / DFG / PDG / IR)
 * ============================================================================ */

function isSyntheticWrapperFunction(graph) {
  const entities = graph.entities || [];
  const topFns = entities.filter(e => e.type === "FUNCTION_DEF" && e.parent_id == null);
  if (topFns.length !== 1 || entities.length <= 1) return false;
  const wrapperId = String(topFns[0].id);
  return entities.every(e => String(e.id) === wrapperId || String(e.parent_id) === wrapperId);
}

function buildFunctionOrLegacyGraph(bundleData, kind) {
  const rawGraph = bundleData.graphs?.[kind] || bundleData;
  if (!rawGraph || !Array.isArray(rawGraph.entities) || !Array.isArray(rawGraph.edges)) {
    throw new Error(`Graph '${kind}' is missing entities or edges.`);
  }
  const stripWrapper = isSyntheticWrapperFunction(rawGraph);
  const rawEntities = stripWrapper
    ? rawGraph.entities.filter(e => e.type !== "FUNCTION_DEF" || e.parent_id != null)
    : rawGraph.entities;

  const nodes = rawEntities.map(e => {
    const isEntry = e.type.includes("ENTRY") || e.block_kind === "ENTRY";
    const isExit = e.block_kind === "EXIT";
    const isUnres = e.type === "CFG_UNRESOLVED" || e.block_kind === "UNKNOWN";
    const isControl = e.type.includes("CONTROL") ||
      (e.type === "CFG_BLOCK" && (e.block_kind === "ENTRY" || e.block_kind === "EXIT"));

    let css = "";
    if (isEntry) css = "entry";
    else if (isUnres) css = "external";
    else if (isControl || isExit) css = "control";
    else if (e.type === "FUNCTION_DEF") css = "fn-def";
    else if (e.type === "STRUCT_DEF" || e.type === "TYPEDEF") css = "type-def";

    return {
      id: String(e.id),
      rawId: e.id,
      entityKind: "GRAPH_NODE",
      badge: `${e.id} · ${e.type}${e.type_repr ? ` · ${e.type_repr}` : ""}`,
      cssClass: css,
      title: e.name || e.operation || e.type,
      subtitle: formatLocation(e.source_range),
      sourceLabel: e.source_text ? e.source_text.trim().replace(/\s+/g, " ") : (e.name || e.type),
      data: e,
      bundle: bundleData
    };
  });

  const validIds = new Set(nodes.map(n => n.id));
  const edges = rawGraph.edges
    .filter(edge => validIds.has(String(edge.source_id)) && validIds.has(String(edge.target_id)))
    .map(edge => {
      let lbl = "";
      if (edge.edge_type && edge.edge_type !== "UNCONDITIONAL") lbl = edge.edge_type;
      else if (edge.control_edge_type && edge.control_edge_type !== "NONE" && edge.control_edge_type !== "UNCONDITIONAL") {
        lbl = edge.control_edge_type;
      } else if (edge.alias_kind && edge.alias_kind !== "NONE") {
        lbl = edge.alias_kind;
      }
      return {
        id: String(edge.id),
        source_id: String(edge.source_id),
        target_id: String(edge.target_id),
        kind: edge.kind,
        certainty: edge.certainty,
        label: lbl,
        data: edge,
        bundle: bundleData
      };
    });

  return {
    direction: kind === "CFG" ? "DOWN" : "RIGHT",
    groups: [],
    nodes,
    edges,
    bundle: bundleData
  };
}

/* ============================================================================
 * ELK Layout & SVG Rendering (Flat & Compound Containers)
 * ============================================================================ */

function sectionBends(sec) {
  return Array.isArray(sec.bendPoints) ? sec.bendPoints : [];
}

function fitGraph(width, height) {
  const bounds = canvas.getBoundingClientRect();
  const margin = 48;
  app.transform.scale = Math.min(
    (bounds.width - margin * 2) / Math.max(width, 1),
    (bounds.height - margin * 2) / Math.max(height, 1),
    1.05
  );
  app.transform.scale = Math.max(app.transform.scale, 0.04);
  app.transform.x = (bounds.width - width * app.transform.scale) / 2;
  app.transform.y = (bounds.height - height * app.transform.scale) / 2;
  setTransform();
}

function centerOnNode(nodeId) {
  const pos = app.nodePositions.get(String(nodeId));
  if (!pos) return;
  const bounds = canvas.getBoundingClientRect();
  app.transform.x = bounds.width / 2 - (pos.x + pos.width / 2) * app.transform.scale;
  app.transform.y = bounds.height / 2 - (pos.y + pos.height / 2) * app.transform.scale;
  setTransform();
}

function populateEdgeFilter(edges) {
  const cats = [...new Set(edges.map(e => edgeCategory(e.kind)))];
  edgeFilter.replaceChildren();
  const allOpt = document.createElement("option");
  allOpt.value = "all";
  allOpt.textContent = `All edges (${edges.length})`;
  edgeFilter.appendChild(allOpt);
  for (const cat of cats) {
    const count = edges.filter(e => edgeCategory(e.kind) === cat).length;
    const opt = document.createElement("option");
    opt.value = cat;
    opt.textContent = `${EDGE_CATEGORY_LABELS[cat] || cat} (${count})`;
    edgeFilter.appendChild(opt);
  }
  edgeFilter.disabled = cats.length === 0;
}

function applyEdgeFilter() {
  if (app.activeRepresentation === "matrix" && app.matrixState) {
    rebuildMatrixCells();
    drawMatrixCanvas();
    return;
  }
  const val = edgeFilter.value;
  for (const path of viewport.querySelectorAll(".edge")) {
    const show = val === "all" || path.classList.contains(val);
    path.style.display = show ? "" : "none";
  }
  for (const lbl of viewport.querySelectorAll(".edge-label")) {
    const show = val === "all" || lbl.dataset.cat === val;
    lbl.style.display = show ? "" : "none";
  }
  applyFocusHighlight();
}

/* ============================================================================
 * Transitive Dependency Focus / Dim Highlight (Hover Preview + Click Pin)
 * ============================================================================ */

function computeTransitiveChain(originId) {
  const activeFilter = edgeFilter.value;
  const edgeVisible = e => activeFilter === "all" || edgeCategory(e.kind) === activeFilter;

  const activeNodes = new Set([originId]);
  const activeEdges = new Set();

  /* Upstream BFS: all transitive ancestors feeding into originId */
  const upQueue = [originId];
  const seenUp = new Set([originId]);
  while (upQueue.length > 0) {
    const cur = upQueue.shift();
    for (const e of app.incomingAdj.get(cur) || []) {
      if (!edgeVisible(e)) continue;
      activeEdges.add(e.id);
      const src = String(e.source_id);
      activeNodes.add(src);
      if (!seenUp.has(src)) {
        seenUp.add(src);
        upQueue.push(src);
      }
    }
  }

  /* Downstream BFS: all transitive descendants reachable from originId */
  const downQueue = [originId];
  const seenDown = new Set([originId]);
  while (downQueue.length > 0) {
    const cur = downQueue.shift();
    for (const e of app.outgoingAdj.get(cur) || []) {
      if (!edgeVisible(e)) continue;
      activeEdges.add(e.id);
      const dst = String(e.target_id);
      activeNodes.add(dst);
      if (!seenDown.has(dst)) {
        seenDown.add(dst);
        downQueue.push(dst);
      }
    }
  }

  /* Keep enclosing compound group containers bright if any child node is active */
  if (app.renderedGraph) {
    for (const nid of [...activeNodes]) {
      const node = app.renderedGraph.nodes.get(nid);
      if (node?.parentId) activeNodes.add(String(node.parentId));
    }
  }

  return { activeNodes, activeEdges };
}

function applyFocusHighlight() {
  for (const el of app.nodeElements.values()) {
    el.classList.remove("focus-active", "focus-origin");
  }
  for (const rec of app.edgeElements.values()) {
    for (const p of rec.paths) p.classList.remove("focus-active");
    for (const l of rec.labels) l.classList.remove("focus-active");
  }
  if (app.renderedGraph?.focusEdgeLayer) {
    app.renderedGraph.focusEdgeLayer.replaceChildren();
  }

  const focusId = app.pinnedNodeId ?? app.hoveredNodeId;
  if (!focusId || !app.renderedGraph?.nodes.has(String(focusId))) {
    viewport.classList.remove("has-focus");
    return;
  }

  const { activeNodes, activeEdges } = computeTransitiveChain(String(focusId));
  viewport.classList.add("has-focus");

  for (const nid of activeNodes) {
    app.nodeElements.get(nid)?.classList.add("focus-active");
  }
  app.nodeElements.get(String(focusId))?.classList.add("focus-origin");

  if (app.renderedGraph.onDemandEdges && app.renderedGraph.focusEdgeLayer) {
    /*
     * Render edges on-demand for huge graphs (zero upfront SVG edge DOM cost).
     * Prioritize direct 1-hop edges of focusId first, then transitive edges up to cap.
     */
    const MAX_ONDEMAND_EDGES = 220;
    const directIds = new Set();
    const orderedEdgeIds = [];
    const activeFilter = edgeFilter.value;
    const edgeVisible = e => activeFilter === "all" || edgeCategory(e.kind) === activeFilter;

    for (const list of [app.incomingAdj.get(String(focusId)) || [], app.outgoingAdj.get(String(focusId)) || []]) {
      for (const e of list) {
        if (!edgeVisible(e) || directIds.has(e.id)) continue;
        directIds.add(e.id);
        orderedEdgeIds.push(e.id);
      }
    }
    for (const eid of activeEdges) {
      if (orderedEdgeIds.length >= MAX_ONDEMAND_EDGES) break;
      if (!directIds.has(eid)) orderedEdgeIds.push(eid);
    }

    const frag = document.createDocumentFragment();
    for (let i = 0; i < orderedEdgeIds.length && i < MAX_ONDEMAND_EDGES; i++) {
      const edge = app.renderedGraph.edges.get(orderedEdgeIds[i]);
      if (!edge) continue;
      const sp = app.nodePositions.get(edge.source_id);
      const tp = app.nodePositions.get(edge.target_id);
      if (!sp || !tp) continue;
      const sx = sp.x + sp.width / 2;
      const sy = sp.y + sp.height / 2;
      const tx = tp.x + tp.width / 2;
      const ty = tp.y + tp.height / 2;
      const dx = tx - sx;
      const dy = ty - sy;
      const mx = (sx + tx) / 2 - dy * 0.08;
      const my = (sy + ty) / 2 + dx * 0.08;
      const cat = edgeCategory(edge.kind);
      const path = svg("path", {
        d: `M ${sx} ${sy} Q ${mx} ${my} ${tx} ${ty}`,
        class: `edge ${cat} focus-active`,
        "marker-end": `url(#arrow-${cat})`
      });
      path.addEventListener("click", ev => {
        ev.stopPropagation();
        inspectEdge(edge);
      });
      frag.appendChild(path);
    }
    app.renderedGraph.focusEdgeLayer.appendChild(frag);
    return;
  }

  for (const eid of activeEdges) {
    const rec = app.edgeElements.get(eid);
    if (!rec) continue;
    for (const p of rec.paths) p.classList.add("focus-active");
    for (const l of rec.labels) l.classList.add("focus-active");
  }
}

function clearPinnedFocus() {
  app.pinnedNodeId = null;
  app.view.selectedNodeId = null;
  for (const el of app.nodeElements.values()) el.classList.remove("selected");
  applyFocusHighlight();
}

const LARGE_GRAPH_NODE_LIMIT = 120;
const LARGE_GRAPH_EDGE_LIMIT = 350;
const DENSE_EDGE_THRESHOLD = 80;
const MATRIX_AUTO_NODE_LIMIT = 150;
const MATRIX_AUTO_EDGE_LIMIT = 400;
const MATRIX_AUTO_RATIO_LIMIT = 4.0;

const EDGE_CATEGORY_COLORS = {
  call: "#15803d",
  include: "#ea580c",
  decl: "#c026d3",
  data: "#0066ff",
  control: "#dc2626",
  flow: "#334155",
  memory: "#9333ea",
  unresolved: "#ca8a04",
  type: "#0d9488"
};

function chooseRepresentation(nodes, validEdges) {
  const pref = viewMode ? viewMode.value : "auto";
  if (pref === "node-link" || pref === "focus-grid" || pref === "matrix") {
    return pref;
  }
  const n = nodes.length;
  const e = validEdges.length;
  const isFlowGraph = app.view.level === "FUNCTION" || app.view.level === "LEGACY";
  if (isFlowGraph) {
    return (n > LARGE_GRAPH_NODE_LIMIT || e > LARGE_GRAPH_EDGE_LIMIT) ? "focus-grid" : "node-link";
  }
  /* High-density structural graphs -> Interactive Dependency Structure Matrix (DSM) */
  if (e > MATRIX_AUTO_EDGE_LIMIT || n > MATRIX_AUTO_NODE_LIMIT || (n >= 12 && (e / n) > MATRIX_AUTO_RATIO_LIMIT)) {
    return "matrix";
  }
  if (n > LARGE_GRAPH_NODE_LIMIT || e > LARGE_GRAPH_EDGE_LIMIT) {
    return "focus-grid";
  }
  return "node-link";
}

function rebuildMatrixCells() {
  const ms = app.matrixState;
  if (!ms) return;
  const activeFilter = edgeFilter.value;
  const edgeVisible = e => activeFilter === "all" || edgeCategory(e.kind) === activeFilter;

  const cellMap = new Map();
  let visibleCount = 0;
  for (const edge of ms.validEdges) {
    if (!edgeVisible(edge)) continue;
    const r = ms.indexById.get(String(edge.source_id));
    const c = ms.indexById.get(String(edge.target_id));
    if (r == null || c == null) continue;
    visibleCount++;
    const key = r * ms.nodes.length + c;
    let rec = cellMap.get(key);
    if (!rec) {
      rec = { row: r, col: c, edges: [], primaryCat: edgeCategory(edge.kind), totalWeight: 0, cycle: false };
      cellMap.set(key, rec);
    }
    rec.edges.push(edge);
    rec.totalWeight += edge.weight || 1;
  }
  /* Flag mutual (r->c and c->r) cycles */
  for (const rec of cellMap.values()) {
    if (rec.row !== rec.col) {
      const revKey = rec.col * ms.nodes.length + rec.row;
      if (cellMap.has(revKey)) rec.cycle = true;
    }
  }
  ms.cellMap = cellMap;
  ms.visibleEdgeCount = visibleCount;
}

function fitMatrixView() {
  const ms = app.matrixState;
  if (!ms || !matrixCanvas) return;
  const pane = matrixCanvas.parentElement || matrixCanvas;
  const rect = pane.getBoundingClientRect();
  const availW = Math.max(rect.width - ms.labelW - 24, 120);
  const availH = Math.max(rect.height - ms.labelH - 24, 120);
  const n = Math.max(ms.nodes.length, 1);
  const fitCell = Math.floor(Math.min(availW / n, availH / n));
  ms.cellSize = Math.max(8, Math.min(28, fitCell));
  ms.ox = 0;
  ms.oy = 0;
  drawMatrixCanvas();
}

function drawMatrixCanvas() {
  const ms = app.matrixState;
  if (!ms || !matrixCanvas) return;
  const pane = matrixCanvas.parentElement || matrixCanvas;
  const rect = pane.getBoundingClientRect();
  const dpr = window.devicePixelRatio || 1;
  const w = Math.max(1, Math.floor(rect.width));
  const h = Math.max(1, Math.floor(rect.height));
  if (w < 10 || h < 10) return;
  if (matrixCanvas.width !== Math.floor(w * dpr) || matrixCanvas.height !== Math.floor(h * dpr)) {
    matrixCanvas.width = Math.floor(w * dpr);
    matrixCanvas.height = Math.floor(h * dpr);
  }
  const ctx = matrixCanvas.getContext("2d");
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);

  const N = ms.nodes.length;
  const cs = ms.cellSize;
  const lw = ms.labelW;
  const lh = ms.labelH;
  const gridLeft = lw + ms.ox;
  const gridTop = lh + ms.oy;

  const colStart = Math.max(0, Math.floor((lw - gridLeft) / cs));
  const colEnd = Math.min(N - 1, Math.ceil((w - gridLeft) / cs));
  const rowStart = Math.max(0, Math.floor((lh - gridTop) / cs));
  const rowEnd = Math.min(N - 1, Math.ceil((h - gridTop) / cs));

  /* 1. Matrix grid background, striping, diagonal, and hover crosshairs */
  ctx.save();
  ctx.beginPath();
  ctx.rect(lw, lh, w - lw, h - lh);
  ctx.clip();

  for (let r = rowStart; r <= rowEnd; r++) {
    const y = gridTop + r * cs;
    if (r % 2 === 1) {
      ctx.fillStyle = "#f8fafc";
      ctx.fillRect(lw, y, w - lw, cs);
    }
    if (r === ms.hoverRow || r === ms.selectedIdx) {
      ctx.fillStyle = r === ms.selectedIdx ? "rgba(37, 99, 235, 0.10)" : "rgba(37, 99, 235, 0.06)";
      ctx.fillRect(lw, y, w - lw, cs);
    }
  }
  for (let c = colStart; c <= colEnd; c++) {
    const x = gridLeft + c * cs;
    if (c === ms.hoverCol || c === ms.selectedIdx) {
      ctx.fillStyle = c === ms.selectedIdx ? "rgba(37, 99, 235, 0.10)" : "rgba(37, 99, 235, 0.06)";
      ctx.fillRect(x, lh, cs, h - lh);
    }
  }

  /* Diagonal cells */
  ctx.fillStyle = "#e2e8f0";
  const diagStart = Math.max(rowStart, colStart);
  const diagEnd = Math.min(rowEnd, colEnd);
  for (let d = diagStart; d <= diagEnd; d++) {
    ctx.fillRect(gridLeft + d * cs, gridTop + d * cs, cs, cs);
  }

  /* Subtle grid lines when cellSize >= 10 */
  if (cs >= 10) {
    ctx.strokeStyle = "#e2e8f0";
    ctx.lineWidth = 0.6;
    ctx.beginPath();
    for (let r = rowStart; r <= rowEnd + 1; r++) {
      const y = Math.round(gridTop + r * cs) + 0.5;
      ctx.moveTo(lw, y);
      ctx.lineTo(Math.min(w, gridLeft + N * cs), y);
    }
    for (let c = colStart; c <= colEnd + 1; c++) {
      const x = Math.round(gridLeft + c * cs) + 0.5;
      ctx.moveTo(x, lh);
      ctx.lineTo(x, Math.min(h, gridTop + N * cs));
    }
    ctx.stroke();
  }

  /* Dependency cells (only visible slice -> O(visible cells)) */
  const pad = cs >= 12 ? 2 : 1;
  for (let r = rowStart; r <= rowEnd; r++) {
    for (let c = colStart; c <= colEnd; c++) {
      const rec = ms.cellMap.get(r * N + c);
      if (!rec) continue;
      const x = gridLeft + c * cs + pad;
      const y = gridTop + r * cs + pad;
      const s = Math.max(2, cs - pad * 2);
      ctx.fillStyle = EDGE_CATEGORY_COLORS[rec.primaryCat] || "#334155";
      ctx.fillRect(x, y, s, s);
      if (rec.cycle && cs >= 10) {
        ctx.strokeStyle = "#991b1b";
        ctx.lineWidth = 1.4;
        ctx.strokeRect(x + 0.5, y + 0.5, s - 1, s - 1);
      }
    }
  }
  ctx.restore();

  /* 2. Row labels (left gutter) */
  ctx.save();
  ctx.fillStyle = "#ffffff";
  ctx.fillRect(0, lh, lw, h - lh);
  ctx.beginPath();
  ctx.rect(0, lh, lw, h - lh);
  ctx.clip();
  const fontSize = Math.max(8, Math.min(11, cs - 2));
  ctx.font = `500 ${fontSize}px ui-monospace, SFMono-Regular, Menlo, monospace`;
  ctx.textBaseline = "middle";
  ctx.textAlign = "right";
  const showAllLabels = cs >= 11;
  for (let r = rowStart; r <= rowEnd; r++) {
    const isHi = r === ms.hoverRow || r === ms.selectedIdx;
    if (!showAllLabels && !isHi && r % 2 !== 0) continue;
    const y = gridTop + r * cs + cs / 2;
    if (isHi) {
      ctx.fillStyle = "#eff6ff";
      ctx.fillRect(0, gridTop + r * cs, lw, cs);
    }
    ctx.fillStyle = isHi ? "#1d4ed8" : "#334155";
    const lbl = labelMode.value === "source" && ms.nodes[r].sourceLabel ? ms.nodes[r].sourceLabel : ms.nodes[r].title;
    const shortLbl = lbl.length > 22 ? `…${lbl.slice(-21)}` : lbl;
    ctx.fillText(shortLbl, lw - 8, y);
  }
  ctx.restore();

  /* 3. Column labels (top gutter, rotated -45deg) */
  ctx.save();
  ctx.fillStyle = "#ffffff";
  ctx.fillRect(lw, 0, w - lw, lh);
  ctx.beginPath();
  ctx.rect(lw, 0, w - lw, lh);
  ctx.clip();
  ctx.font = `500 ${fontSize}px ui-monospace, SFMono-Regular, Menlo, monospace`;
  ctx.textBaseline = "middle";
  ctx.textAlign = "left";
  for (let c = colStart; c <= colEnd; c++) {
    const isHi = c === ms.hoverCol || c === ms.selectedIdx;
    if (!showAllLabels && !isHi && c % 2 !== 0) continue;
    const x = gridLeft + c * cs + cs / 2;
    if (isHi) {
      ctx.fillStyle = "#eff6ff";
      ctx.fillRect(gridLeft + c * cs, 0, cs, lh);
    }
    ctx.save();
    ctx.translate(x, lh - 8);
    ctx.rotate(-Math.PI / 4);
    ctx.fillStyle = isHi ? "#1d4ed8" : "#334155";
    const lbl = labelMode.value === "source" && ms.nodes[c].sourceLabel ? ms.nodes[c].sourceLabel : ms.nodes[c].title;
    const shortLbl = lbl.length > 20 ? `…${lbl.slice(-19)}` : lbl;
    ctx.fillText(shortLbl, 0, 0);
    ctx.restore();
  }
  ctx.restore();

  /* 4. Top-left corner header + divider borders */
  ctx.fillStyle = "#f8fafc";
  ctx.fillRect(0, 0, lw, lh);
  ctx.strokeStyle = "#cbd5e1";
  ctx.lineWidth = 1;
  ctx.beginPath();
  ctx.moveTo(lw + 0.5, 0);
  ctx.lineTo(lw + 0.5, h);
  ctx.moveTo(0, lh + 0.5);
  ctx.lineTo(w, lh + 0.5);
  ctx.stroke();

  ctx.fillStyle = "#475569";
  ctx.font = "600 10px Inter, sans-serif";
  ctx.textAlign = "left";
  ctx.textBaseline = "top";
  ctx.fillText("Dependency Matrix (DSM)", 10, 12);
  ctx.fillStyle = "#64748b";
  ctx.font = "500 9.5px Inter, sans-serif";
  ctx.fillText("Rows: Source  →  Cols: Target", 10, 30);
  ctx.fillText("Scroll: zoom · Drag: pan", 10, 46);
  ctx.fillText("Click label/cell: inspect", 10, 62);
  ctx.fillText("Dbl-click label: drill down", 10, 78);
  ctx.fillStyle = "#991b1b";
  ctx.fillText("Red border = mutual cycle", 10, 98);
}

function renderMatrixView(groups, nodes, validEdges, wasAuto) {
  canvas.hidden = true;
  matrixCanvas.hidden = false;
  matrixTooltip.hidden = true;

  /* Order nodes by (group, total degree descending, title) so hubs & modules cluster cleanly */
  const deg = new Map();
  for (const e of validEdges) {
    deg.set(String(e.source_id), (deg.get(String(e.source_id)) || 0) + 1);
    deg.set(String(e.target_id), (deg.get(String(e.target_id)) || 0) + 1);
  }
  const orderedNodes = [...nodes].sort((a, b) => {
    const ga = a.parentId || "\uffff";
    const gb = b.parentId || "\uffff";
    if (ga !== gb) return ga.localeCompare(gb);
    const da = deg.get(String(a.id)) || 0;
    const db = deg.get(String(b.id)) || 0;
    if (db !== da) return db - da;
    return (a.title || "").localeCompare(b.title || "");
  });
  const indexById = new Map(orderedNodes.map((n, idx) => [String(n.id), idx]));

  const nodeById = new Map([
    ...groups.map(g => [g.id, g]),
    ...nodes.map(n => [n.id, n])
  ]);
  const edgeById = new Map(validEdges.map(e => [e.id, e]));
  for (const e of validEdges) {
    const src = String(e.source_id);
    const dst = String(e.target_id);
    if (!app.outgoingAdj.has(src)) app.outgoingAdj.set(src, []);
    app.outgoingAdj.get(src).push(e);
    if (!app.incomingAdj.has(dst)) app.incomingAdj.set(dst, []);
    app.incomingAdj.get(dst).push(e);
  }
  app.renderedGraph = { nodes: nodeById, edges: edgeById, rawNodes: nodes, rawEdges: validEdges, groups };

  app.matrixState = {
    nodes: orderedNodes,
    indexById,
    validEdges,
    cellMap: new Map(),
    visibleEdgeCount: validEdges.length,
    labelW: 168,
    labelH: 132,
    cellSize: 16,
    ox: 0,
    oy: 0,
    hoverRow: -1,
    hoverCol: -1,
    selectedIdx: -1,
    panStart: null,
    didDrag: false
  };
  rebuildMatrixCells();
  fitMatrixView();
  requestAnimationFrame(() => {
    if (app.activeRepresentation === "matrix" && app.matrixState) {
      fitMatrixView();
    }
  });

  const density = nodes.length ? (validEdges.length / nodes.length).toFixed(1) : "0.0";
  const reason = wasAuto ? "auto: high density" : "manual";
  setStatus(`${nodes.length} nodes · ${validEdges.length} edges (E/V=${density}) · Matrix DSM (${reason})`);
}

/*
 * Fast O(V + E) deterministic clustered grid layout used when a graph exceeds
 * ELK.js's interactive budget (preventing browser freezes / OOM on large modules
 * like curl/lib/).
 */
function computeFastGridLayout(groups, nodes) {
  const NODE_W = 235;
  const NODE_H = 70;
  const GAP_X = 32;
  const GAP_Y = 26;
  const PAD_TOP = 48;
  const PAD_SIDE = 20;
  const PAD_BOTTOM = 20;

  const grouped = new Map(groups.map(g => [g.id, []]));
  const ungrouped = [];
  for (const n of nodes) {
    if (n.parentId && grouped.has(n.parentId)) grouped.get(n.parentId).push(n);
    else ungrouped.push(n);
  }

  let cursorX = 24;
  let maxX = 24;
  let maxY = 24;

  for (const g of groups) {
    const members = grouped.get(g.id) || [];
    const cols = Math.max(1, Math.ceil(Math.sqrt(members.length || 1)));
    const rows = Math.max(1, Math.ceil(members.length / cols));
    const gw = PAD_SIDE * 2 + cols * NODE_W + Math.max(0, cols - 1) * GAP_X;
    const gh = PAD_TOP + PAD_BOTTOM + rows * NODE_H + Math.max(0, rows - 1) * GAP_Y;
    const gx = cursorX;
    const gy = 24;
    app.nodePositions.set(g.id, { x: gx, y: gy, width: gw, height: gh });

    members.forEach((n, idx) => {
      const col = idx % cols;
      const row = Math.floor(idx / cols);
      const nx = gx + PAD_SIDE + col * (NODE_W + GAP_X);
      const ny = gy + PAD_TOP + row * (NODE_H + GAP_Y);
      app.nodePositions.set(n.id, { x: nx, y: ny, width: NODE_W, height: NODE_H });
    });

    cursorX = gx + gw + 64;
    maxX = Math.max(maxX, gx + gw + 24);
    maxY = Math.max(maxY, gy + gh + 24);
  }

  if (ungrouped.length > 0) {
    const cols = Math.max(1, Math.ceil(Math.sqrt(ungrouped.length)));
    const baseX = cursorX;
    const baseY = 24;
    ungrouped.forEach((n, idx) => {
      const col = idx % cols;
      const row = Math.floor(idx / cols);
      const nx = baseX + col * (NODE_W + GAP_X);
      const ny = baseY + row * (NODE_H + GAP_Y);
      app.nodePositions.set(n.id, { x: nx, y: ny, width: NODE_W, height: NODE_H });
      maxX = Math.max(maxX, nx + NODE_W + 24);
      maxY = Math.max(maxY, ny + NODE_H + 24);
    });
  }

  return { width: maxX, height: maxY };
}

async function renderGraphModel(model, preserveTransform = null) {
  app.lastModel = model;
  app.matrixState = null;
  matrixTooltip.hidden = true;

  viewport.replaceChildren();
  viewport.classList.remove("has-focus", "dense-graph");
  app.nodeElements.clear();
  app.edgeElements.clear();
  app.outgoingAdj.clear();
  app.incomingAdj.clear();
  app.nodePositions.clear();
  app.pinnedNodeId = null;
  app.hoveredNodeId = null;

  const groups = model.groups || [];
  const nodes = model.nodes || [];
  const edges = model.edges || [];

  populateEdgeFilter(edges);
  if (viewMode) viewMode.disabled = nodes.length === 0;
  labelMode.disabled = nodes.length === 0;
  document.getElementById("fit-button").disabled = nodes.length === 0;
  document.getElementById("reset-button").disabled = nodes.length === 0;

  if (nodes.length === 0 && groups.length === 0) {
    canvas.hidden = false;
    matrixCanvas.hidden = true;
    emptyEl.hidden = false;
    emptyEl.textContent = model.emptyMessage || "No nodes in this view.";
    setStatus("0 nodes · 0 edges");
    app.renderedGraph = { nodes: new Map(), edges: new Map(), rawNodes: [], rawEdges: [] };
    return;
  }
  emptyEl.hidden = true;

  const groupIds = new Set(groups.map(g => g.id));
  const allValidIds = new Set([...groupIds, ...nodes.map(n => n.id)]);
  const validEdges = edges.filter(e => allValidIds.has(e.source_id) && allValidIds.has(e.target_id));

  const chosenRep = chooseRepresentation(nodes, validEdges);
  app.activeRepresentation = chosenRep;

  if (chosenRep === "matrix") {
    renderMatrixView(groups, nodes, validEdges, !viewMode || viewMode.value === "auto");
    return;
  }

  canvas.hidden = false;
  matrixCanvas.hidden = true;

  if (chosenRep === "node-link" && typeof ELK === "undefined") {
    throw new Error("ELK.js did not load; check network access to cdn.jsdelivr.net.");
  }

  const groupMap = new Map();
  for (const g of groups) {
    groupMap.set(g.id, {
      id: g.id,
      layoutOptions: {
        "elk.padding": "[top=44,left=18,bottom=18,right=18]",
        "elk.spacing.nodeNode": "24",
        "elk.spacing.edgeNode": "18",
        "elk.spacing.edgeEdge": "12",
        "elk.layered.spacing.nodeNodeBetweenLayers": "48",
        "elk.layered.spacing.edgeNodeBetweenLayers": "20",
        "elk.layered.spacing.edgeEdgeBetweenLayers": "12"
      },
      children: [],
      edges: []
    });
  }

  const parentByNodeId = new Map();
  const topChildren = [...groupMap.values()];
  for (const n of nodes) {
    const elkNode = {
      id: n.id,
      width: 235,
      height: 70
    };
    if (n.parentId && groupMap.has(n.parentId)) {
      groupMap.get(n.parentId).children.push(elkNode);
      parentByNodeId.set(n.id, n.parentId);
    } else {
      topChildren.push(elkNode);
    }
  }

  const useFastGrid = (chosenRep === "focus-grid");
  const isDense = validEdges.length > DENSE_EDGE_THRESHOLD;
  if (isDense) {
    viewport.classList.add("dense-graph");
  }

  let layout = null;
  let bounds = { width: 1, height: 1 };

  if (useFastGrid) {
    bounds = computeFastGridLayout(groups, nodes);
  } else {
    const rootElkEdges = [];
    for (const e of validEdges) {
      const elkEdge = {
        id: e.id,
        sources: [e.source_id],
        targets: [e.target_id]
      };
      const srcParent = parentByNodeId.get(e.source_id) || null;
      const dstParent = parentByNodeId.get(e.target_id) || null;
      if (srcParent && srcParent === dstParent && groupMap.has(srcParent)) {
        groupMap.get(srcParent).edges.push(elkEdge);
      } else {
        rootElkEdges.push(elkEdge);
      }
    }

    const elkGraph = {
      id: "imus_root",
      layoutOptions: {
        "elk.algorithm": "layered",
        "elk.direction": model.direction || "RIGHT",
        "elk.hierarchyHandling": "INCLUDE_CHILDREN",
        "elk.edgeRouting": "ORTHOGONAL",
        "elk.spacing.nodeNode": "28",
        "elk.spacing.edgeNode": "20",
        "elk.spacing.edgeEdge": "14",
        "elk.layered.spacing.nodeNodeBetweenLayers": "56",
        "elk.layered.spacing.edgeNodeBetweenLayers": "22",
        "elk.layered.spacing.edgeEdgeBetweenLayers": "14",
        "elk.layered.cycleBreaking.strategy": "GREEDY"
      },
      children: topChildren,
      edges: rootElkEdges
    };

    layout = await new ELK().layout(elkGraph);
    bounds = { width: layout.width || 1, height: layout.height || 1 };

    /* Index absolute positions recursively */
    function indexPositions(container, ox = 0, oy = 0) {
      for (const child of container.children || []) {
        const x = ox + (child.x || 0);
        const y = oy + (child.y || 0);
        app.nodePositions.set(child.id, { x, y, width: child.width || 235, height: child.height || 70 });
        indexPositions(child, x, y);
      }
    }
    indexPositions(layout);
  }

  const nodeById = new Map([
    ...groups.map(g => [g.id, g]),
    ...nodes.map(n => [n.id, n])
  ]);
  const edgeById = new Map(validEdges.map(e => [e.id, e]));
  for (const e of validEdges) {
    const src = String(e.source_id);
    const dst = String(e.target_id);
    if (!app.outgoingAdj.has(src)) app.outgoingAdj.set(src, []);
    app.outgoingAdj.get(src).push(e);
    if (!app.incomingAdj.has(dst)) app.incomingAdj.set(dst, []);
    app.incomingAdj.get(dst).push(e);
  }
  app.renderedGraph = { nodes: nodeById, edges: edgeById, rawNodes: nodes, rawEdges: validEdges, groups };

  /* 1. Draw compound group containers first */
  for (const g of groups) {
    const pos = app.nodePositions.get(g.id);
    if (!pos) continue;
    const gEl = svg("g", {
      class: "group-node",
      transform: `translate(${pos.x} ${pos.y})`
    });
    gEl.appendChild(svg("rect", { width: pos.width, height: pos.height, rx: 10 }));
    const title = svg("text", { x: 14, y: 20, class: "group-title" });
    title.textContent = g.title;
    gEl.appendChild(title);
    const sub = svg("text", { x: 14, y: 34, class: "group-sub" });
    sub.textContent = g.subtitle || "";
    gEl.appendChild(sub);
    gEl.addEventListener("mouseenter", () => {
      app.hoveredNodeId = String(g.id);
      if (!app.pinnedNodeId) applyFocusHighlight();
    });
    gEl.addEventListener("mouseleave", () => {
      if (app.hoveredNodeId === String(g.id)) {
        app.hoveredNodeId = null;
        if (!app.pinnedNodeId) applyFocusHighlight();
      }
    });
    gEl.addEventListener("click", ev => {
      ev.stopPropagation();
      if (app.pinnedNodeId === String(g.id)) {
        clearPinnedFocus();
      } else {
        inspectGraphItem(g);
      }
    });
    viewport.appendChild(gEl);
    app.nodeElements.set(g.id, gEl);
  }

  /* 2. Draw leaf nodes before edges so orthogonal routes never disappear behind opaque cards */
  for (const n of nodes) {
    const pos = app.nodePositions.get(n.id);
    if (!pos) continue;
    const gEl = svg("g", {
      class: `node${n.cssClass ? ` ${n.cssClass}` : ""}`,
      transform: `translate(${pos.x} ${pos.y})`,
      tabindex: "0",
      role: "button"
    });
    gEl.appendChild(svg("rect", { width: pos.width, height: pos.height, rx: 6 }));

    const kindText = svg("text", { x: 10, y: 17, class: "node-kind" });
    const badgeStr = n.badge || n.entityKind;
    kindText.textContent = badgeStr.length > 38 ? `${badgeStr.slice(0, 35)}…` : badgeStr;
    gEl.appendChild(kindText);

    const primary = labelMode.value === "source" && n.sourceLabel ? n.sourceLabel : n.title;
    const labelText = svg("text", { x: 10, y: 39, class: "node-label" });
    labelText.textContent = primary.length > 34 ? `${primary.slice(0, 31)}…` : primary;
    gEl.appendChild(labelText);

    const subText = svg("text", { x: 10, y: 57, class: "node-sub" });
    const subStr = n.subtitle || "";
    subText.textContent = subStr.length > 38 ? `${subStr.slice(0, 35)}…` : subStr;
    gEl.appendChild(subText);

    const tip = svg("title");
    tip.textContent = `${n.title}\n${n.badge || ""}\n${n.subtitle || ""}`;
    gEl.appendChild(tip);

    gEl.addEventListener("mouseenter", () => {
      app.hoveredNodeId = String(n.id);
      if (!app.pinnedNodeId) applyFocusHighlight();
    });
    gEl.addEventListener("mouseleave", () => {
      if (app.hoveredNodeId === String(n.id)) {
        app.hoveredNodeId = null;
        if (!app.pinnedNodeId) applyFocusHighlight();
      }
    });
    gEl.addEventListener("click", ev => {
      ev.stopPropagation();
      if (app.pinnedNodeId === String(n.id)) {
        clearPinnedFocus();
      } else {
        inspectGraphItem(n);
      }
    });
    gEl.addEventListener("dblclick", ev => {
      ev.stopPropagation();
      activateDrillDown(n);
    });
    viewport.appendChild(gEl);
    app.nodeElements.set(n.id, gEl);
  }

  /* 3. Draw edges (on-demand layer for huge grid graphs, or exact ELK orthogonal routes) */
  if (useFastGrid) {
    const focusEdgeLayer = svg("g", { class: "focus-edge-layer" });
    viewport.appendChild(focusEdgeLayer);
    app.renderedGraph.onDemandEdges = true;
    app.renderedGraph.focusEdgeLayer = focusEdgeLayer;
  } else {
    function drawContainerEdges(container, ox = 0, oy = 0) {
      const cx = ox + (container.x || 0);
      const cy = oy + (container.y || 0);
      for (const le of container.edges || []) {
        const edge = edgeById.get(le.id);
        if (!edge) continue;
        let ex = cx;
        let ey = cy;
        if (le.container) {
          if (le.container === "imus_root") {
            ex = 0;
            ey = 0;
          } else if (app.nodePositions.has(le.container)) {
            const cpos = app.nodePositions.get(le.container);
            ex = cpos.x;
            ey = cpos.y;
          }
        }
        const cat = edgeCategory(edge.kind);
        let edgeRec = app.edgeElements.get(edge.id);
        if (!edgeRec) {
          edgeRec = { paths: [], labels: [] };
          app.edgeElements.set(edge.id, edgeRec);
        }
        for (const sec of le.sections || []) {
          const pts = [sec.startPoint, ...(sectionBends(sec)), sec.endPoint];
          const d = pts.map((p, idx) => `${idx ? "L" : "M"} ${ex + p.x} ${ey + p.y}`).join(" ");
          const path = svg("path", {
            d,
            class: `edge ${cat}`,
            "marker-end": `url(#arrow-${cat})`
          });
          path.addEventListener("click", ev => {
            ev.stopPropagation();
            inspectEdge(edge);
          });
          viewport.appendChild(path);
          edgeRec.paths.push(path);

          if (edge.label) {
            const mid = pts[Math.floor(pts.length / 2)];
            const lbl = svg("text", {
              x: ex + mid.x + 4,
              y: ey + mid.y - 4,
              class: "edge-label",
              "data-cat": cat
            });
            lbl.textContent = edge.label;
            viewport.appendChild(lbl);
            edgeRec.labels.push(lbl);
          }
        }
      }
      for (const ch of container.children || []) drawContainerEdges(ch, cx, cy);
    }
    drawContainerEdges(layout);
  }

  const modeNote = useFastGrid
    ? " · large-graph mode (hover/click any node to draw its edges)"
    : (isDense ? " · hover/click a node to highlight dependencies" : "");
  setStatus(`${nodes.length} nodes${groups.length ? ` · ${groups.length} groups` : ""} · ${validEdges.length} edges${modeNote}`);
  if (preserveTransform) {
    app.transform = { ...preserveTransform };
    setTransform();
  } else {
    fitGraph(bounds.width || 1, bounds.height || 1);
  }
}

/* ============================================================================
 * Inspector & Cross-Level Drill-Down Actions
 * ============================================================================ */

function addSection(parent, label, content) {
  const sec = document.createElement("section");
  sec.className = "section";
  const h3 = document.createElement("h3");
  h3.textContent = label;
  sec.append(h3, content);
  parent.appendChild(sec);
}

function addProps(parent, rows) {
  const dl = document.createElement("dl");
  for (const [k, v] of rows) {
    if (v === undefined) continue;
    const dt = document.createElement("dt");
    const dd = document.createElement("dd");
    dt.textContent = k;
    dd.textContent = v == null || v === "" ? "—" : String(v);
    dl.append(dt, dd);
  }
  parent.appendChild(dl);
}

function makeActionButton(label, onClick, isPrimary = false) {
  const btn = document.createElement("button");
  btn.type = "button";
  btn.className = `action-btn${isPrimary ? " primary" : ""}`;
  btn.textContent = label;
  btn.addEventListener("click", onClick);
  return btn;
}

function activateDrillDown(item) {
  if (!item) return;
  if (item.entityKind === "DIRECTORY") {
    navigateTo({ level: "MODULE", scopeId: item.rawId });
  } else if (item.entityKind === "FILE") {
    navigateTo({ level: "FILE", scopeId: item.rawId });
  } else if (item.entityKind === "SYMBOL") {
    const sym = item.data;
    if (sym.type === "FUNCTION_DEF" && (sym.available_graphs?.length || 0) > 0) {
      navigateTo({ level: "FUNCTION", scopeId: sym.id });
    } else if (sym.definition_id && app.project?._symById.has(Number(sym.definition_id))) {
      const def = app.project._symById.get(Number(sym.definition_id));
      if (def.type === "FUNCTION_DEF" && (def.available_graphs?.length || 0) > 0) {
        navigateTo({ level: "FUNCTION", scopeId: def.id });
      } else {
        navigateTo({ level: "SYMBOL", scopeId: def.id });
      }
    } else {
      navigateTo({ level: "SYMBOL", scopeId: sym.id });
    }
  } else if (item.entityKind === "GRAPH_NODE" && app.project) {
    const calleeSym = resolveCalleeSymbolFromNode(item.data);
    if (calleeSym) {
      if (calleeSym.type === "FUNCTION_DEF" && (calleeSym.available_graphs?.length || 0) > 0) {
        navigateTo({ level: "FUNCTION", scopeId: calleeSym.id });
      } else {
        navigateTo({ level: "SYMBOL", scopeId: calleeSym.id });
      }
    }
  }
}

function resolveCalleeSymbolFromNode(rawNode) {
  if (!app.project || !rawNode) return null;
  if (rawNode.variable_id) {
    const sym = app.project._symById.get(Number(rawNode.variable_id));
    if (sym && (sym.type === "FUNCTION_DEF" || sym.type === "FUNCTION_DECL")) return sym;
  }
  const op = rawNode.operation || "";
  if (op === "CALL" || (rawNode.name && rawNode.name.startsWith("CALL "))) {
    const calleeName = rawNode.name?.startsWith("CALL ") ? rawNode.name.slice(5).trim() : null;
    if (calleeName) {
      const callerId = Number(app.view.scopeId);
      const edge = (app.project.symbol_edges || []).find(se =>
        Number(se.source_id) === callerId &&
        se.target_id != null &&
        app.project._symById.get(Number(se.target_id))?.name === calleeName
      );
      if (edge) return app.project._symById.get(Number(edge.target_id)) || null;
    }
  }
  return null;
}

function markInspectorUpdated() {
  if (workspace?.classList.contains("inspector-collapsed")) {
    toggleInspectorBtn?.classList.add("has-selection");
    edgeOpenInspector?.classList.add("has-selection");
  }
}

function setNavCollapsed(collapsed) {
  if (!workspace) return;
  workspace.classList.toggle("nav-collapsed", collapsed);
  if (toggleNavBtn) {
    toggleNavBtn.classList.toggle("active", !collapsed);
    toggleNavBtn.setAttribute("aria-expanded", String(!collapsed));
  }
  syncCanvasAfterLayoutChange();
}

function setInspectorCollapsed(collapsed) {
  if (!workspace) return;
  workspace.classList.toggle("inspector-collapsed", collapsed);
  if (toggleInspectorBtn) {
    toggleInspectorBtn.classList.toggle("active", !collapsed);
    toggleInspectorBtn.setAttribute("aria-expanded", String(!collapsed));
    if (!collapsed) toggleInspectorBtn.classList.remove("has-selection");
  }
  if (!collapsed) edgeOpenInspector?.classList.remove("has-selection");
  syncCanvasAfterLayoutChange();
}

function syncCanvasAfterLayoutChange() {
  requestAnimationFrame(() => {
    if (!app.renderedGraph?.rawNodes?.length) return;
    if (app.activeRepresentation === "matrix") {
      drawMatrixCanvas();
    }
  });
}

function inspectEdge(edge) {
  inspector.replaceChildren();
  markInspectorUpdated();
  const h2 = document.createElement("h2");
  h2.textContent = `${edge.kind} Edge`;
  inspector.appendChild(h2);

  const raw = edge.data || {};
  addProps(inspector, [
    ["Kind", edge.kind],
    ["Certainty", edge.certainty || raw.certainty],
    ["Weight", edge.weight],
    ["Branch / Type", raw.edge_type || (raw.control_edge_type !== "NONE" ? raw.control_edge_type : null)],
    ["Alias Kind", raw.alias_kind && raw.alias_kind !== "NONE" ? raw.alias_kind : null],
    ["Operand Index", raw.has_operand_index ? raw.operand_index : null],
    ["PHI Pred Block", raw.cfg_pred_block_id || null],
    ["Back Edge", raw.is_back_edge != null ? raw.is_back_edge : undefined],
    ["Location", raw.source_range ? formatLocation(raw.source_range) : undefined]
  ]);

  const g = app.renderedGraph;
  if (g) {
    const links = document.createElement("div");
    links.className = "links";
    for (const [lbl, id] of [["Source", edge.source_id], ["Target", edge.target_id]]) {
      const endpoint = g.nodes.get(String(id));
      if (!endpoint) continue;
      const btn = document.createElement("button");
      btn.textContent = `${lbl}: ${endpoint.title}`;
      btn.addEventListener("click", () => inspectGraphItem(endpoint, true));
      links.appendChild(btn);
    }
    addSection(inspector, "Endpoints", links);
  }
}

function inspectGraphItem(item, focus = false) {
  app.view.selectedNodeId = item.id;
  app.pinnedNodeId = String(item.id);
  for (const el of app.nodeElements.values()) el.classList.remove("selected");
  app.nodeElements.get(String(item.id))?.classList.add("selected");
  applyFocusHighlight();
  if (focus) centerOnNode(item.id);

  inspector.replaceChildren();
  markInspectorUpdated();
  const h2 = document.createElement("h2");
  h2.textContent = item.title;
  inspector.appendChild(h2);

  const actions = document.createElement("div");
  actions.className = "action-bar";

  if (item.entityKind === "DIRECTORY") {
    const d = item.data;
    if (app.view.level !== "MODULE" || Number(app.view.scopeId) !== Number(d.id)) {
      actions.appendChild(makeActionButton(`Explore Module: ${d.path}/ →`, () =>
        navigateTo({ level: "MODULE", scopeId: d.id }), true));
    }
    inspector.appendChild(actions);
    addProps(inspector, [
      ["Directory", d.path],
      ["Total Files", d.total_file_count],
      ["Functions", d.function_count]
    ]);
  } else if (item.entityKind === "FILE") {
    const f = item.data;
    if (app.view.level !== "FILE" || Number(app.view.scopeId) !== Number(f.id)) {
      actions.appendChild(makeActionButton(`Inspect File Dependencies & Symbols →`, () =>
        navigateTo({ level: "FILE", scopeId: f.id }), true));
    }
    const dir = findDirForFile(f);
    if (dir && (app.view.level !== "MODULE" || Number(app.view.scopeId) !== Number(dir.id))) {
      actions.appendChild(makeActionButton(`Open Enclosing Module (${dir.path}/)`, () =>
        navigateTo({ level: "MODULE", scopeId: dir.id })));
    }
    inspector.appendChild(actions);
    addProps(inspector, [
      ["File ID", f.id],
      ["Relative Path", f.rel_path],
      ["Role", f.role],
      ["Parse Status", f.status],
      ["Includes Scanned", f.includes_scanned ? "Yes" : "No (UNKNOWN)"],
      ["Symbols", f.symbol_count],
      ["Functions", f.function_count],
      ["TU IDs", f.tu_ids?.length ? f.tu_ids.join(", ") : "None (Header)"]
    ]);
  } else if (item.entityKind === "SYMBOL") {
    const s = item.data;
    if (s.type === "FUNCTION_DEF" && (s.available_graphs?.length || 0) > 0) {
      actions.appendChild(makeActionButton(
        `Open Function Graphs (${s.available_graphs.join(" / ")}) →`,
        () => navigateTo({ level: "FUNCTION", scopeId: s.id }),
        true
      ));
    }
    if (s.definition_id && Number(s.definition_id) !== Number(s.id) && app.project?._symById.has(Number(s.definition_id))) {
      const def = app.project._symById.get(Number(s.definition_id));
      actions.appendChild(makeActionButton(
        `Jump to Definition: ${def.name} (${formatLocation(def.source_range)})`,
        () => navigateTo({
          level: def.type === "FUNCTION_DEF" && def.available_graphs?.length ? "FUNCTION" : "SYMBOL",
          scopeId: def.id
        }),
        s.type === "FUNCTION_DECL"
      ));
    }
    if (app.view.level !== "SYMBOL" || Number(app.view.scopeId) !== Number(s.id)) {
      actions.appendChild(makeActionButton(`Focus Symbol Relationship Graph`, () =>
        navigateTo({ level: "SYMBOL", scopeId: s.id })));
    }
    if (s.file_id && app.project) {
      const f = fileById(s.file_id);
      if (f) {
        actions.appendChild(makeActionButton(`Open Defining File (${f.rel_path})`, () =>
          navigateTo({ level: "FILE", scopeId: f.id })));
      }
    }
    inspector.appendChild(actions);
    addProps(inspector, [
      ["Entity ID", s.id],
      ["Kind", s.type],
      ["Declared Type", s.type_repr],
      ["Canonical Type", s.canon_type_repr && s.canon_type_repr !== s.type_repr ? s.canon_type_repr : undefined],
      ["Linkage", s.linkage],
      ["Storage Class", s.storage_class],
      ["Provenance", s.provenance],
      ["Resolution", s.resolution_status],
      ["Location", formatLocation(s.source_range)]
    ]);
  } else if (item.entityKind === "GRAPH_NODE") {
    const raw = item.data;
    const bundleData = item.bundle;
    const calleeSym = resolveCalleeSymbolFromNode(raw);
    if (calleeSym) {
      if (calleeSym.type === "FUNCTION_DEF" && (calleeSym.available_graphs?.length || 0) > 0) {
        actions.appendChild(makeActionButton(
          `Open Callee Graph: ${calleeSym.name}() →`,
          () => navigateTo({ level: "FUNCTION", scopeId: calleeSym.id }),
          true
        ));
      }
      actions.appendChild(makeActionButton(
        `Inspect Callee Symbol: ${calleeSym.name}`,
        () => navigateTo({ level: "SYMBOL", scopeId: calleeSym.id })
      ));
    }
    if (actions.childElementCount > 0) inspector.appendChild(actions);

    const varSym = findSymbol(raw.variable_id, bundleData);
    const memLoc = bundleData?.memory_locations?.find(m => Number(m.id) === Number(raw.memory_location_id));
    addProps(inspector, [
      ["Node ID", raw.id],
      ["Kind", raw.type],
      ["Operation", raw.operation || raw.pdg_kind || raw.block_kind],
      ["C Type", raw.type_repr],
      ["Location", formatLocation(raw.source_range)],
      ["CFG Block", raw.block_id || null],
      ["Reachable", raw.reachable != null ? raw.reachable : undefined],
      ["Variable", varSym ? `${varSym.name}${varSym.type_repr ? ` (${varSym.type_repr})` : ""}` : (raw.variable_id || null)],
      ["Memory Loc", memLoc ? `#${memLoc.id}: ${memLoc.label}` : (raw.memory_location_id || null)]
    ]);

    if (raw.source_text) {
      const pre = document.createElement("pre");
      pre.textContent = raw.source_text.trim();
      addSection(inspector, "Source Code", pre);
    }
  } else {
    addProps(inspector, [
      ["Category", item.badge],
      ["Target", item.sourceLabel]
    ]);
  }

  /* Connected edges in current rendered graph */
  const g = app.renderedGraph;
  if (g) {
    const incoming = g.rawEdges.filter(e => String(e.target_id) === String(item.id));
    const outgoing = g.rawEdges.filter(e => String(e.source_id) === String(item.id));
    for (const [heading, list, key] of [
      ["Incoming Edges", incoming, "source_id"],
      ["Outgoing Edges", outgoing, "target_id"]
    ]) {
      const box = document.createElement("div");
      box.className = "links";
      if (!list.length) {
        const span = document.createElement("span");
        span.className = "muted";
        span.textContent = "None";
        box.appendChild(span);
      } else {
        for (const e of list) {
          const other = g.nodes.get(String(e[key]));
          if (!other) continue;
          const btn = document.createElement("button");
          btn.textContent = `${e.label || e.kind}: ${other.title}`;
          btn.addEventListener("click", () => inspectGraphItem(other, true));
          box.appendChild(btn);
        }
      }
      addSection(inspector, `${heading} (${list.length})`, box);
    }
  }
}

/* ============================================================================
 * Left Sidebar Navigator & Breadcrumbs
 * ============================================================================ */

function renderCapabilityBadges() {
  capabilityBadges.replaceChildren();
  const st = app.project?.analysis_state;
  if (!st) return;
  const items = [
    [st.provenance, true],
    [`Level ${st.analysis_level}`, true],
    [st.includes_extracted ? "#include: ON" : "#include: UNKNOWN", st.includes_extracted],
    [st.symbols_reconciled ? "Reconcile: ON" : "Reconcile: OFF", st.symbols_reconciled],
    [st.calls_resolved ? "Calls: ON" : "Calls: OFF", st.calls_resolved]
  ];
  for (const [label, ok] of items) {
    const span = document.createElement("span");
    span.className = `cap-badge ${ok ? "ok" : "warn"}`;
    span.textContent = label;
    capabilityBadges.appendChild(span);
  }
}

function renderBreadcrumbs() {
  breadcrumbsEl.replaceChildren();
  backButton.disabled = app.history.length === 0;

  if (app.view.level === "LEGACY") {
    const fnName = app.standaloneBundle?.function?.name || "Standalone Graph";
    const span = document.createElement("span");
    span.className = "crumb active";
    span.textContent = `${fnName} · ${app.view.graphKind}`;
    breadcrumbsEl.appendChild(span);
    return;
  }
  if (!app.project) return;

  const trail = [{ label: "Repository", level: "REPOSITORY", scopeId: null }];

  if (app.view.level === "MODULE") {
    const dir = app.project._dirById.get(Number(app.view.scopeId));
    if (dir && dir.path !== ".") {
      trail.push({ label: `Module: ${dir.path}/`, level: "MODULE", scopeId: dir.id });
    }
  } else if (app.view.level === "FILE") {
    const file = fileById(app.view.scopeId);
    const dir = findDirForFile(file);
    if (dir && dir.path !== ".") {
      trail.push({ label: `${dir.path}/`, level: "MODULE", scopeId: dir.id });
    }
    if (file) {
      trail.push({ label: file.rel_path.split("/").pop(), level: "FILE", scopeId: file.id });
    }
  } else if (app.view.level === "SYMBOL" || app.view.level === "FUNCTION") {
    const sym = findSymbol(app.view.scopeId);
    const file = sym ? fileById(sym.file_id) : null;
    const dir = findDirForFile(file);
    if (dir && dir.path !== ".") {
      trail.push({ label: `${dir.path}/`, level: "MODULE", scopeId: dir.id });
    }
    if (file) {
      trail.push({ label: file.rel_path.split("/").pop(), level: "FILE", scopeId: file.id });
    }
    if (sym) {
      trail.push({ label: `Symbol: ${sym.name}`, level: "SYMBOL", scopeId: sym.id });
      if (app.view.level === "FUNCTION") {
        trail.push({ label: `${sym.name}() · ${app.view.graphKind}`, level: "FUNCTION", scopeId: sym.id });
      }
    }
  }

  trail.forEach((item, idx) => {
    if (idx > 0) {
      const sep = document.createElement("span");
      sep.className = "crumb-sep";
      sep.textContent = "▸";
      breadcrumbsEl.appendChild(sep);
    }
    const isLast = idx === trail.length - 1;
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = `crumb${isLast ? " active" : ""}`;
    btn.textContent = item.label;
    if (!isLast) {
      btn.addEventListener("click", () => navigateTo({ level: item.level, scopeId: item.scopeId }));
    }
    breadcrumbsEl.appendChild(btn);
  });
}

function renderNavigator() {
  navList.replaceChildren();
  const q = navSearch.value.trim().toLowerCase();

  if (app.navTab === "files") {
    symbolScopeBar.hidden = true;
    if (!app.project) {
      const files = getActiveFiles();
      if (!files.length) {
        navList.innerHTML = `<p class="muted" style="padding:8px 12px">Load a project index to browse modules &amp; files.</p>`;
        return;
      }
      for (const f of files) {
        if (q && !f.path.toLowerCase().includes(q)) continue;
        const row = document.createElement("div");
        row.className = "tree-row";
        row.innerHTML = `<span class="tree-main">${f.path}</span><span class="badge">#${f.id}</span>`;
        navList.appendChild(row);
      }
      return;
    }

    /* Repository root shortcut */
    const rootRow = document.createElement("button");
    rootRow.type = "button";
    rootRow.className = `tree-row${app.view.level === "REPOSITORY" ? " selected" : ""}`;
    rootRow.innerHTML = `<span class="tree-main">Repository Overview<span class="tree-sub">${app.project.files.length} files</span></span><span class="badge dir">REPO</span>`;
    rootRow.addEventListener("click", () => navigateTo({ level: "REPOSITORY", scopeId: null }));
    navList.appendChild(rootRow);

    for (const d of app.project.directories || []) {
      if (d.path === ".") continue;
      if (q && !d.path.toLowerCase().includes(q)) continue;
      const selected = app.view.level === "MODULE" && Number(app.view.scopeId) === Number(d.id);
      const row = document.createElement("button");
      row.type = "button";
      row.className = `tree-row${selected ? " selected" : ""}`;
      row.innerHTML = `<span class="tree-main">${d.path}/<span class="tree-sub">${d.total_file_count} files · ${d.function_count} fns</span></span><span class="badge dir">MOD</span>`;
      row.addEventListener("click", () => navigateTo({ level: "MODULE", scopeId: d.id }));
      navList.appendChild(row);
    }

    for (const f of app.project.files || []) {
      if (q && !f.rel_path.toLowerCase().includes(q)) continue;
      const selected = app.view.level === "FILE" && Number(app.view.scopeId) === Number(f.id);
      const badgeCls = f.status === "FAILED" ? "err" : (f.role === "HEADER" ? "hdr" : "src");
      const badgeTxt = f.status === "FAILED" ? "FAIL" : (f.role === "HEADER" ? ".h" : ".c");
      const row = document.createElement("button");
      row.type = "button";
      row.className = `tree-row${selected ? " selected" : ""}`;
      row.innerHTML = `<span class="tree-main">${f.rel_path.split("/").pop()}<span class="tree-sub">${f.rel_path}</span></span><span class="badge ${badgeCls}">${badgeTxt}</span>`;
      row.addEventListener("click", () => navigateTo({ level: "FILE", scopeId: f.id }));
      navList.appendChild(row);
    }
    return;
  }

  /* Symbols Tab */
  symbolScopeBar.hidden = !app.project;
  let symbols = [];
  if (app.project) {
    const allRepo = allSymbolsToggle.checked || app.view.level === "REPOSITORY";
    if (!allRepo && app.view.level === "FUNCTION" && app.functionCache.has(String(app.view.scopeId))) {
      symbols = app.functionCache.get(String(app.view.scopeId)).symbols || [];
    } else if (!allRepo && app.view.level === "FILE") {
      symbols = (app.project.symbols || []).filter(s => Number(s.file_id) === Number(app.view.scopeId));
    } else if (!allRepo && app.view.level === "MODULE") {
      const dir = app.project._dirById.get(Number(app.view.scopeId));
      symbols = (app.project.symbols || []).filter(s => {
        const f = fileById(s.file_id);
        return f && dir && isPathUnderDir(f.dir_path, dir.path);
      });
    } else {
      symbols = app.project.symbols || [];
    }
  } else if (app.standaloneBundle) {
    symbols = app.standaloneBundle.symbols || [];
  }

  const filtered = symbols.filter(s =>
    `${s.name || ""} ${s.type || ""} ${s.type_repr || ""}`.toLowerCase().includes(q)
  );

  if (!filtered.length) {
    navList.innerHTML = `<p class="muted" style="padding:8px 12px">No matching symbols in scope.</p>`;
    return;
  }

  for (const s of filtered) {
    const file = fileById(s.file_id || s.source_range?.file_id);
    const isFnDef = s.type === "FUNCTION_DEF";
    const selected = (app.view.level === "SYMBOL" || app.view.level === "FUNCTION") &&
                     Number(app.view.scopeId) === Number(s.id);
    const row = document.createElement("button");
    row.type = "button";
    row.className = `tree-row${selected ? " selected" : ""}`;
    row.innerHTML = `<span class="tree-main">${s.name || `<anon #${s.id}>`}<span class="tree-sub">${s.type_repr || (file ? file.rel_path : s.type)}</span></span><span class="badge${isFnDef ? " fn" : ""}">${s.type.replace("_DEF", "").replace("_DECL", " DECL")}</span>`;
    row.addEventListener("click", () => {
      if (app.project) {
        if (isFnDef && (s.available_graphs?.length || 0) > 0) {
          navigateTo({ level: "FUNCTION", scopeId: s.id });
        } else {
          navigateTo({ level: "SYMBOL", scopeId: s.id });
        }
      } else {
        inspectLegacySymbol(s);
      }
    });
    navList.appendChild(row);
  }
}

function inspectLegacySymbol(symbol) {
  inspector.replaceChildren();
  markInspectorUpdated();
  const h2 = document.createElement("h2");
  h2.textContent = symbol.name || `Symbol #${symbol.id}`;
  inspector.appendChild(h2);
  addProps(inspector, [
    ["Symbol ID", symbol.id],
    ["Kind", symbol.type],
    ["Type", symbol.type_repr || symbol.type_id],
    ["Linkage", symbol.linkage],
    ["Storage", symbol.storage_class],
    ["Definition", symbol.definition_id || null],
    ["Location", formatLocation(symbol.source_range)]
  ]);
  const g = app.renderedGraph;
  if (!g) return;
  const matches = g.rawNodes.filter(n =>
    String(n.data?.variable_id) === String(symbol.id) ||
    String(n.data?.ir_entity_id) === String(symbol.id)
  );
  if (matches.length) {
    const links = document.createElement("div");
    links.className = "links";
    for (const n of matches) {
      const btn = document.createElement("button");
      btn.textContent = `${n.title} (#${n.rawId})`;
      btn.addEventListener("click", () => inspectGraphItem(n, true));
      links.appendChild(btn);
    }
    addSection(inspector, "Related Graph Nodes", links);
  }
}

/* ============================================================================
 * Lazy Function Bundle Loader & Navigation Controller
 * ============================================================================ */

async function loadFunctionBundleFor(fnSym) {
  const key = String(fnSym.id);
  if (app.functionCache.has(key)) return app.functionCache.get(key);
  if (!fnSym.bundle_path) {
    throw new Error(`No function graph bundle was exported for '${fnSym.name}'.`);
  }

  /* 1. Check Open Folder local File map */
  const localFile = app.localBundleFiles.get(fnSym.bundle_path);
  if (localFile) {
    const parsed = JSON.parse(await localFile.text());
    app.functionCache.set(key, parsed);
    return parsed;
  }

  /* 2. Fetch relative to projectBaseUrl over HTTP */
  if (app.projectBaseUrl) {
    const url = new URL(fnSym.bundle_path, app.projectBaseUrl).toString();
    const resp = await fetch(url);
    if (!resp.ok) {
      throw new Error(`Could not fetch ${fnSym.bundle_path} (HTTP ${resp.status}).`);
    }
    const parsed = await resp.json();
    app.functionCache.set(key, parsed);
    return parsed;
  }

  throw new Error(
    `Function bundle '${fnSym.bundle_path}' is not loaded. Use "Open Folder" to select the export directory, or serve over HTTP with ?project=...`
  );
}

function populateGraphDropdown(kinds, activeKind) {
  graphSelect.replaceChildren();
  for (const k of kinds) {
    const opt = document.createElement("option");
    opt.value = k;
    opt.textContent = GRAPH_LABELS[k] || k;
    graphSelect.appendChild(opt);
  }
  graphSelect.disabled = kinds.length === 0;
  if (kinds.includes(activeKind)) graphSelect.value = activeKind;
}

async function navigateTo(target, pushHistory = true, savedSnapshot = null) {
  try {
    if (pushHistory && app.view.level !== "NONE") {
      app.history.push({
        view: { ...app.view },
        edgeFilter: edgeFilter.value,
        labelMode: labelMode.value,
        transform: { ...app.transform }
      });
    }

    const level = target.level;
    const scopeId = target.scopeId ?? null;
    let fnBundle = null;

    if (level === "FUNCTION") {
      const fnSym = findSymbol(scopeId);
      if (!fnSym) throw new Error(`Function symbol #${scopeId} not found.`);
      fnBundle = await loadFunctionBundleFor(fnSym);
    } else if (level === "LEGACY") {
      fnBundle = app.standaloneBundle;
    }

    const kinds = availableGraphsForView(level, scopeId, fnBundle);
    if (!kinds.length) {
      throw new Error(`No graph views are available at ${level} scope for the current analysis level.`);
    }

    let chosenKind = target.graphKind;
    if (!chosenKind || !kinds.includes(chosenKind)) {
      if (level === "FUNCTION" || level === "LEGACY") {
        chosenKind = kinds.includes(app.preferredFnGraph)
          ? app.preferredFnGraph
          : (kinds.includes("PDG") ? "PDG" : kinds[0]);
      } else {
        chosenKind = kinds[0];
      }
    }
    if (level === "FUNCTION") app.preferredFnGraph = chosenKind;

    app.view = {
      level,
      scopeId,
      graphKind: chosenKind,
      selectedNodeId: savedSnapshot?.view?.selectedNodeId || null
    };

    populateGraphDropdown(kinds, chosenKind);
    levelPill.textContent = level;

    let model;
    let titleText = "IMUS Explorer";

    if (level === "REPOSITORY") {
      titleText = `Repository · ${GRAPH_LABELS[chosenKind]}`;
      if (chosenKind === "REPO_MODULES") model = buildRepoModulesGraph();
      else if (chosenKind === "REPO_INCLUDES") model = buildRepoFileGraph("INCLUDE");
      else if (chosenKind === "REPO_SEMANTIC") model = buildRepoFileGraph("SEMANTIC");
      else model = buildCallGraph(() => true);
    } else if (level === "MODULE") {
      const dir = app.project._dirById.get(Number(scopeId));
      titleText = `Module ${dir?.path || ""}/ · ${GRAPH_LABELS[chosenKind]}`;
      if (chosenKind === "MODULE_INTERNAL") model = buildModuleInternalGraph(scopeId);
      else {
        model = buildCallGraph(sym => {
          const f = fileById(sym.file_id);
          return f && dir && isPathUnderDir(f.dir_path, dir.path);
        });
      }
    } else if (level === "FILE") {
      const file = fileById(scopeId);
      titleText = `${file?.rel_path || "File"} · ${GRAPH_LABELS[chosenKind]}`;
      if (chosenKind === "FILE_DEPS") model = buildFileDepsGraph(scopeId);
      else {
        const symsInFile = (app.project.symbols || [])
          .filter(s => Number(s.file_id) === Number(scopeId) && s.parent_id == null)
          .map(s => s.id);
        model = buildSymbolNeighborhoodGraph(symsInFile, file);
      }
    } else if (level === "SYMBOL") {
      const sym = findSymbol(scopeId);
      titleText = `${sym?.name || "Symbol"} · ${GRAPH_LABELS[chosenKind]}`;
      if (chosenKind === "SYMBOL_CALLS") {
        model = buildCallGraph(s => Number(s.id) === Number(scopeId));
      } else {
        model = buildSymbolNeighborhoodGraph([scopeId]);
      }
    } else if (level === "FUNCTION") {
      const sym = findSymbol(scopeId);
      titleText = `${sym?.name || "Function"}() · ${chosenKind}`;
      model = buildFunctionOrLegacyGraph(fnBundle, chosenKind);
    } else {
      const fnName = fnBundle?.function?.name || "Graph";
      titleText = `${fnName} · ${chosenKind}`;
      model = buildFunctionOrLegacyGraph(fnBundle, chosenKind);
    }

    pageTitle.textContent = titleText;
    if (savedSnapshot?.labelMode) labelMode.value = savedSnapshot.labelMode;
    await renderGraphModel(model, savedSnapshot?.transform || null);

    if (savedSnapshot?.edgeFilter) {
      edgeFilter.value = savedSnapshot.edgeFilter;
      applyEdgeFilter();
    }
    if (app.view.selectedNodeId && app.renderedGraph?.nodes.has(String(app.view.selectedNodeId))) {
      inspectGraphItem(app.renderedGraph.nodes.get(String(app.view.selectedNodeId)), false);
    }

    renderBreadcrumbs();
    renderNavigator();
  } catch (err) {
    setStatus(err.message, true);
  }
}

/* ============================================================================
 * Payload Ingestion (Project Index, Folder Drop, Legacy Bundle / Single Graph)
 * ============================================================================ */

async function loadJsonPayload(data, sourceUrl = null) {
  if (!data || (data.version !== "0.1" && data.version !== "0.2") || !Array.isArray(data.files)) {
    throw new Error("Unsupported analysis JSON; expected version 0.1 or 0.2.");
  }

  app.history = [];
  app.functionCache.clear();

  if (data.graph_kind === "PROJECT_INDEX") {
    app.project = data;
    app.standaloneBundle = null;
    app.projectBaseUrl = sourceUrl ? new URL(".", new URL(sourceUrl, window.location.href)).toString() : null;
    indexProject(app.project);
    renderCapabilityBadges();
    await navigateTo({ level: "REPOSITORY", scopeId: null }, false);
    return;
  }

  /* Standalone single-function BUNDLE or legacy single-graph JSON */
  app.project = null;
  app.projectBaseUrl = null;
  capabilityBadges.replaceChildren();

  if (!data.graphs) {
    if (!Array.isArray(data.entities) || !Array.isArray(data.edges)) {
      throw new Error("The JSON does not contain a valid graph.");
    }
    const inferredKind = data.graph_kind ||
      (data.entities.some(e => e.type === "TRANSLATION_UNIT" || e.type === "STRUCT_DEF") ? "IR" : "PDG");
    data.graphs = { [inferredKind]: data };
  }
  app.standaloneBundle = data;
  await navigateTo({ level: "LEGACY", scopeId: data.function?.id || null }, false);
}

/* ============================================================================
 * Event Listeners
 * ============================================================================ */

fileInput.addEventListener("change", async () => {
  const file = fileInput.files?.[0];
  if (!file) return;
  try {
    app.localBundleFiles.clear();
    await loadJsonPayload(JSON.parse(await file.text()), null);
  } catch (err) {
    setStatus(err.message, true);
  }
});

folderInput.addEventListener("change", async () => {
  const files = [...(folderInput.files || [])];
  if (!files.length) return;
  try {
    app.localBundleFiles.clear();
    let indexFile = null;
    for (const f of files) {
      const rel = (f.webkitRelativePath || f.name).replace(/\\/g, "/");
      if (rel.endsWith("/project.analysis.json") || rel === "project.analysis.json") {
        indexFile = f;
      } else {
        const idx = rel.indexOf("functions/");
        if (idx >= 0) {
          app.localBundleFiles.set(rel.slice(idx), f);
        }
      }
    }
    if (!indexFile) {
      throw new Error("Selected folder does not contain project.analysis.json.");
    }
    await loadJsonPayload(JSON.parse(await indexFile.text()), null);
  } catch (err) {
    setStatus(err.message, true);
  }
});

backButton.addEventListener("click", () => {
  const prev = app.history.pop();
  if (prev) navigateTo(prev.view, false, prev);
});

window.addEventListener("keydown", ev => {
  const tag = document.activeElement?.tagName;
  const typing = tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT";
  if (ev.altKey && ev.key === "ArrowLeft" && app.history.length > 0) {
    ev.preventDefault();
    const prev = app.history.pop();
    if (prev) navigateTo(prev.view, false, prev);
  } else if (ev.key === "Escape" && app.pinnedNodeId != null) {
    clearPinnedFocus();
  } else if (!typing && !ev.metaKey && !ev.ctrlKey && !ev.altKey && ev.key === "[") {
    ev.preventDefault();
    setNavCollapsed(!workspace.classList.contains("nav-collapsed"));
  } else if (!typing && !ev.metaKey && !ev.ctrlKey && !ev.altKey && ev.key === "]") {
    ev.preventDefault();
    setInspectorCollapsed(!workspace.classList.contains("inspector-collapsed"));
  }
});

toggleNavBtn?.addEventListener("click", () => {
  setNavCollapsed(!workspace.classList.contains("nav-collapsed"));
});
collapseNavBtn?.addEventListener("click", () => setNavCollapsed(true));
edgeOpenNav?.addEventListener("click", () => setNavCollapsed(false));

toggleInspectorBtn?.addEventListener("click", () => {
  setInspectorCollapsed(!workspace.classList.contains("inspector-collapsed"));
});
collapseInspectorBtn?.addEventListener("click", () => setInspectorCollapsed(true));
edgeOpenInspector?.addEventListener("click", () => setInspectorCollapsed(false));

if (typeof ResizeObserver !== "undefined" && canvasPane) {
  new ResizeObserver(() => {
    if (app.activeRepresentation === "matrix" && app.matrixState) {
      drawMatrixCanvas();
    }
  }).observe(canvasPane);
}

graphSelect.addEventListener("change", () => {
  navigateTo({ level: app.view.level, scopeId: app.view.scopeId, graphKind: graphSelect.value }, false);
});

edgeFilter.addEventListener("change", applyEdgeFilter);

labelMode.addEventListener("change", () => {
  if (app.view.level !== "NONE") {
    navigateTo({ level: app.view.level, scopeId: app.view.scopeId, graphKind: app.view.graphKind }, false);
  }
});

tabFiles.addEventListener("click", () => {
  app.navTab = "files";
  tabFiles.classList.add("active");
  tabSymbols.classList.remove("active");
  renderNavigator();
});

tabSymbols.addEventListener("click", () => {
  app.navTab = "symbols";
  tabSymbols.classList.add("active");
  tabFiles.classList.remove("active");
  renderNavigator();
});

navSearch.addEventListener("input", renderNavigator);
allSymbolsToggle.addEventListener("change", renderNavigator);

if (viewMode) {
  viewMode.addEventListener("change", () => {
    if (app.lastModel) {
      const savedEdge = edgeFilter.value;
      renderGraphModel(app.lastModel).then(() => {
        if (savedEdge && savedEdge !== "all") {
          edgeFilter.value = savedEdge;
          applyEdgeFilter();
        }
      }).catch(err => setStatus(err.message, true));
    }
  });
}

document.getElementById("fit-button").addEventListener("click", () => {
  if (app.activeRepresentation === "matrix") {
    fitMatrixView();
    return;
  }
  const b = viewport.getBBox();
  fitGraph(b.width || 1, b.height || 1);
});

document.getElementById("reset-button").addEventListener("click", () => {
  if (app.activeRepresentation === "matrix" && app.matrixState) {
    app.matrixState.ox = 0;
    app.matrixState.oy = 0;
    app.matrixState.cellSize = 16;
    drawMatrixCanvas();
    return;
  }
  app.transform = { x: 0, y: 0, scale: 1 };
  setTransform();
});

/* Dependency Structure Matrix (DSM) Canvas Interactions */
function matrixHitTest(ev) {
  const ms = app.matrixState;
  if (!ms || !matrixCanvas) return null;
  const rect = matrixCanvas.getBoundingClientRect();
  const x = ev.clientX - rect.left;
  const y = ev.clientY - rect.top;
  const row = Math.floor((y - ms.labelH - ms.oy) / ms.cellSize);
  const col = Math.floor((x - ms.labelW - ms.ox) / ms.cellSize);
  const inGrid = x >= ms.labelW && y >= ms.labelH && row >= 0 && row < ms.nodes.length && col >= 0 && col < ms.nodes.length;
  const inRowLabel = x < ms.labelW && y >= ms.labelH && row >= 0 && row < ms.nodes.length;
  const inColLabel = y < ms.labelH && x >= ms.labelW && col >= 0 && col < ms.nodes.length;
  return { x, y, row, col, inGrid, inRowLabel, inColLabel };
}

if (matrixCanvas) {
  matrixCanvas.addEventListener("wheel", ev => {
    const ms = app.matrixState;
    if (!ms) return;
    ev.preventDefault();
    const step = ev.deltaY < 0 ? 2 : -2;
    ms.cellSize = Math.max(6, Math.min(36, ms.cellSize + step));
    drawMatrixCanvas();
  }, { passive: false });

  matrixCanvas.addEventListener("pointerdown", ev => {
    const ms = app.matrixState;
    if (!ms) return;
    ms.didDrag = false;
    ms.panStart = { x: ev.clientX, y: ev.clientY, ox: ms.ox, oy: ms.oy };
    matrixCanvas.classList.add("dragging");
    matrixCanvas.setPointerCapture(ev.pointerId);
  });

  matrixCanvas.addEventListener("pointermove", ev => {
    const ms = app.matrixState;
    if (!ms) return;
    if (ms.panStart) {
      const dx = ev.clientX - ms.panStart.x;
      const dy = ev.clientY - ms.panStart.y;
      if (Math.abs(dx) > 4 || Math.abs(dy) > 4) ms.didDrag = true;
      ms.ox = ms.panStart.ox + dx;
      ms.oy = ms.panStart.oy + dy;
      matrixTooltip.hidden = true;
      drawMatrixCanvas();
      return;
    }
    const hit = matrixHitTest(ev);
    if (!hit) return;
    const prevR = ms.hoverRow;
    const prevC = ms.hoverCol;
    ms.hoverRow = (hit.inGrid || hit.inRowLabel) ? hit.row : -1;
    ms.hoverCol = (hit.inGrid || hit.inColLabel) ? hit.col : -1;
    if (ms.hoverRow !== prevR || ms.hoverCol !== prevC) {
      drawMatrixCanvas();
    }
    if (hit.inGrid) {
      const rec = ms.cellMap.get(hit.row * ms.nodes.length + hit.col);
      if (rec) {
        const src = ms.nodes[hit.row];
        const dst = ms.nodes[hit.col];
        const kinds = [...new Set(rec.edges.map(e => e.kind))].join(", ");
        matrixTooltip.textContent = `${src.title} → ${dst.title}\n${kinds} (×${rec.totalWeight})${rec.cycle ? " · MUTUAL CYCLE" : ""}`;
        matrixTooltip.style.left = `${Math.min(hit.x + 14, matrixCanvas.clientWidth - 260)}px`;
        matrixTooltip.style.top = `${Math.max(8, hit.y - 44)}px`;
        matrixTooltip.hidden = false;
      } else {
        matrixTooltip.hidden = true;
      }
    } else if (hit.inRowLabel || hit.inColLabel) {
      const n = ms.nodes[hit.inRowLabel ? hit.row : hit.col];
      const outN = (app.outgoingAdj.get(String(n.id)) || []).length;
      const inN = (app.incomingAdj.get(String(n.id)) || []).length;
      matrixTooltip.textContent = `${n.title}\n${n.subtitle || n.badge || ""}\nout: ${outN} · in: ${inN} (dbl-click to drill down)`;
      matrixTooltip.style.left = `${Math.min(hit.x + 14, matrixCanvas.clientWidth - 260)}px`;
      matrixTooltip.style.top = `${Math.max(8, hit.y + 12)}px`;
      matrixTooltip.hidden = false;
    } else {
      matrixTooltip.hidden = true;
    }
  });

  matrixCanvas.addEventListener("pointerup", () => {
    const ms = app.matrixState;
    if (!ms) return;
    ms.panStart = null;
    matrixCanvas.classList.remove("dragging");
  });

  matrixCanvas.addEventListener("pointerleave", () => {
    const ms = app.matrixState;
    if (!ms) return;
    ms.hoverRow = -1;
    ms.hoverCol = -1;
    matrixTooltip.hidden = true;
    drawMatrixCanvas();
  });

  matrixCanvas.addEventListener("click", ev => {
    const ms = app.matrixState;
    if (!ms || ms.didDrag) return;
    const hit = matrixHitTest(ev);
    if (!hit) return;
    if (hit.inGrid) {
      const rec = ms.cellMap.get(hit.row * ms.nodes.length + hit.col);
      if (rec && rec.edges.length > 0) {
        ms.selectedIdx = -1;
        inspectEdge(rec.edges[0]);
        drawMatrixCanvas();
      }
    } else if (hit.inRowLabel || hit.inColLabel) {
      const idx = hit.inRowLabel ? hit.row : hit.col;
      ms.selectedIdx = idx;
      inspectGraphItem(ms.nodes[idx]);
      drawMatrixCanvas();
    }
  });

  matrixCanvas.addEventListener("dblclick", ev => {
    const ms = app.matrixState;
    if (!ms) return;
    const hit = matrixHitTest(ev);
    if (!hit) return;
    if (hit.inRowLabel || hit.inColLabel) {
      const idx = hit.inRowLabel ? hit.row : hit.col;
      activateDrillDown(ms.nodes[idx]);
    }
  });
}

canvas.addEventListener("wheel", ev => {
  ev.preventDefault();
  const factor = ev.deltaY < 0 ? 1.1 : 0.9;
  app.transform.scale = Math.min(4, Math.max(0.03, app.transform.scale * factor));
  setTransform();
}, { passive: false });

canvas.addEventListener("pointerdown", ev => {
  if (ev.target.closest(".node, .edge, .group-node, #graph-legend")) return;
  app.didDrag = false;
  app.panStart = { x: ev.clientX, y: ev.clientY, tx: app.transform.x, ty: app.transform.y };
  canvas.classList.add("dragging");
  canvas.setPointerCapture(ev.pointerId);
});

canvas.addEventListener("click", ev => {
  if (ev.target.closest(".node, .edge, .group-node, #graph-legend")) return;
  if (!app.didDrag && app.pinnedNodeId != null) {
    clearPinnedFocus();
  }
  app.didDrag = false;
});

const legendEl = document.getElementById("graph-legend");
const legendToggle = document.getElementById("legend-toggle");
const legendChevron = document.getElementById("legend-chevron");
if (legendToggle && legendEl) {
  legendToggle.addEventListener("click", () => {
    const collapsed = legendEl.classList.toggle("collapsed");
    legendToggle.setAttribute("aria-expanded", String(!collapsed));
    if (legendChevron) legendChevron.textContent = collapsed ? "▴" : "▾";
  });
}

canvas.addEventListener("pointermove", ev => {
  if (!app.panStart) return;
  const dx = ev.clientX - app.panStart.x;
  const dy = ev.clientY - app.panStart.y;
  if (Math.abs(dx) > 4 || Math.abs(dy) > 4) app.didDrag = true;
  app.transform.x = app.panStart.tx + dx;
  app.transform.y = app.panStart.ty + dy;
  setTransform();
});

canvas.addEventListener("pointerup", () => {
  app.panStart = null;
  canvas.classList.remove("dragging");
});

window.addEventListener("resize", () => {
  if (!app.renderedGraph?.rawNodes?.length) return;
  if (app.activeRepresentation === "matrix") {
    drawMatrixCanvas();
    return;
  }
  const b = viewport.getBBox();
  fitGraph(b.width || 1, b.height || 1);
});

/* Initial URL Boot (?project=... or ?graph=..., with HTTP auto-discovery fallback) */
if (typeof ELK === "undefined") {
  setStatus("ELK.js did not load; check internet access.", true);
}
const params = new URLSearchParams(window.location.search);
const bootUrl = params.get("project") || params.get("graph");
if (bootUrl) {
  setStatus(`Loading ${bootUrl}…`);
  fetch(bootUrl)
    .then(resp => {
      if (!resp.ok) throw new Error(`Could not load ${bootUrl}: HTTP ${resp.status}`);
      return resp.json();
    })
    .then(json => loadJsonPayload(json, bootUrl))
    .catch(err => setStatus(err.message, true));
} else if (window.location.protocol === "http:" || window.location.protocol === "https:") {
  const defaultUrl = "/data/project.analysis.json";
  setStatus(`Loading ${defaultUrl}…`);
  fetch(defaultUrl)
    .then(resp => {
      if (!resp.ok) return null;
      return resp.json();
    })
    .then(json => {
      if (json) return loadJsonPayload(json, defaultUrl);
      setStatus("No graph loaded");
    })
    .catch(err => setStatus(err.message, true));
}
