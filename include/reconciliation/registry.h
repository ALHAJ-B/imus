#ifndef REGISTRY_H
#define REGISTRY_H

#include "reconcile_base.h"

// The regsitry is the systems lookup and association store. It's job is to maintain relationship between individual IR entities and logical sysmbols
//
// An entity is a representation of something in source, multiple entities can have the same logical symbol (multiple EntityIDs = one SymbolID), where as multiple symbols should never have one entity (multipe SymbolIDs != one EntityID)

typedef struct {
  SymbolID id;

  EntityID* entities; // the list of entities that are represented by the symbol
  size_t entity_count;
  size_t entity_capacity;

} SymbolEntry;

typedef struct {
  EntityID entity_id;
  SymbolID symbol_id;

} EntitySymbolMapping;

typedef struct {
  SymbolEntry* symbols; // the list of symbols in the registry
  size_t symbol_count;
  size_t symbol_capacity;
  
  EntitySymbolMapping* entity_map;
  size_t entity_map_count;
  size_t entity_map_capacity;

  // SymbolID next_symbol_id;

} SymbolRegistry;

int symbol_registry_init(SymbolRegistry* registry);

int symbol_registry_create(SymbolRegistry* registry, SymbolID* out_id);

void symbol_registry_destroy(SymbolRegistry* registry);
void symbol_regsitry_destroy(SymbolRegistry* registry); /* Legacy spelling alias */

int symbol_registry_add_entity(SymbolRegistry* registry, EntityID entity_id, SymbolID symbol_id);

int symbol_registry_lookup_entity(const SymbolRegistry* registry, EntityID entity_id, SymbolID symbol_id);
int symbol_registry_find_symbol(const SymbolRegistry* registry, EntityID entity_id, SymbolID* out_symbol_id);

const SymbolEntry* symbol_registry_get( const SymbolRegistry* registry, SymbolID symbol_id);

size_t symbol_registry_count( const SymbolRegistry* registry);

#endif
