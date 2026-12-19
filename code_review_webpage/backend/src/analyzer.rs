use crate::ingestion::{IngestionLimits, VerifiedGitHubTarget};
use crate::model::{
    AnalysisLayer, AnalysisResponse, CapabilityBoundaries, EpistemicStatus, GraphNode,
    GraphPayload, RepositoryMeta, ResourceMetrics,
};

/// Starter static-analysis entry point.
///
/// NOTE: Never invoke `std::process::Command` on repository contents or configs.
/// Plug Imus's static parsers / IR builders here per requested `AnalysisLayer`.
pub fn run_on_demand_analysis(
    target: &VerifiedGitHubTarget,
    layer: AnalysisLayer,
    subpath: Option<String>,
    _limits: &IngestionLimits,
) -> AnalysisResponse {
    AnalysisResponse {
        repository: RepositoryMeta {
            owner: target.owner.clone(),
            name: target.repo.clone(),
            commit_sha: "UNFETCHED_STARTER".to_string(),
            subpath,
            execution_mode: "STATIC_READ_ONLY",
        },
        requested_layer: layer,
        epistemic_status: EpistemicStatus::Partial,
        resources: ResourceMetrics {
            analysis_time_ms: 0,
            peak_memory_bytes: 0,
            files_parsed: 0,
            files_skipped: 0,
            cached_layers_reused: Vec::new(),
        },
        boundaries: CapabilityBoundaries {
            budget_exhausted: false,
            unresolved_count: 1,
            unsupported_constructs: Vec::new(),
            notes: vec![
                "Starter stub: wire static GitHub tarball fetcher and Imus layer analyzer here."
                    .to_string(),
            ],
        },
        graph: GraphPayload {
            nodes: vec![GraphNode {
                id: format!("{}/{}", target.owner, target.repo),
                kind: "directory",
                label: format!("{}/{}", target.owner, target.repo),
                path: Some("/".to_string()),
                status: EpistemicStatus::Partial,
            }],
            edges: Vec::new(),
        },
    }
}
