import type { AnalysisLayer, AnalysisResponse } from "@/types/imus";

const API_BASE =
  process.env.NEXT_PUBLIC_IMUS_API_URL ?? "http://127.0.0.1:8080";

export async function requestLayeredAnalysis(params: {
  repoUrl: string;
  layer: AnalysisLayer;
  subpath?: string;
}): Promise<AnalysisResponse> {
  const res = await fetch(`${API_BASE}/api/v1/analyze`, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(params),
  });

  if (!res.ok) {
    const detail = await res.text();
    throw new Error(`Analysis request failed (${res.status}): ${detail}`);
  }

  return (await res.json()) as AnalysisResponse;
}
