import fs from "node:fs/promises";
import path from "node:path";
import Link from "next/link";
import type { BenchmarkRun } from "@/types/imus";

interface BenchmarkSuite {
  suiteVersion: string;
  evaluatedAt: string;
  runs: BenchmarkRun[];
}

async function loadSuite(): Promise<BenchmarkSuite> {
  const filePath = path.resolve(process.cwd(), "..", "benchmarks", "sample-run.json");
  return JSON.parse(await fs.readFile(filePath, "utf-8")) as BenchmarkSuite;
}

export default async function BenchmarksPage() {
  const suite = await loadSuite();

  return (
    <section>
      <header className="page-heading">
        <div className="eyebrow">TRANSPARENT EVALUATION</div>
        <h1>Benchmarks</h1>
        <p>Real repository runs with resource usage, relationship coverage, and known boundaries. Results keep partial and unknown findings visible.</p>
      </header>

      <div className="benchmark-suite-line">
        <span>SUITE <strong className="mono">{suite.suiteVersion}</strong></span>
        <span>LAST EVALUATED <strong className="mono">{new Date(suite.evaluatedAt).toLocaleDateString("en", { year: "numeric", month: "short", day: "numeric", timeZone: "UTC" })}</strong></span>
      </div>

      <div className="notice">
        <strong>Capability boundaries are part of the result.</strong> Unresolved
        relationships remain marked PARTIAL or UNKNOWN—they are never collapsed
        into NONE to inflate accuracy.
      </div>

      <div className="benchmark-grid">
        {suite.runs.map((run) => (
          <article className="benchmark-card" key={run.id}>
            <div className="benchmark-card-top">
              <div>
                <h2 className="mono">{run.repo}</h2>
                <p className="archetype">{run.archetype}</p>
              </div>
              <span className="layer-tag">{run.layer}</span>
            </div>
            <div className="benchmark-metrics">
              <div><strong>{run.resources.analysisTimeMs} ms</strong><span>ANALYSIS</span></div>
              <div><strong>{run.resources.peakMemoryMb} MB</strong><span>PEAK MEMORY</span></div>
              <div><strong>{run.resources.filesParsed}</strong><span>FILES PARSED</span></div>
            </div>
            <div className="benchmark-card-footer">
              <span>EST. {run.relationships.established} · PART. {run.relationships.partial} · UNK. {run.relationships.unknown}</span>
              <Link href={`/benchmarks/${encodeURIComponent(run.id)}`}>Detailed results <span aria-hidden="true">→</span></Link>
            </div>
          </article>
        ))}
      </div>
    </section>
  );
}
