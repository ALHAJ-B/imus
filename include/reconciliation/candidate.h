#ifndef CANDIDATE_H
#define CANDIDATE_H

#include "reconcile_base.h"

/*
 * A candidate represents an unresolved entity occurrence within a translation
 * unit context. Metadata already stored on IREntity (name, IRType, TypeID,
 * IRLinkage, storage attributes, SourceRange) is read directly from Core IR via
 * entity_id rather than duplicated here; lexical scope is derived from the IR's
 * LCRS parent hierarchy.
 */
typedef struct {
  EntityID entity_id;
  TranslationUnitID unit_id;      /* Concrete TU, or TU_INVALID_ID (0) if TU context is unknown */
  SymbolScopeKind scope;          /* Lexical scope derived from IR LCRS containment */
  EntityID scope_owner_id;        /* Enclosing lexical scope owner, or IR_INVALID_ID at file scope */
} SymbolCandidate;

#endif /* CANDIDATE_H */
