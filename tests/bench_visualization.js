#!/usr/bin/env node
"use strict";

/*
 * Dynamic Cross-Platform Visualization, ELK Layout & Scalability Benchmark
 * Works on macOS, Alpine Linux (musl), and Debian/Ubuntu for ANY exported project.
 */

const fs = require("fs");
const path = require("path");
const os = require("os");
const https = require("https");

const ELK_CDN_URL = "https://cdn.jsdelivr.net/npm/elkjs@0.9.3/lib/elk.bundled.js";

function downloadFile(url, destPath) {
  return new Promise((resolve, reject) => {
    fs.mkdirSync(path.dirname(destPath), { recursive: true });
    const tmpPath = `${destPath}.tmp.${process.pid}`;
    const file = fs.createWriteStream(tmpPath);
    const req = https.get(url, { timeout: 15000 }, resp => {
      if (resp.statusCode >= 300 && resp.statusCode < 400 && resp.headers.location) {
        file.close();
        fs.rmSync(tmpPath, { force: true });
        downloadFile(resp.headers.location, destPath).then(resolve, reject);
        return;
      }
      if (resp.statusCode !== 200) {
        file.close();
        fs.rmSync(tmpPath, { force: true });
        reject(new Error(`HTTP ${resp.statusCode} fetching ${url}`));
        return;
      }
      resp.pipe(file);
      file.on("finish", () => {
        file.close(() => {
          fs.renameSync(tmpPath, destPath);
          resolve(destPath);
        });
      });
    });
    req.on("timeout", () => {
      req.destroy(new Error("timeout"));
    });
    req.on("error", err => {
      file.close();
      fs.rmSync(tmpPath, { force: true });
      reject(err);
    });
  });
}

async function loadElkConstructor(cacheDir) {
  const candidates = [
    process.env.ELK_BUNDLE_PATH,
    path.join(cacheDir, "elk.bundled.js"),
    path.join(path.dirname(cacheDir), "elk.bundled.js"),
    path.resolve(__dirname, "..", "build", "elk.bundled.js"),
    path.resolve(__dirname, "..", "build-lima", "elk.bundled.js"),
    path.resolve(__dirname, "..", "node_modules", "elkjs", "lib", "elk.bundled.js")
  ].filter(Boolean);

  for (const p of candidates) {
    if (fs.existsSync(p)) {
      return { ELK: require(path.resolve(p)), bundlePath: path.resolve(p) };
    }
  }

  const targetCache = path.join(path.dirname(path.resolve(cacheDir)), "elk.bundled.js");
  try {
    console.log(`Caching elkjs@0.9.3 bundle -> ${targetCache}`);
    await downloadFile(ELK_CDN_URL, targetCache);
    return { ELK: require(targetCache), bundlePath: targetCache };
  } catch (err) {
    return { ELK: null, error: err.message };
  }
}

/* ============================================================================
 * Graph Model Builders (Matching graph-ui/analysis.js Semantics)
 * ============================================================================ */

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

function isPathUnderDir(candidateDirPath, ancestorDirPath) {
  if (ancestorDirPath === ".") return true;
  return candidateDirPath === ancestorDirPath || candidateDirPath.startsWith(`${ancestorDirPath}/`);
}

function topModuleAncestor(project, dirPath, baseDirPath = ".") {
  if (dirPath === baseDirPath) return project._dirByPath.get(baseDirPath) || null;
  if (!isPathUnderDir(dirPath, baseDirPath)) {
    const topSeg = dirPath.split("/")[0];
    return project._dirByPath.get(topSeg) || project._dirByPath.get(dirPath) || null;
  }
  const suffix = baseDirPath === "." ? dirPath : dirPath.slice(baseDirPath.length + 1);
  const firstSeg = suffix.split("/")[0];
  const childPath = baseDirPath === "." ? firstSeg : `${baseDirPath}/${firstSeg}`;
  return project._dirByPath.get(childPath) || project._dirByPath.get(dirPath) || null;
}

