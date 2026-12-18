#ifndef RECONCILE_HELPERS_H
#define RECONCILE_HELPERS_H

#include <stdbool.h>

#include "../ir_entity.h"
#include "../ir.h"
#include "reconcile_base.h"

/*
 * Why Reconciliation?
 *
 * We have multiple translation units, each gets parsed independently, producing IR entities
 * The reconciliation subsystem needs to determine that two or more entities represent the same logical function
 * But not every entity in an IR should participate in reconciliation. So?
 *
 * IR entities-> Entity eligibility helper
 *
 * What is a candidate?
 * An IR contains entities representing declarations, definitions, functions, variables, etc.
 *
 * A reconciliation candidate is a selected IR entity packaged with the info needed for reconciliation.
 *
 * IR Entity warehouse(IR)-> Eligibility Filter-> Candidate Collection-> Symbol matching
 *
 * A candidate is an entity but an entity isn't necessarily a candidate.
 */
bool is_eligible_entity(const IREntity* entity);

SymbolScopeKind classify_scope(const IR* ir, const IREntity* entity);

#endif /* RECONCILE_HELPERS_H */
