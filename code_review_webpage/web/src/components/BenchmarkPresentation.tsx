"use client";

import { useState } from "react";
import type { BenchmarkRun } from "@/types/imus";

type ViewMode = "details" | "graph";

function RelationshipGraph({ run }: { run: BenchmarkRun }) {
  const categories = [
    { key: "established", label: "Established", count: run.relationships.established },
    { key: "partial", label: "Partial", count: run.relationships.partial },
    { key: "unknown", label: "Unknown", count: run.relationships.unknown },
  ];

  return (
    <div className="benchmark-graph-panel">
      <div className="benchmark-graph-heading">
        <div>
          <div className="eyebrow">RELATIONSHIP BREAKDOWN</div>
          <h2>Benchmark graph</h2>
        </div>
        <span className="layer-tag">AGGREGATE VIEW</span>
      </div>
      <div className="benchmark-graph-canvas">
        <svg viewBox="0 0 900 520" role="img" aria-label={`Relationship breakdown for ${run.repo}`}>
          <line className="benchmark-graph-edge" x1="450" y1="248" x2="205" y2="135" />
          <line className="benchmark-graph-edge" x1="450" y1="248" x2="695" y2="135" />
          <line className="benchmark-graph-edge" x1="450" y1="290" x2="450" y2="402" />
          <g className="benchmark-graph-repo">
            <rect x="340" y="215" width="220" height="90" rx="12" />
            <text className="benchmark-graph-kicker" x="450" y="249" textAnchor="middle">BENCHMARK REPOSITORY</text>
            <text className="benchmark-graph-title" x="450" y="278" textAnchor="middle">{run.repo}</text>
          </g>
          {categories.map((category, index) => {
            const x = index === 0 ? 105 : index === 1 ? 595 : 340;
            const y = index === 2 ? 385 : 95;
            const categoryClass = `benchmark-graph-category ${category.key}`;
            return (
              <g className={categoryClass} key={category.key}>
                <rect x={x} y={y} width="210" height="82" rx="10" />
                <text className="benchmark-graph-kicker" x={x + 18} y={y + 27}>{category.label.toUpperCase()}</text>
                <text className="benchmark-graph-count" x={x + 18} y={y + 62}>{category.count}</text>
                <text className="benchmark-graph-unit" x={x + 62} y={y + 61}>relationships</text>
              </g>
            );
          })}
        </svg>
      </div>
      <p className="benchmark-graph-note">
        Aggregate relationship counts from this run—not source-level repository edges.
      </p>
    </div>
  );
}

function DetailedResults({
  run,
  suiteVersion,
  evaluatedAt,
}: {
  run: BenchmarkRun;
  suiteVersion: string;
  evaluatedAt: string;
}) {
  return (
    <>
      <div className="detail-stats">
        <div className="detail-stat"><strong>{run.resources.analysisTimeMs} ms</strong><span>ANALYSIS TIME</span></div>
        <div className="detail-stat"><strong>{run.resources.peakMemoryMb} MB</strong><span>PEAK MEMORY</span></div>
        <div className="detail-stat"><strong>{run.resources.filesParsed}</strong><span>FILES PARSED</span></div>
        <div className="detail-stat"><strong>{run.resources.filesSkipped}</strong><span>FILES SKIPPED</span></div>
      </div>

      <div className="panel">
        <div className="eyebrow">RELATIONSHIP BREAKDOWN</div>
        <div className="detail-stats relationship-stats">
          <div className="detail-stat"><strong>{run.relationships.established}</strong><span>ESTABLISHED</span></div>
          <div className="detail-stat"><strong>{run.relationships.partial}</strong><span>PARTIAL</span></div>
          <div className="detail-stat"><strong>{run.relationships.unknown}</strong><span>UNKNOWN</span></div>
          <div className="detail-stat"><strong>{new Date(evaluatedAt).toLocaleDateString("en", { year: "numeric", month: "short", day: "numeric", timeZone: "UTC" })}</strong><span>EVALUATED · {suiteVersion}</span></div>
        </div>
        <h2 className="detail-section-title">Known boundaries</h2>
        <ul className="boundary-list">
          {run.knownBoundaries.map((boundary) => <li key={boundary}>{boundary}</li>)}
        </ul>
        <p className="muted benchmark-commit">Commit <code>{run.commitSha}</code></p>
      </div>
    </>
  );
}

export function BenchmarkPresentation({
  run,
  suiteVersion,
  evaluatedAt,
}: {
  run: BenchmarkRun;
  suiteVersion: string;
  evaluatedAt: string;
}) {
  const [view, setView] = useState<ViewMode>("details");

  return (
    <>
      <div className="benchmark-view-switch" role="group" aria-label="Benchmark result view">
        <button
          type="button"
          className={view === "details" ? "selected" : ""}
          aria-pressed={view === "details"}
          onClick={() => setView("details")}
        >
          Detailed results
        </button>
        <button
          type="button"
          className={view === "graph" ? "selected" : ""}
          aria-pressed={view === "graph"}
          onClick={() => setView("graph")}
        >
          Graph view
        </button>
      </div>
      {view === "graph" ? (
        <RelationshipGraph run={run} />
      ) : (
        <DetailedResults run={run} suiteVersion={suiteVersion} evaluatedAt={evaluatedAt} />
      )}
    </>
  );
}