function buildModuleInternalGraph(p, dirId) {
  const dir = p._dirById.get(Number(dirId)) || p._dirByPath.get(".");
  if (!dir) return { direction: "RIGHT", groups: [], nodes: [], edges: [] };
  const groupId = `group:dir:${dir.id}`;
  const groups = [{ id: groupId }];
  const internalFiles = (p.files || []).filter(f => isPathUnderDir(f.dir_path, dir.path));
  const internalSet = new Set(internalFiles.map(f => Number(f.id)));
  const nodes = internalFiles.map(f => ({ id: `file:${f.id}`, parentId: groupId }));
  const nodeIds = new Set(nodes.map(n => n.id));
  const edges = [];

  for (const fe of p.file_edges || []) {
    const sIn = internalSet.has(Number(fe.source_file_id));
    const tIn = internalSet.has(Number(fe.target_file_id));
    if (!sIn && !tIn) continue;
    for (const fid of [fe.source_file_id, fe.target_file_id]) {
      const key = `file:${fid}`;
      if (!nodeIds.has(key) && p._fileById.has(Number(fid))) {
        nodes.push({ id: key, parentId: null });
        nodeIds.add(key);
      }
    }
    edges.push({
      id: `fe:${fe.id}`,
      source_id: `file:${fe.source_file_id}`,
      target_id: `file:${fe.target_file_id}`,
      kind: fe.kind,
      hasLabel: true
    });
  }
  return { direction: "RIGHT", groups, nodes, edges };
}

function buildRepoModulesGraph(p) {
  const rootDir = p._dirByPath.get(".");
  const childDirs = rootDir ? (p._childrenByDir.get(rootDir.id) || []) : [];
  if (childDirs.length === 0) {
    return buildModuleInternalGraph(p, rootDir ? rootDir.id : 1);
  }
  const nodes = [];
  const nodeMap = new Map();
  for (const d of childDirs) {
    const id = `dir:${d.id}`;
    nodes.push({ id });
    nodeMap.set(id, true);
  }
  for (const fid of rootDir?.file_ids || []) {
    if (p._fileById.has(Number(fid))) {
      const id = `file:${fid}`;
      nodes.push({ id });
      nodeMap.set(id, true);
    }
  }
  const edgeAgg = new Map();
  for (const fe of p.file_edges || []) {
    const sf = p._fileById.get(Number(fe.source_file_id));
    const tf = p._fileById.get(Number(fe.target_file_id));
    if (!sf || !tf) continue;
    const sEndpoint = sf.dir_path === "." ? `file:${sf.id}` : `dir:${topModuleAncestor(p, sf.dir_path, ".")?.id}`;
    const tEndpoint = tf.dir_path === "." ? `file:${tf.id}` : `dir:${topModuleAncestor(p, tf.dir_path, ".")?.id}`;
    if (!nodeMap.has(sEndpoint) || !nodeMap.has(tEndpoint) || sEndpoint === tEndpoint) continue;
    const key = `${sEndpoint}->${tEndpoint}:${fe.kind}`;
    if (!edgeAgg.has(key)) {
      edgeAgg.set(key, {
        id: `me:${edgeAgg.size + 1}`,
        source_id: sEndpoint,
        target_id: tEndpoint,
        kind: fe.kind,
        hasLabel: true
      });
    }
  }
  return { direction: "RIGHT", groups: [], nodes, edges: [...edgeAgg.values()] };
}

