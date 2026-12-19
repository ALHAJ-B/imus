import fs from "node:fs/promises";
import path from "node:path";
import Link from "next/link";
import type { BenchmarkRun } from "@/types/imus";

interface BenchmarkSuite {
  runs: BenchmarkRun[];
}
const principles = [
  {
    number: "01",
    title: "Static by design",
    description:
      "Understand public repositories without running their code, build scripts, or package hooks.",
  },
  {
    number: "02",
    title: "Explore in layers",
    description:
      "Move from repository structure to module dependencies, symbols, and flow only when you need to.",
  },
  {
    number: "03",
    title: "Honest about uncertainty",
    description:
      "See what is established, partial, or still unknown—never a confident guess dressed up as fact.",
  },
];

export default async function HomePage() {
  const filePath = path.resolve(process.cwd(), "..", "benchmarks", "sample-run.json");
  const suite = JSON.parse(await fs.readFile(filePath, "utf-8")) as BenchmarkSuite;

  return (
    <div className="home-page">
      <section className="hero">
        <div className="eyebrow"><span className="status-dot" /> STATIC SOFTWARE INTELLIGENCE</div>
        <h1>See how software<br /><span className="text-accent">fits together.</span></h1>
        <p className="hero-copy">
          Imus maps the structure beneath a codebase—safely, progressively, and
          with a clear line between what we know and what we don&apos;t.
        </p>
        <div className="hero-actions">
          <Link className="button button-primary" href="/inspect">Inspect a repository <span aria-hidden="true">↗</span></Link>
          <Link className="button button-secondary" href="/benchmarks">Explore benchmarks</Link>
        </div>
        <div className="hero-footnote"><span className="lock-icon" aria-hidden="true">◈</span> Read-only analysis. Your code is never executed.</div>
      </section>

      <section className="visual-preview" aria-label="Repository visualization preview">
        <div className="preview-topline">
          <div className="window-dots" aria-hidden="true"><i /><i /><i /></div>
          <span>REPOSITORY MAP</span>
          <span className="preview-placeholder-label">VISUALIZATION PREVIEW</span>
        </div>
        <div className="preview-canvas">
          <span>Repository visualizations are coming soon</span>
        </div>
      </section>

      <section className="section-block">
        <div className="section-heading">
          <div>
            <div className="eyebrow">A CLEARER WAY TO EXPLORE</div>
            <h2>Understand the whole, one layer at a time.</h2>
          </div>
          <p>From a quick structural overview to deeper relationships, at your pace.</p>
        </div>
        <div className="principle-grid">
          {principles.map((item) => (
            <article className="principle-card" key={item.number}>
              <span className="card-number">{item.number}</span>
              <h3>{item.title}</h3>
              <p>{item.description}</p>
            </article>
          ))}
        </div>
      </section>

      <section className="benchmark-callout">
        <div className="benchmark-callout-copy">
          <div className="eyebrow">MEASURED, NOT ASSUMED</div>
          <h2>Benchmarks with the full picture.</h2>
          <p>
            Explore real evaluation runs, resource usage, and the boundaries
            behind every result. Unknowns stay visible.
          </p>
          <Link className="text-link" href="/benchmarks">View benchmark results <span aria-hidden="true">→</span></Link>
        </div>
        <div className="benchmark-stat">
          <span className="stat-value">0</span>
          <span className="stat-label">scripts executed</span>
          <span className="stat-rule" />
          <span className="stat-caption">Every repository is inspected as static source.</span>
        </div>
      </section>

      <section className="home-benchmarks">
        <div className="section-heading">
          <div>
            <div className="eyebrow">PUBLISHED EVALUATIONS</div>
            <h2>Recent benchmark runs.</h2>
          </div>
          <Link className="text-link" href="/benchmarks">All benchmarks <span aria-hidden="true">→</span></Link>
        </div>
        <div className="home-benchmark-list">
          {suite.runs.map((run) => (
            <article className="home-benchmark-row" key={run.id}>
              <div>
                <strong className="mono">{run.repo}</strong>
                <span>{run.archetype}</span>
              </div>
              <span className="home-benchmark-result">{run.resources.analysisTimeMs} ms <i>·</i> {run.resources.filesParsed} files parsed</span>
              <Link href={`/benchmarks/${encodeURIComponent(run.id)}`}>Detailed results <span aria-hidden="true">→</span></Link>
            </article>
          ))}
        </div>
      </section>
    </div>
  );
}
