mod analyzer;
mod ingestion;
mod model;

use axum::{
    extract::Json,
    http::StatusCode,
    routing::{get, post},
    Router,
};
use tower_http::cors::CorsLayer;

use crate::analyzer::run_on_demand_analysis;
use crate::ingestion::{validate_github_url, IngestionLimits};
use crate::model::{AnalyzeRequest, AnalysisResponse};

async fn healthz() -> &'static str {
    "ok"
}

async fn analyze_handler(
    Json(req): Json<AnalyzeRequest>,
) -> Result<Json<AnalysisResponse>, (StatusCode, String)> {
    let target = validate_github_url(&req.repo_url)
        .map_err(|msg| (StatusCode::BAD_REQUEST, msg.to_string()))?;

    let limits = IngestionLimits::default();
    let response = run_on_demand_analysis(&target, req.layer, req.subpath, &limits);
    Ok(Json(response))
}

#[tokio::main]
async fn main() {
    let app = Router::new()
        .route("/healthz", get(healthz))
        .route("/api/v1/analyze", post(analyze_handler))
        .layer(CorsLayer::permissive());

    let addr = "127.0.0.1:8080";
    println!("Imus static analysis starter API listening on http://{addr}");
    let listener = tokio::net::TcpListener::bind(addr)
        .await
        .expect("failed to bind address");
    axum::serve(listener, app).await.expect("server error");
}