function buildRepoFileGraph(p, mode) {
  const nodes = (p.files || []).map(f => ({ id: `file:${f.id}` }));
  const edges = [];
  if (mode === "INCLUDE") {
    const extNodes = new Set();
    for (const inc of p.file_includes || []) {
      const srcId = `file:${inc.source_file_id}`;
      if (inc.resolution === "RESOLVED" && inc.target_file_id) {
        edges.push({
          id: `inc:${inc.id}`,
          source_id: srcId,
          target_id: `file:${inc.target_file_id}`,
          kind: "INCLUDE",
          hasLabel: true
        });
      } else {
        const extKey = `extinc:${inc.resolution}:${inc.raw_path}`;
        if (!extNodes.has(extKey)) {
          extNodes.add(extKey);
          nodes.push({ id: extKey });
        }
        edges.push({
          id: `inc:${inc.id}`,
          source_id: srcId,
          target_id: extKey,
          kind: inc.resolution === "UNRESOLVED" ? "UNRESOLVED_CALL" : "INCLUDE",
          hasLabel: true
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
        hasLabel: true
      });
    }
  }
  return { direction: "RIGHT", groups: [], nodes, edges };
}

function buildRepoCallGraph(p) {
  const includedIds = new Set();
  for (const sym of p.symbols || []) {
    if (sym.type === "FUNCTION_DEF" || sym.type === "FUNCTION_DECL") {
      includedIds.add(Number(sym.id));
    }
  }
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
  const nodes = [];
  for (const id of includedIds) {
    const sym = p._symById.get(id);
    if (sym && sym.type === "FUNCTION_DEF") nodes.push({ id: `sym:${id}` });
  }
  for (const id of includedIds) {
    const sym = p._symById.get(id);
    if (sym && sym.type !== "FUNCTION_DEF") nodes.push({ id: `sym:${id}` });
  }
  const extTargets = new Set();
  const edges = [];
  for (const se of relevantEdges) {
    let targetNodeId;
    if (se.target_id != null && p._symById.has(Number(se.target_id))) {
      targetNodeId = `sym:${se.target_id}`;
    } else {
      const key = `extfn:${se.kind}:${se.target_name || "indirect"}`;
      if (!extTargets.has(key)) {
        extTargets.add(key);
        nodes.push({ id: key });
      }
      targetNodeId = key;
    }
    edges.push({
      id: `se:${se.id}`,
      source_id: `sym:${se.source_id}`,
      target_id: targetNodeId,
      kind: se.kind,
      hasLabel: se.kind !== "CALL"
    });
  }
  return { direction: "RIGHT", groups: [], nodes, edges };
}

function buildPdgModel(bundle) {
  const rawGraph = bundle.graphs?.PDG;
  if (!rawGraph) return null;
  const entities = rawGraph.entities || [];
  const topFns = entities.filter(e => e.type === "FUNCTION_DEF" && e.parent_id == null);
  let stripWrapper = false;
  if (topFns.length === 1 && entities.length > 1) {
    const wid = String(topFns[0].id);
    stripWrapper = entities.every(e => String(e.id) === wid || String(e.parent_id) === wid);
  }
  const rawEntities = stripWrapper
    ? entities.filter(e => e.type !== "FUNCTION_DEF" || e.parent_id != null)
    : entities;
  const nodes = rawEntities.map(e => ({ id: String(e.id) }));
  const validIds = new Set(nodes.map(n => n.id));
  const edges = (rawGraph.edges || [])
    .filter(e => validIds.has(String(e.source_id)) && validIds.has(String(e.target_id)))
    .map(edge => {
      const hasLbl = Boolean(
        (edge.edge_type && edge.edge_type !== "UNCONDITIONAL") ||
        (edge.control_edge_type && edge.control_edge_type !== "NONE" && edge.control_edge_type !== "UNCONDITIONAL") ||
        (edge.alias_kind && edge.alias_kind !== "NONE")
      );
      return {
        id: String(edge.id),
        source_id: String(edge.source_id),
        target_id: String(edge.target_id),
        kind: edge.kind,
        hasLabel: hasLbl
      };
    });
  return { direction: "RIGHT", groups: [], nodes, edges };
}

/* ============================================================================
 * ELK Execution & Exact SVG DOM Census (Matching analysis.js renderGraphModel)
 * ============================================================================ */

async function benchmarkModel(ELK, model, trials = 1) {
  const groups = model.groups || [];
  const nodes = model.nodes || [];
  const edges = model.edges || [];
  if (nodes.length === 0 && groups.length === 0) {
    return {
      nodes: 0, edges: 0, groups: 0,
      elk_mean_ms: 0, elk_min_ms: 0, elk_max_ms: 0,
      projected_svg_elements: 20, path_vertices: 0, dashed_paths: 0
    };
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
    const elkNode = { id: n.id, width: 235, height: 70 };
    if (n.parentId && groupMap.has(n.parentId)) {
      groupMap.get(n.parentId).children.push(elkNode);
      parentByNodeId.set(n.id, n.parentId);
    } else {
      topChildren.push(elkNode);
    }
  }

  const allValidIds = new Set([...groupMap.keys(), ...nodes.map(n => n.id)]);
  const validEdges = edges.filter(e => allValidIds.has(e.source_id) && allValidIds.has(e.target_id));
  const rootElkEdges = [];
  for (const e of validEdges) {
    const elkEdge = { id: e.id, sources: [e.source_id], targets: [e.target_id] };
    const sp = parentByNodeId.get(e.source_id) || null;
    const dp = parentByNodeId.get(e.target_id) || null;
    if (sp && sp === dp && groupMap.has(sp)) {
      groupMap.get(sp).edges.push(elkEdge);
    } else {
      rootElkEdges.push(elkEdge);
    }
  }

  const times = [];
  let lastLayout = null;
  for (let t = 0; t < trials; t++) {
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
      children: structuredClone(topChildren),
      edges: structuredClone(rootElkEdges)
    };
    const t0 = performance.now();
    lastLayout = await new ELK().layout(elkGraph);
    times.push(performance.now() - t0);
  }

  const edgeById = new Map(validEdges.map(e => [e.id, e]));
  let pathCount = 0;
  let labelCount = 0;
  let vertices = 0;
  let dashedPaths = 0;

  function countEdges(container) {
    for (const le of container.edges || []) {
      const e = edgeById.get(le.id);
      if (!e) continue;
      const isDashed = e.kind === "UNRESOLVED_CALL" || e.kind === "INDIRECT_CALL" ||
                       e.kind === "MEMORY_DEPENDENCY" || e.kind === "TYPE_REF" || e.kind === "TYPE_REFERENCE";
      for (const sec of le.sections || []) {
        pathCount++;
        if (isDashed) dashedPaths++;
        vertices += 2 + (Array.isArray(sec.bendPoints) ? sec.bendPoints.length : 0);
        if (e.hasLabel) labelCount++;
      }
    }
    for (const ch of container.children || []) countEdges(ch);
  }
  if (lastLayout) countEdges(lastLayout);

  /* SVG census matching analysis.html + analysis.js:
   * 20 static <defs>/<marker>/<g#viewport> + 4*groups + 6*nodes + pathCount + labelCount */
  const projectedSvgElements = 20 + groups.length * 4 + nodes.length * 6 + pathCount + labelCount;
  const sum = times.reduce((a, b) => a + b, 0);

  return {
    nodes: nodes.length,
    groups: groups.length,
    edges: validEdges.length,
    elk_mean_ms: Number((sum / times.length).toFixed(2)),
    elk_min_ms: Number(Math.min(...times).toFixed(2)),
    elk_max_ms: Number(Math.max(...times).toFixed(2)),
    projected_svg_elements: projectedSvgElements,
    svg_paths: pathCount,
    svg_dashed_paths: dashedPaths,
    svg_edge_labels: labelCount,
    path_vertices: vertices,
    layout_width: Math.round(lastLayout?.width || 0),
    layout_height: Math.round(lastLayout?.height || 0)
  };
}

