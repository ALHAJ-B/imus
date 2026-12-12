#ifndef RECONCILE_BASE_H
#define RECONCILE_BASE_H

#include <stdint.h>

#include "../ir_base.h"
#include "../ir_types.h"
#include "../translation/translation_unit.h"

// for V1, the reconciliation subsystem is set around 4 responsibilies:
//-Candidate discovery
//- Scope and linkage validation
//    -Symbol assignment
//    -Registry and results
//
//Entity-> Representation of something in source code like a function declaration, function definition, etc
//
//Scope-> Where is an identifier visible
//
//Linkage-> Can declarations in the different scopes/translation units refer to the same entity
//
//For V1, file scope and external linkage, reconciliation across translation units, file scope and internal linkage, only reconcile within a translation unit,
//block scope and no linkage, never merge, other/unknown scope and linakge, leave unresolved for now.
//
//
typedef uint64_t SymbolID;

#define SYMBOL_INVALID_ID ((SymbolID)0)

typedef enum {
  LINKAGE_INVALID = 0,
  LINKAGE_NONE = 1,
  LINKAGE_INTERNAL,
  LINKAGE_EXTERNAL,
  LINKAGE_UNKNOWN // result of incomplete semantanic info, isnt the same as invalid

} SymbolLinkage;

typedef enum {
  SCOPE_INVALID = 0,
  SCOPE_UNKNOWN = 1,
  SCOPE_FILE,
  SCOPE_BLOCK,
  SCOPE_FUNCTION,
  SCOPE_OTHER

} SymbolScopeKind;

typedef enum {
  RECONCILE_INVALID = 0,
  RECONCILE_MATCH = 1,
  RECONCILE_UNMATCHED,
  RECONCILE_AMBIGUOUS,
  RECONCILE_INSUFFICIENT_INFO,
  RECONCILE_CONFLICT

} ReconcileStatus;

#endif
