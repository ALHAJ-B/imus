# Imus Published Benchmarks

Store reproducible evaluation runs as JSON artifacts in this directory.

In keeping with Principles 4, 6, 7, and 8 of `docs/PHILOSOPHY.md`, every benchmark record must include:
- **Resource costs**: CPU time, peak memory, IR storage footprint, and skipped vs. parsed file counts.
- **Epistemic breakdown**: Counts of `ESTABLISHED`, `PARTIAL`, and `UNKNOWN` relationships rather than a single inflated accuracy number.
- **Capability boundaries**: Explicit failure modes, malformed/macro-heavy constructs not yet resolved, and budget truncations.