function buildScaledCallModel(baseCallModel, scaleFactor) {
  const baseNodes = baseCallModel.nodes;
  const baseEdges = baseCallModel.edges;
  if (baseNodes.length === 0) return { direction: "RIGHT", groups: [], nodes: [], edges: [] };

  const targetCount = Math.max(4, Math.round(baseNodes.length * scaleFactor));
  if (scaleFactor <= 1.0) {
    const subNodes = baseNodes.slice(0, targetCount);
    const keep = new Set(subNodes.map(n => n.id));
    const subEdges = baseEdges.filter(e => keep.has(e.source_id) && keep.has(e.target_id));
    return { direction: "RIGHT", groups: [], nodes: subNodes, edges: subEdges };
  }

  const clusters = Math.ceil(scaleFactor);
  const nodes = [];
  const edges = [];
  const clusterNodeLists = [];
  let edgeSeq = 1;

  for (let c = 0; c < clusters && nodes.length < targetCount; c++) {
    const map = new Map();
    const cList = [];
    for (const n of baseNodes) {
      if (nodes.length >= targetCount) break;
      const nid = c === 0 ? n.id : `${n.id}@c${c}`;
      map.set(n.id, nid);
      nodes.push({ id: nid });
      cList.push(nid);
    }
    clusterNodeLists.push(cList);
    for (const e of baseEdges) {
      if (map.has(e.source_id) && map.has(e.target_id)) {
        edges.push({
          id: `sc:${edgeSeq++}`,
          source_id: map.get(e.source_id),
          target_id: map.get(e.target_id),
          kind: e.kind,
          hasLabel: e.hasLabel
        });
      }
    }
  }

  /* Add deterministic cross-cluster bridge edges (~3% of cluster size) */
  for (let c = 0; c + 1 < clusterNodeLists.length; c++) {
    const a = clusterNodeLists[c];
    const b = clusterNodeLists[c + 1];
    const bridges = Math.min(40, a.length, b.length);
    for (let i = 0; i < bridges; i++) {
      const sIdx = (i * 13) % a.length;
      const tIdx = (i * 29 + 7) % b.length;
      edges.push({
        id: `bridge:${edgeSeq++}`,
        source_id: a[sIdx],
        target_id: b[tIdx],
        kind: "CALL",
        hasLabel: false
      });
    }
  }

  return { direction: "RIGHT", groups: [], nodes, edges };
}

