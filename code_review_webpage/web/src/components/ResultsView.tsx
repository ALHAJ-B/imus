"use client";

import Link from "next/link";
import { useCallback, useEffect, useState } from "react";
import { AnalysisGraph, type GraphMode } from "@/components/AnalysisGraph";
import { requestLayeredAnalysis } from "@/lib/api";
import type { AnalysisLayer, AnalysisResponse, GraphNode } from "@/types/imus";

const LAYER_LABELS: Record<AnalysisLayer, string> = {
  L0_STRUCTURE: "Repository structure",
  L1_MODULE_DEPENDENCIES: "Module dependencies",
  L2_SYMBOL_RELATIONSHIPS: "Symbol relationships",
  L3_FLOW_AND_CONSTRAINTS: "Flow & constraints",
};

const GRAPH_OPTIONS: { value: GraphMode; label: string }[] = [
  { value: "overview", label: "Project overview" },
  { value: "cfg", label: "CFG — Control flow" },
  { value: "dfg", label: "DFG — Data flow" },
  { value: "pdg", label: "PDG — Program dependence" },
];

function MetricsDialog({
  result,
  onClose,
}: {
  result: AnalysisResponse;
  onClose: () => void;
}) {
  return (
    <div className="metrics-modal-backdrop" onMouseDown={(event) => {
      if (event.target === event.currentTarget) onClose();
    }}>
      <section className="metrics-modal" role="dialog" aria-modal="true" aria-labelledby="metrics-title">
        <div className="metrics-modal-header">
          <div>
            <div className="eyebrow">ANALYSIS BREAKDOWN</div>
            <h2 id="metrics-title">Detailed metrics</h2>
          </div>
          <button className="modal-close" type="button" onClick={onClose} aria-label="Close detailed metrics">×</button>
        </div>
        <div className="metric-row"><span>Analysis time</span><strong>{result.resources.analysisTimeMs} ms</strong></div>
        <div className="metric-row"><span>Peak memory</span><strong>{(result.resources.peakMemoryBytes / 1024 / 1024).toFixed(1)} MB</strong></div>
        <div className="metric-row"><span>Files parsed</span><strong>{result.resources.filesParsed}</strong></div>
        <div className="metric-row"><span>Files skipped</span><strong>{result.resources.filesSkipped}</strong></div>
        <div className="metric-row"><span>Graph nodes</span><strong>{result.graph.nodes.length}</strong></div>
        <div className="metric-row"><span>Relationships</span><strong>{result.graph.edges.length}</strong></div>
        <div className="metric-row"><span>Unresolved items</span><strong>{result.boundaries.unresolvedCount}</strong></div>
        {result.resources.cachedLayersReused?.length ? (
          <div className="metric-row"><span>Cached layers reused</span><strong>{result.resources.cachedLayersReused.join(", ")}</strong></div>
        ) : null}
        {result.boundaries.notes.length > 0 && (
          <>
            <h3 className="eyebrow" style={{ margin: "20px 0 5px" }}>KNOWN BOUNDARIES</h3>
            <ul className="boundary-list">
              {result.boundaries.notes.map((note, index) => <li key={index}>{note}</li>)}
            </ul>
          </>
        )}
      </section>
    </div>
  );
}

function SelectedNodeDetails({ node }: { node: GraphNode }) {
  return (
    <section className="selected-node-details">
      <div className="selected-node-heading">
        <div>
          <span className="eyebrow">SELECTED GRAPH ITEM</span>
          <h3>{node.label}</h3>
        </div>
        <span className="layer-tag">{node.kind}</span>
      </div>
      {node.path && <div className="selected-node-path mono">{node.path}</div>}
      <div className="metric-row"><span>Status</span><strong>{node.status}</strong></div>
    </section>
  );
}

export function ResultsView({ repoUrl, layer }: { repoUrl: string; layer: AnalysisLayer }) {
  const [result, setResult] = useState<AnalysisResponse | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [detailsOpen, setDetailsOpen] = useState(false);
  const [graphMode, setGraphMode] = useState<GraphMode>("overview");
  const [selectedNode, setSelectedNode] = useState<GraphNode | null>(null);

  const handleNodeSelect = useCallback((node: GraphNode | null) => {
    setSelectedNode(node);
  }, []);

  useEffect(() => {
    let active = true;
    requestLayeredAnalysis({ repoUrl, layer })
      .then((response) => {
        if (active) setResult(response);
      })
      .catch((reason: unknown) => {
        if (active) setError(reason instanceof Error ? reason.message : "Analysis request failed.");
      });
    return () => {
      active = false;
    };
  }, [repoUrl, layer]);

  function changeGraphMode(mode: GraphMode) {
    setGraphMode(mode);
    setSelectedNode(null);
  }

  return (
    <section>
      <Link className="detail-back" href="/inspect">← Edit repository or layer</Link>
      <div className="results-toolbar">
        <div>
          <h1>{result ? `${result.repository.owner}/${result.repository.name}` : "Repository analysis"}</h1>
          <p>{LAYER_LABELS[layer]} · Static read-only snapshot</p>
        </div>
        {result && <span className="layer-tag">{result.requestedLayer}</span>}
      </div>

      {error && <div className="notice error-panel" role="alert">{error}</div>}
      {!result && !error && <div className="panel loading-state">Analyzing repository snapshot…</div>}
      {result && (
        <>
          <div className="results-layout">
            <section className="graph-card">
              <div className="graph-card-header">
                <div className="graph-title-block">
                  <strong>{GRAPH_OPTIONS.find((option) => option.value === graphMode)?.label}</strong>
                  <span>{result.repository.commitSha.slice(0, 8)} · {result.epistemicStatus}</span>
                </div>
                <label className="graph-menu">
                  <span>Graph view</span>
                  <select
                    value={graphMode}
                    onChange={(event) => changeGraphMode(event.target.value as GraphMode)}
                    aria-label="Select graph type"
                  >
                    {GRAPH_OPTIONS.map((option) => (
                      <option key={option.value} value={option.value}>{option.label}</option>
                    ))}
                  </select>
                </label>
              </div>
              <AnalysisGraph graph={result.graph} mode={graphMode} onSelectNode={handleNodeSelect} />
            </section>
            <aside className="metrics-card">
              <div className="metrics-card-header"><strong>Project overview</strong><span className="eyebrow">SUMMARY</span></div>
              <div className="metrics-status">{result.epistemicStatus} confidence status</div>
              <div className="metric-row"><span>Analysis time</span><strong>{result.resources.analysisTimeMs} ms</strong></div>
              <div className="metric-row"><span>Files parsed</span><strong>{result.resources.filesParsed}</strong></div>
              <div className="metric-row"><span>Files skipped</span><strong>{result.resources.filesSkipped}</strong></div>
              <div className="metric-row"><span>Project nodes</span><strong>{result.graph.nodes.length}</strong></div>
              <div className="metric-row"><span>Relationships</span><strong>{result.graph.edges.length}</strong></div>
              {selectedNode && <SelectedNodeDetails node={selectedNode} />}
              <button className="detail-metrics-button" type="button" onClick={() => setDetailsOpen(true)}>
                View detailed metrics <span aria-hidden="true">→</span>
              </button>
            </aside>
          </div>
          {detailsOpen && <MetricsDialog result={result} onClose={() => setDetailsOpen(false)} />}
        </>
      )}
    </section>
  );
}
