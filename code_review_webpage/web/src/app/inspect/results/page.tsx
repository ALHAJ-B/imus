import Link from "next/link";
import { ResultsView } from "@/components/ResultsView";
import { parseGitHubRepoUrl } from "@/lib/repo-url";
import type { AnalysisLayer } from "@/types/imus";

const LAYERS: AnalysisLayer[] = [
  "L0_STRUCTURE",
  "L1_MODULE_DEPENDENCIES",
  "L2_SYMBOL_RELATIONSHIPS",
  "L3_FLOW_AND_CONSTRAINTS",
];

export default async function InspectionResultsPage({
  searchParams,
}: {
  searchParams: Promise<{ repoUrl?: string | string[]; layer?: string | string[] }>;
}) {
  const params = await searchParams;
  const repoUrl = typeof params.repoUrl === "string" ? params.repoUrl : "";
  const layer = typeof params.layer === "string" ? params.layer : "";

  if (!parseGitHubRepoUrl(repoUrl) || !LAYERS.includes(layer as AnalysisLayer)) {
    return (
      <section>
        <div className="page-heading">
          <div className="eyebrow">INSPECTION RESULTS</div>
          <h1>Analysis details are missing</h1>
          <p>Start a new inspection by entering a repository URL and selecting an analysis layer.</p>
        </div>
        <Link className="button button-primary" href="/inspect">Back to repository inspector</Link>
      </section>
    );
  }

  return <ResultsView repoUrl={repoUrl} layer={layer as AnalysisLayer} />;
}