async function main() {
  const args = process.argv.slice(2);
  if (args.length < 1) {
    console.error("usage: node bench_visualization.js <bench_out_dir> [--max-pdg-nodes=1100]");
    process.exit(1);
  }

  const benchOutDir = path.resolve(args[0]);
  let maxPdgNodes = 800;
  let maxPdgEdges = 3200;
  for (const a of args.slice(1)) {
    if (a.startsWith("--max-pdg-nodes=")) {
      maxPdgNodes = Math.max(50, Number(a.slice("--max-pdg-nodes=".length)) || 800);
    } else if (a.startsWith("--max-pdg-edges=")) {
      maxPdgEdges = Math.max(100, Number(a.slice("--max-pdg-edges=".length)) || 3200);
    }
  }

  const elkInfo = await loadElkConstructor(benchOutDir);
  if (!elkInfo.ELK) {
    console.log(`[skip] Visualization layout benchmark skipped (elkjs unavailable offline: ${elkInfo.error})`);
    process.exit(0);
  }
  const ELK = elkInfo.ELK;

  const frontendDirs = ["clang", "treesitter"]
    .map(name => ({ name, indexPath: path.join(benchOutDir, name, "project.analysis.json") }))
    .filter(x => fs.existsSync(x.indexPath));

  if (frontendDirs.length === 0) {
    console.log(`[skip] No project.analysis.json found under ${benchOutDir}`);
    process.exit(0);
  }

  console.log("\n================================================================================");
  console.log("IMUS Graph Visualization & ELK Layout Scalability Benchmark");
  console.log(`Node: ${process.version} | OS: ${os.type()} ${os.release()} (${os.arch()}) | ELK: ${elkInfo.bundlePath}`);
  console.log("================================================================================");

  /* Warm up V8 + ELK once */
  await new ELK().layout({
    id: "warmup",
    children: [{ id: "a", width: 100, height: 40 }, { id: "b", width: 100, height: 40 }],
    edges: [{ id: "e", sources: ["a"], targets: ["b"] }]
  });

  const report = {
    host: {
      node_version: process.version,
      platform: os.platform(),
      release: os.release(),
      arch: os.arch(),
      cpus: os.cpus().length,
      cpu_model: os.cpus()[0]?.model || "unknown",
      total_ram_bytes: os.totalmem()
    },
    frontends: []
  };

  for (const fe of frontendDirs) {
    const memBefore = process.memoryUsage();
    const tRead0 = performance.now();
    const rawText = fs.readFileSync(fe.indexPath, "utf8");
    const project = JSON.parse(rawText);
    indexProject(project);
    const parseIndexMs = Number((performance.now() - tRead0).toFixed(2));

    console.log(`\n--- Frontend Export: ${fe.name} (${(rawText.length / 1048576).toFixed(2)} MiB project.analysis.json, parse+index=${parseIndexMs} ms) ---`);

    const views = {};
    views.REPO_MODULES = await benchmarkModel(ELK, buildRepoModulesGraph(project), 2);
    views.REPO_INCLUDES = await benchmarkModel(ELK, buildRepoFileGraph(project, "INCLUDE"), 2);
    views.REPO_SEMANTIC = await benchmarkModel(ELK, buildRepoFileGraph(project, "SEMANTIC"), 2);
    const callModel = buildRepoCallGraph(project);
    views.REPO_CALLS = await benchmarkModel(ELK, callModel, 3);

    console.log("Repository Views:");
    console.log("  View             Nodes   Edges   SVG_Els   Vertices   ELK_Mean(ms)   Min(ms)   Max(ms)");
    for (const [vk, vm] of Object.entries(views)) {
      console.log(
        `  ${vk.padEnd(15)} ${String(vm.nodes).padStart(6)}  ${String(vm.edges).padStart(6)}  ` +
        `${String(vm.projected_svg_elements).padStart(8)}  ${String(vm.path_vertices).padStart(9)}  ` +
        `${vm.elk_mean_ms.toFixed(2).padStart(12)}  ${vm.elk_min_ms.toFixed(2).padStart(8)}  ${vm.elk_max_ms.toFixed(2).padStart(8)}`
      );
    }

    /* Dynamically benchmark representative real function PDGs from functions/fn_*.json */
    const fnDir = path.join(path.dirname(fe.indexPath), "functions");
    const pdgBenchmarks = [];
    if (fs.existsSync(fnDir)) {
      const candidates = [];
      for (const fname of fs.readdirSync(fnDir)) {
        if (!fname.endsWith(".json")) continue;
        const fpath = path.join(fnDir, fname);
        const st = fs.statSync(fpath);
        candidates.push({ fname, fpath, bytes: st.size });
      }
      candidates.sort((a, b) => b.bytes - a.bytes);

      /* Inspect bundles and pick up to 5 under (maxPdgNodes, maxPdgEdges) spanning medium -> large */
      const eligible = [];
      for (const c of candidates.slice(0, 60)) {
        const b = JSON.parse(fs.readFileSync(c.fpath, "utf8"));
        const pNodes = b.graphs?.PDG?.entities?.length || 0;
        const pEdges = b.graphs?.PDG?.edges?.length || 0;
        if (pNodes >= 15 && pNodes <= maxPdgNodes && pEdges <= maxPdgEdges) {
          eligible.push({ bundle: b, fname: c.fname, pNodes, pEdges });
        }
        if (eligible.length >= 15) break;
      }
      eligible.sort((a, b) => a.pNodes - b.pNodes);
      const sampled = [];
      if (eligible.length <= 5) {
        sampled.push(...eligible);
      } else {
        for (let k = 0; k < 5; k++) {
          const idx = Math.min(eligible.length - 1, Math.round((k * (eligible.length - 1)) / 4));
          sampled.push(eligible[idx]);
        }
      }

      if (sampled.length > 0) {
        console.log(`\nFunction-Level PDG Layout Benchmarks (<= ${maxPdgNodes} nodes, <= ${maxPdgEdges} edges):`);
        for (const item of sampled) {
          const model = buildPdgModel(item.bundle);
          if (!model) continue;
          const res = await benchmarkModel(ELK, model, 1);
          const fnName = item.bundle.function?.name || item.fname;
          console.log(
            `  ${fnName.padEnd(36)} ${String(res.nodes).padStart(5)}n / ${String(res.edges).padStart(5)}e -> ` +
            `ELK=${res.elk_mean_ms.toFixed(2).padStart(9)} ms | SVG_Els=${res.projected_svg_elements}`
          );
          pdgBenchmarks.push({ function: fnName, file: item.fname, ...res });
        }
      }
    }

    /* Dynamic Progressive Scalability Ladder (0.25x, 0.5x, 1.0x, 1.5x, 2.0x of this project's call graph) */
    const scalability = [];
    if (callModel.nodes.length >= 12 && callModel.edges.length > 0) {
      console.log("\nProgressive Call-Graph Scalability Ladder (0.25x -> 2.0x):");
      for (const factor of [0.25, 0.5, 1.0, 1.5, 2.0]) {
        const sm = buildScaledCallModel(callModel, factor);
        if (sm.nodes.length > 2200) continue;
        const res = await benchmarkModel(ELK, sm, 1);
        console.log(
          `  ${(`${factor.toFixed(2)}x`).padEnd(7)} ${String(res.nodes).padStart(5)}n / ${String(res.edges).padStart(5)}e -> ` +
          `ELK=${res.elk_mean_ms.toFixed(2).padStart(9)} ms | SVG_Els=${String(res.projected_svg_elements).padStart(6)} | Vertices=${res.path_vertices}`
        );
        scalability.push({ scale_factor: factor, ...res });
      }
    }

    const memAfter = process.memoryUsage();
    report.frontends.push({
      frontend: fe.name,
      project_index_bytes: rawText.length,
      json_parse_and_index_ms: parseIndexMs,
      memory_mb: {
        rss_before: Number((memBefore.rss / 1048576).toFixed(2)),
        rss_after: Number((memAfter.rss / 1048576).toFixed(2)),
        heap_used_before: Number((memBefore.heapUsed / 1048576).toFixed(2)),
        heap_used_after: Number((memAfter.heapUsed / 1048576).toFixed(2))
      },
      repository_views: views,
      function_pdgs: pdgBenchmarks,
      scalability_ladder: scalability
    });
  }

  const outJsonPath = path.join(benchOutDir, "visualization_benchmark.json");
  fs.writeFileSync(outJsonPath, JSON.stringify(report, null, 2) + "\n");
  console.log(`\nSaved visualization & scalability benchmark JSON -> ${outJsonPath}`);
}

main().catch(err => {
  console.error("bench_visualization error:", err);
  process.exit(1);
});
