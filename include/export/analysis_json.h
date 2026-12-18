#ifndef EXPORT_ANALYSIS_JSON_H
#define EXPORT_ANALYSIS_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "../ir.h"
#include "../translation/translation_unit.h"
#include "../cfg/cfg.h"
#include "../dfg/dfg.h"

typedef struct PDG PDG;

typedef struct {
    const char* project_root;       /* Optional root path stripped for relative file paths */
    const char* analysis_level;     /* "L0", "L1", "L2", or "L3" (defaults to "L3" if NULL) */
    bool symbols_reconciled;        /* False when --no-reconcile was requested */
    bool calls_resolved;            /* False when --no-call-graph was requested */
} AnalysisExportOptions;

AnalysisExportOptions analysis_export_default_options(void);

/*
 * Write the repository-wide multi-level index (`project.analysis.json`, version 0.2):
 * - analysis_state capability flags (preserving UNKNOWN / UNANALYZED vs NONE)
 * - normalized files[] and directory-derived Level-2 modules (directories[])
 * - syntactic file_includes[] (from FileIncludeTable)
 * - project-level symbols[] with formatted C types and per-function graph availability
 * - interprocedural symbol_edges[] (CALL, UNRESOLVED_CALL, INDIRECT_CALL, DECLARES,
 *   GLOBAL_REF, FUNC_REF, TYPE_REF)
 * - rolled-up file_edges[] (INCLUDE + cross-file semantic dependencies)
 */
int analysis_write_project_index_json(
    FILE* output,
    const IR* ir,
    const TUTable* tus,
    const CFGTable* cfgs,
    const DFGTable* dfgs,
    const PDG* const* pdgs,
    size_t pdg_count,
    const AnalysisExportOptions* options
);

/*
 * Write an intraprocedural function bundle (`functions/fn_<EntityID>.json`, version 0.2).
 * Accepts any non-empty subset of (cfg, dfg, pdg) matching `function_id` so L1 (CFG-only)
 * and L2 (CFG+DFG) exports succeed without requiring PDG construction.
 */
int analysis_write_function_bundle_json(
    FILE* output,
    const IR* ir,
    EntityID function_id,
    const CFG* cfg,
    const DFG* dfg,
    const PDG* pdg
);

/*
 * Export a complete two-tier visualization directory into `output_dir`:
 * - `<output_dir>/project.analysis.json`
 * - `<output_dir>/functions/fn_<EntityID>.json` for each FUNCTION_DEF that has at least
 *   one constructed graph in `cfgs`, `dfgs`, or `pdgs`.
 */
int analysis_export_directory(
    const char* output_dir,
    const IR* ir,
    const TUTable* tus,
    const CFGTable* cfgs,
    const DFGTable* dfgs,
    const PDG* const* pdgs,
    size_t pdg_count,
    const AnalysisExportOptions* options
);

#endif /* EXPORT_ANALYSIS_JSON_H */
