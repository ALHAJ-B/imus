import fs from "node:fs/promises";
import path from "node:path";
import Link from "next/link";
import { notFound } from "next/navigation";
import { BenchmarkPresentation } from "@/components/BenchmarkPresentation";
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

export async function generateStaticParams() {
  const suite = await loadSuite();
  return suite.runs.map((run) => ({ id: run.id }));
}

export const dynamicParams = false;

export default async function BenchmarkDetailPage({
  params,
}: {
  params: Promise<{ id: string }>;
}) {
  const { id } = await params;
  const suite = await loadSuite();
  const run = suite.runs.find((item) => item.id === id);
  if (!run) notFound();

  return (
    <section>
      <Link className="detail-back" href="/benchmarks">← All benchmarks</Link>
      <div className="detail-heading">
        <div>
          <div className="eyebrow">BENCHMARK RUN · {run.id}</div>
          <h1>{run.repo}</h1>
          <p className="muted">{run.archetype} · Layer <span className="mono">{run.layer}</span></p>
        </div>
        <span className="layer-tag">SUITE {suite.suiteVersion}</span>
      </div>

      <BenchmarkPresentation
        run={run}
        suiteVersion={suite.suiteVersion}
        evaluatedAt={suite.evaluatedAt}
      />
    </section>
  );
}
