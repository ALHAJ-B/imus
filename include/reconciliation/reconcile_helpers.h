

#include <stdio.h>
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
 * An IR contains entities representing declarartions, definitions, functions, variables, etc
 *
 * Reconciliation needs to examin soe if these  and determine which is which, but how do we determine what a candidate is? *Reconciliation candidate
 *
 * A reconciliation candidate is a selected IR entity packaged with the info needed for reconciliation.
 *
 * IR Entity warehouse(IR)-> Eligibility Filter-> Candidate Collection-> Symbol matching
 *
 * A candidate is an entity but an entity isnt necessarily a candidate
 */
bool is_eligible_entity(const IREntity* entity);

SymbolScopeKind classify_scope(const IR* ir, const IREntity* entity);



