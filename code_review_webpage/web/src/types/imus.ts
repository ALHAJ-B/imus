export type AnalysisLayer =
  | "L0_STRUCTURE"
  | "L1_MODULE_DEPENDENCIES"
  | "L2_SYMBOL_RELATIONSHIPS"
  | "L3_FLOW_AND_CONSTRAINTS";

/**
 * Epistemic status following Imus Principle 4:
 * UNKNOWN is never conflated with NONE.
 */
export type EpistemicStatus = "ESTABLISHED" | "PARTIAL" | "UNKNOWN" | "NONE";

export interface EvidenceSpan {
  file: string;
  lineStart: number;
  lineEnd: number;
}

export interface GraphNode {
  id: string;
  kind: string;
  label: string;
  path?: string;
  status: Exclude<EpistemicStatus, "NONE">;
}

export interface GraphEdge {
  source: string;
  target: string;
  relation: string;
  certainty: Exclude<EpistemicStatus, "NONE">;
  evidence?: EvidenceSpan;
}

export interface GraphPayload {
  nodes: GraphNode[];
  edges: GraphEdge[];
}

export interface AnalysisResponse {
  repository: {
    owner: string;
    name: string;
    commitSha: string;
    subpath?: string;
    executionMode: "STATIC_READ_ONLY";
  };
  requestedLayer: AnalysisLayer;
  epistemicStatus: EpistemicStatus;
  resources: {
    analysisTimeMs: number;
    peakMemoryBytes: number;
    filesParsed: number;
    filesSkipped: number;
    cachedLayersReused?: AnalysisLayer[];
  };
  boundaries: {
    budgetExhausted: boolean;
    unresolvedCount: number;
    unsupportedConstructs?: string[];
    notes: string[];
  };
  graph: GraphPayload;
}

export interface BenchmarkRun {
  id: string;
  repo: string;
  commitSha: string;
  archetype: string;
  layer: AnalysisLayer;
  resources: {
    analysisTimeMs: number;
    peakMemoryMb: number;
    filesParsed: number;
    filesSkipped: number;
  };
  relationships: {
    established: number;
    partial: number;
    unknown: number;
  };
  knownBoundaries: string[];
}
