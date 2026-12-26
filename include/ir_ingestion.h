#ifndef IR_INGESTION_H
#define IR_INGESTION_H

#include <stdbool.h>
#include "ir.h"
#include "ir_reconcile.h"
#include "translation/translation_unit.h"

typedef enum {
  FRONTEND_CLANG,
  FRONTEND_TREE_SITTER
} FrontendKind;

typedef struct {
  FrontendKind frontend;
  bool auto_reconcile;              /* Default: true */
  bool auto_resolve_calls;          /* Default: true */
  bool allow_partial_reconcile;     /* Default: false (set true to reconcile even when some files fail) */
  bool fallback_to_treesitter;      /* Default: false (set true to fall back to Tree-sitter on Clang failure) */
  IRReconcileConfig reconcile_config;
  const char* const* clang_args;    /* Optional compiler arguments for Clang frontend */
  int num_clang_args;
  TUTable* tu_table;                /* Optional external TUTable populated during ingestion */
  const char* const* excluded_directory_names;
  size_t excluded_directory_count;
} IRIngestionConfig;

typedef struct {
  size_t discovered_files;
  size_t ingested_files;
  size_t failed_files;
  size_t fallback_files;            /* Files recovered via Tree-sitter fallback when Clang failed */
  bool input_complete;
  bool postprocessing_complete;
  bool complete;
} IRIngestionReport;

/*
 * Build default ingestion configuration for `frontend` (auto_reconcile = true,
 * auto_resolve_calls = true, strict linkage & canonical type checking enabled).
 */
IRIngestionConfig ir_ingestion_default_config(FrontendKind frontend);

/*
 * Ingest all .h and .c files under `project_root` using explicit configuration.
 * Files are ordered deterministically (.h headers before .c translation units).
 * Returns the number of successfully ingested files, or -1 if discovery,
 * parsing, or post-processing fails. Incomplete input is never reconciled.
 */
int ir_ingest_directory_ex(
    IR* ir,
    const char* project_root,
    const IRIngestionConfig* config
);

/*
 * Like ir_ingest_directory_ex(), but fills `report` on success or failure.
 * A report with complete == false must not be presented as a full project
 * analysis. Failed files are reported to stderr with their paths.
 */
int ir_ingest_directory_report(
    IR* ir,
    const char* project_root,
    const IRIngestionConfig* config,
    IRIngestionReport* report
);

/*
 * Default project ingestion entry point: ingests `project_root`, automatically
 * reconciles cross-file symbols, and emits resolved IR_EDGE_CALL edges.
 */
int ir_ingest_directory(IR* ir, const char* project_root, FrontendKind frontend);

#endif /* IR_INGESTION_H */
