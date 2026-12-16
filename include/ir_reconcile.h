#ifndef IR_RECONCILE_H
#define IR_RECONCILE_H

#include <stdbool.h>
#include "ir.h"
#include "translation/translation_unit.h"

typedef struct {
    bool strict_linkage;        /* When true, IR_LINKAGE_UNKNOWN is never guessed as external */
    bool enforce_type_match;    /* When true, mismatched canonical TypeIDs block matching */
} IRReconcileConfig;

/*
 * Returns default reconciliation settings for frontend-ingested projects
 * (strict_linkage = true, enforce_type_match = true).
 */
IRReconcileConfig ir_reconcile_default_config(void);

/*
 * Linkage- and TU-aware symbol reconciliation.
 * - Updates declaration->definition_id to point to the matching definition entity.
 * - Respects IR_LINKAGE_INTERNAL (restricted to the same TU / FileID) vs. IR_LINKAGE_EXTERNAL.
 * - If tu_table is NULL, physical FileIDs act as TU boundaries.
 * - If config is NULL, uses legacy-compatible settings (strict_linkage = false,
 *   enforce_type_match = true) so manually constructed IR entities continue to reconcile.
 * Returns the number of reconciled declarations, or -1 on error.
 */
int ir_reconcile_symbols_ex(
    IR* ir,
    const TUTable* tu_table,
    const IRReconcileConfig* config
);

/*
 * Reconcile declarations with their definitions across all entities in the IR.
 * Delegates directly to ir_reconcile_symbols_ex(ir, NULL, NULL).
 */
int ir_reconcile_symbols(IR* ir);

/*
 * Resolve extracted IR_TYPE_CALL_EXPR entities after ingestion and symbol reconciliation.
 * - Sets call_expr->definition_id when a unique, linkage-visible target definition exists.
 * - Emits IR_EDGE_CALL edges (preserving each call site's SourceRange) from the enclosing
 *   caller IR_TYPE_FUNCTION_DEF to the target callee IR_TYPE_FUNCTION_DEF.
 * - Leaves unresolved external or indirect calls intact without inventing definitions.
 * Returns the number of newly emitted IR_EDGE_CALL edges, or -1 on error.
 */
int ir_resolve_calls(IR* ir, const TUTable* tu_table);

/*
 * Resolve IR_TYPE_REFERENCE_EXPR entities to their target variable, parameter,
 * enum-constant, or function declarations/definitions using block-scoped LCRS
 * lexical containment and TU-aware file-scope visibility.
 * - Populates ref_entity->definition_id when a visible binding is established.
 * - Leaves unresolved external identifiers with definition_id == IR_INVALID_ID.
 * Returns the number of newly resolved reference expressions, or -1 on error.
 */
int ir_resolve_references(IR* ir, const TUTable* tu_table);

#endif /* IR_RECONCILE_H */
