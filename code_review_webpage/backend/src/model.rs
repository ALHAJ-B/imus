use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
pub enum AnalysisLayer {
    #[serde(rename = "L0_STRUCTURE")]
    L0Structure,
    #[serde(rename = "L1_MODULE_DEPENDENCIES")]
    L1ModuleDependencies,
    #[serde(rename = "L2_SYMBOL_RELATIONSHIPS")]
    L2SymbolRelationships,
    #[serde(rename = "L3_FLOW_AND_CONSTRAINTS")]
    L3FlowAndConstraints,
}

/// Imus Principle 4: UNKNOWN is distinct from NONE; PARTIAL is never reported as complete.
#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "SCREAMING_SNAKE_CASE")]
pub enum EpistemicStatus {
    Established,
    Partial,
    Unknown,
    None,
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AnalyzeRequest {
    pub repo_url: String,
    pub layer: AnalysisLayer,
    pub subpath: Option<String>,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct RepositoryMeta {
    pub owner: String,
    pub name: String,
    pub commit_sha: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub subpath: Option<String>,
    pub execution_mode: &'static str,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ResourceMetrics {
    pub analysis_time_ms: u64,
    pub peak_memory_bytes: u64,
    pub files_parsed: usize,
    pub files_skipped: usize,
    pub cached_layers_reused: Vec<AnalysisLayer>,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct CapabilityBoundaries {
    pub budget_exhausted: bool,
    pub unresolved_count: usize,
    pub unsupported_constructs: Vec<String>,
    pub notes: Vec<String>,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GraphNode {
    pub id: String,
    pub kind: &'static str,
    pub label: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub path: Option<String>,
    pub status: EpistemicStatus,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct EvidenceSpan {
    pub file: String,
    pub line_start: usize,
    pub line_end: usize,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GraphEdge {
    pub source: String,
    pub target: String,
    pub relation: String,
    pub certainty: EpistemicStatus,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub evidence: Option<EvidenceSpan>,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GraphPayload {
    pub nodes: Vec<GraphNode>,
    pub edges: Vec<GraphEdge>,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct AnalysisResponse {
    pub repository: RepositoryMeta,
    pub requested_layer: AnalysisLayer,
    pub epistemic_status: EpistemicStatus,
    pub resources: ResourceMetrics,
    pub boundaries: CapabilityBoundaries,
    pub graph: GraphPayload,
}
