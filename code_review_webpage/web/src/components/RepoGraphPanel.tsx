import type { AnalysisResponse } from "@/types/imus";

export function RepoGraphPanel({ result }: { result: AnalysisResponse }) {
  return (
    <div className="panel">
      <h2>
        Visualization &amp; Structural Evidence (
        <span className="mono">{result.requestedLayer}</span>)
      </h2>
      <p className="muted mono">
        {result.repository.owner}/{result.repository.name}@
        {result.repository.commitSha} · Mode: {result.repository.executionMode} ·
        Epistemic Status: {result.epistemicStatus}
      </p>

      <p className="mono">
        Time: {result.resources.analysisTimeMs} ms · Files parsed:{" "}
        {result.resources.filesParsed} · Skipped: {result.resources.filesSkipped}
      </p>

      {result.boundaries.notes.length > 0 && (
        <div className="notice">
          <strong>Capability Boundaries ({result.boundaries.unresolvedCount} unresolved):</strong>
          <ul style={{ margin: "0.4rem 0 0", paddingLeft: "1.1rem" }}>
            {result.boundaries.notes.map((note, idx) => (
              <li key={idx}>{note}</li>
            ))}
          </ul>
        </div>
      )}

      {/* Starter structural view: ready to swap/extend with interactive SVG/Canvas graph */}
      <h3>Nodes ({result.graph.nodes.length})</h3>
      <ul>
        {result.graph.nodes.map((node) => (
          <li key={node.id} className="mono">
            [{node.kind}] {node.label} — <span>{node.status}</span>
          </li>
        ))}
      </ul>

      <h3>Relationships ({result.graph.edges.length})</h3>
      <ul>
        {result.graph.edges.map((edge, idx) => (
          <li key={idx} className="mono">
            {edge.source} --({edge.relation})--&gt; {edge.target} [{edge.certainty}]
          </li>
        ))}
      </ul>
    </div>
  );
}
