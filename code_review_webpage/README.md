# Imus Web

Minimal web platform for **Imus**:
1. **Benchmarks & Evaluation** — Publish real-world repository evaluations, resource metrics, and honest capability boundaries (including incomplete extractions and failure modes).
2. **Interactive Repository Explorer** — Inspect any public GitHub repository through static-only, progressive, on-demand analysis layers without ever executing untrusted code.

## Directory Layout

```text
.
├── docs/
│   ├── PHILOSOPHY.md       # Imus design philosophy & engineering principles
│   └── SECURITY_MODEL.md   # Zero-execution guarantees for untrusted GitHub repos
├── schemas/
│   └── analysis.schema.json # Shared contract between analysis backend & frontend
├── benchmarks/
│   └── sample-run.json     # Starter fixture for published benchmark runs & metrics
├── web/                    # Minimal Next.js (TypeScript) frontend
└── backend/                # Rust static-ingestion & layered analysis API starter (swappable)
```

## Getting Started

- **Frontend (`web/`)**: `cd web && npm install && npm run dev`
- **Backend (`backend/`)**: `cd backend && cargo check` (or `cargo run`)

Because the frontend communicates with the analysis engine exclusively over the JSON contracts in `schemas/`, the `backend/` implementation stays decoupled and easy to evolve or swap.
