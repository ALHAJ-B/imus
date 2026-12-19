"use client";

import { useState } from "react";
import { useRouter } from "next/navigation";
import { parseGitHubRepoUrl } from "@/lib/repo-url";
import type { AnalysisLayer } from "@/types/imus";

const LAYERS: { value: AnalysisLayer; label: string; description: string }[] = [
  { value: "L0_STRUCTURE", label: "L0 — Repository structure", description: "Folders, files, and project shape" },
  { value: "L1_MODULE_DEPENDENCIES", label: "L1 — Module dependencies", description: "How modules connect" },
  { value: "L2_SYMBOL_RELATIONSHIPS", label: "L2 — Symbol relationships", description: "Cross-module symbols and references" },
  { value: "L3_FLOW_AND_CONSTRAINTS", label: "L3 — Flow & constraints", description: "Control flow, data flow, and limits" },
];

export default function InspectRepoPage() {
  const router = useRouter();
  const [repoUrl, setRepoUrl] = useState("");
  const [layer, setLayer] = useState<AnalysisLayer>("L0_STRUCTURE");
  const [error, setError] = useState<string | null>(null);

  function handleSubmit(e: React.FormEvent<HTMLFormElement>) {
    e.preventDefault();
    setError(null);
    if (!parseGitHubRepoUrl(repoUrl)) {
      setError("Enter a valid public https://github.com/<owner>/<repo> URL.");
      return;
    }

    const params = new URLSearchParams({ repoUrl: repoUrl.trim(), layer });
    router.push(`/inspect/results?${params.toString()}`);
  }

  return (
    <section>
      <header className="page-heading">
        <div className="eyebrow">ON-DEMAND REPOSITORY EXPLORATION</div>
        <h1>Inspect a repository</h1>
        <p>Choose a public GitHub repository and the depth of analysis. Imus reads source snapshots only—it never executes repository code.</p>
      </header>

      <div className="notice">
        <strong>Static-only guarantee:</strong> Build scripts, package hooks,
        macros, and executables are never run.
      </div>

      <form onSubmit={handleSubmit} className="form-panel">
        <div className="field-stack">
          <label>
            GitHub repository URL
            <input
              type="url"
              required
              placeholder="https://github.com/owner/repository"
              value={repoUrl}
              onChange={(e) => setRepoUrl(e.target.value)}
            />
            <span className="field-hint">Public repositories only</span>
          </label>

          <label>
            On-demand analysis layer
            <select value={layer} onChange={(e) => setLayer(e.target.value as AnalysisLayer)}>
              {LAYERS.map((item) => (
                <option key={item.value} value={item.value}>
                  {item.label} — {item.description}
                </option>
              ))}
            </select>
          </label>

          <button className="button button-primary inspect-submit" type="submit">
            Analyze repository <span aria-hidden="true">→</span>
          </button>
        </div>
      </form>

      {error && <div className="notice error-panel" role="alert">{error}</div>}
    </section>
  );
}
