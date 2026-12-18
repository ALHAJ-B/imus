#include "pdg_json.h"

#include <inttypes.h>
#include <stdint.h>
#include <string.h>

static void write_json_string(FILE* output, const char* value) {
    fputc('"', output);
    if (value != NULL) {
        for (const unsigned char* p = (const unsigned char*)value; *p != '\0'; p++) {
            switch (*p) {
                case '"': fputs("\\\"", output); break;
                case '\\': fputs("\\\\", output); break;
                case '\b': fputs("\\b", output); break;
                case '\f': fputs("\\f", output); break;
                case '\n': fputs("\\n", output); break;
                case '\r': fputs("\\r", output); break;
                case '\t': fputs("\\t", output); break;
                default:
                    if (*p < 0x20) {
                        fprintf(output, "\\u%04x", (unsigned)*p);
                    } else {
                        fputc(*p, output);
                    }
                    break;
            }
        }
    }
    fputc('"', output);
}

static const char* node_kind_name(PDGNodeKind kind) {
    switch (kind) {
        case PDG_NODE_OPERATION: return "OPERATION";
        case PDG_NODE_ENTRY: return "ENTRY";
        case PDG_NODE_CONTROL_PREDICATE: return "CONTROL_PREDICATE";
        case PDG_NODE_CONTROL_JUMP: return "CONTROL_JUMP";
        default: return "UNKNOWN";
    }
}

static const char* operation_name(DFGOperation operation) {
    switch (operation) {
        case DFG_OP_PARAM_DEF: return "PARAM_DEF";
        case DFG_OP_INIT: return "INIT";
        case DFG_OP_ASSIGN: return "ASSIGN";
        case DFG_OP_UNINIT_DEF: return "UNINIT_DEF";
        case DFG_OP_LITERAL: return "LITERAL";
        case DFG_OP_SIZEOF: return "SIZEOF";
        case DFG_OP_UNARY: return "UNARY";
        case DFG_OP_BINARY: return "BINARY";
        case DFG_OP_CAST: return "CAST";
        case DFG_OP_CONDITIONAL: return "CONDITIONAL";
        case DFG_OP_INIT_LIST: return "INIT_LIST";
        case DFG_OP_ADDRESS_OF: return "ADDRESS_OF";
        case DFG_OP_PHI: return "PHI";
        case DFG_OP_MEM_ENTRY: return "MEM_ENTRY";
        case DFG_OP_LOAD: return "LOAD";
        case DFG_OP_STORE: return "STORE";
        case DFG_OP_CALL: return "CALL";
        case DFG_OP_FUNC_REF: return "FUNC_REF";
        case DFG_OP_RETURN: return "RETURN";
        case DFG_OP_UNKNOWN: return "UNKNOWN";
        case DFG_OP_CONDITION: return "CONDITION";
        default: return "INVALID";
    }
}

static const char* edge_kind_name(PDGEdgeKind kind) {
    switch (kind) {
        case PDG_EDGE_DATA_FLOW: return "DATA_DEPENDENCY";
        case PDG_EDGE_MEMORY_DEP: return "MEMORY_DEPENDENCY";
        case PDG_EDGE_CONTROL_DEP: return "CONTROL_DEPENDENCY";
        default: return "UNKNOWN";
    }
}

static const char* cfg_certainty_name(CFGEdgeCertainty certainty) {
    switch (certainty) {
        case CFG_CERTAINTY_CONFIRMED: return "CONFIRMED";
        case CFG_CERTAINTY_POSSIBLE: return "POSSIBLE";
        case CFG_CERTAINTY_UNRESOLVED: return "UNRESOLVED";
        default: return "UNKNOWN";
    }
}

static const char* dfg_certainty_name(DFGCertainty certainty) {
    switch (certainty) {
        case DFG_CERTAINTY_CONFIRMED: return "CONFIRMED";
        case DFG_CERTAINTY_POSSIBLE: return "POSSIBLE";
        default: return "UNKNOWN";
    }
}

static const char* edge_certainty_name(const PDGEdge* edge) {
    if (edge->kind == PDG_EDGE_CONTROL_DEP) {
        return cfg_certainty_name(edge->control_certainty);
    }
    return dfg_certainty_name(edge->data_certainty);
}

static void write_source_range(FILE* output, const IREntity* entity) {
    if (entity == NULL || entity->source_range.file_id == IR_INVALID_FILE_ID) {
        fputs("null", output);
        return;
    }
    const SourceRange* range = &entity->source_range;
    fprintf(
        output,
        "{\"file_id\":%u,\"start_line\":%u,\"start_col\":%u,"
        "\"end_line\":%u,\"end_col\":%u}",
        range->file_id,
        range->start_line,
        range->start_col,
        range->end_line,
        range->end_col
    );
}

static void write_node_name(FILE* output, const IR* ir, const PDGNode* node) {
    const IREntity* variable = ir_get_entity_const(ir, node->variable_id);
    const IREntity* origin = ir_get_entity_const(ir, node->ir_entity_id);
    const char* variable_name = variable != NULL ? variable->name : NULL;
    const char* origin_name = origin != NULL ? origin->name : NULL;
    char name[512];

    switch (node->kind) {
        case PDG_NODE_OPERATION:
            if (variable_name != NULL && variable_name[0] != '\0') {
                snprintf(name, sizeof(name), "%s %s", operation_name(node->operation), variable_name);
            } else if (origin_name != NULL && origin_name[0] != '\0') {
                snprintf(name, sizeof(name), "%s %s", operation_name(node->operation), origin_name);
            } else {
                snprintf(name, sizeof(name), "%s", operation_name(node->operation));
            }
            break;
        case PDG_NODE_ENTRY:
            snprintf(name, sizeof(name), "Function entry");
            break;
        case PDG_NODE_CONTROL_PREDICATE:
            snprintf(name, sizeof(name), "Control predicate");
            break;
        case PDG_NODE_CONTROL_JUMP:
            snprintf(name, sizeof(name), "Control jump");
            break;
        default:
            snprintf(name, sizeof(name), "Unknown node");
            break;
    }
    write_json_string(output, name);
}

int pdg_write_json(FILE* output, const IR* ir, const PDG* pdg) {
    if (output == NULL || ir == NULL || pdg == NULL ||
        pdg->function_id == IR_INVALID_ID ||
        pdg->node_count >= UINT32_MAX) {
        return -1;
    }
    const IREntity* function = ir_get_entity_const(ir, pdg->function_id);
    if (function == NULL) {
        return -1;
    }

    uint32_t function_group_id = (uint32_t)pdg->node_count + 1;
    fputs("{\"version\":\"0.1\",\"graph_kind\":\"PDG\",\"files\":[", output);
    for (FileID file_id = 1; file_id <= (FileID)ir_file_count(ir); file_id++) {
        const char* path = ir_get_file_path(ir, file_id);
        if (file_id != 1) fputc(',', output);
        fprintf(output, "{\"id\":%u,\"path\":", file_id);
        write_json_string(output, path);
        fputc('}', output);
    }

    fputs("],\"entities\":[", output);
    fprintf(
        output,
        "{\"id\":%u,\"parent_id\":null,\"type\":\"FUNCTION_DEF\",\"name\":",
        function_group_id
    );
    write_json_string(output, function->name);
    fputs(",\"provenance\":\"UNKNOWN\",\"status\":\"VALID\",\"source_range\":", output);
    write_source_range(output, function);
    fputc('}', output);

    for (size_t i = 0; i < pdg->node_count; i++) {
        const PDGNode* node = &pdg->nodes[i];
        const IREntity* origin = ir_get_entity_const(ir, node->ir_entity_id);
        fprintf(
            output,
            ",{\"id\":%u,\"parent_id\":%u,\"type\":\"PDG_%s\",\"name\":",
            node->id,
            function_group_id,
            node_kind_name(node->kind)
        );
        write_node_name(output, ir, node);
        fprintf(
            output,
            ",\"provenance\":\"UNKNOWN\",\"status\":\"VALID\","
            "\"pdg_kind\":\"%s\",\"dfg_node_id\":%u,\"ir_entity_id\":%" PRIu64 ","
            "\"variable_id\":%" PRIu64 ",\"block_id\":%u,\"type_id\":%u,"
            "\"source_range\":",
            node_kind_name(node->kind),
            node->dfg_node_id,
            node->ir_entity_id,
            node->variable_id,
            node->block_id,
            node->type_id
        );
        write_source_range(output, origin);
        fputc('}', output);
    }

    fputs("],\"edges\":[", output);
    for (size_t i = 0; i < pdg->edge_count; i++) {
        const PDGEdge* edge = &pdg->edges[i];
        if (i != 0) fputc(',', output);
        fprintf(
            output,
            "{\"id\":%u,\"source_id\":%u,\"target_id\":%u,\"kind\":\"%s\","
            "\"certainty\":\"%s\",\"dfg_arc_id\":%u,"
            "\"control_cfg_edge_id\":%u,\"control_trigger_id\":%" PRIu64 "}",
            edge->id,
            edge->source,
            edge->target,
            edge_kind_name(edge->kind),
            edge_certainty_name(edge),
            edge->dfg_arc_id,
            edge->control_cfg_edge_id,
            edge->control_trigger_id
        );
    }
    fputs("]}\n", output);
    return ferror(output) ? -1 : 0;
}

static const char* cfg_block_kind_name(BasicBlockKind kind) {
    switch (kind) {
        case BB_KIND_ENTRY: return "ENTRY";
        case BB_KIND_NORMAL: return "NORMAL";
        case BB_KIND_EXIT: return "EXIT";
        default: return "UNKNOWN";
    }
}

static const char* cfg_edge_type_name(EdgeType type) {
    switch (type) {
        case EDGE_TRUE: return "TRUE";
        case EDGE_FALSE: return "FALSE";
        case EDGE_UNCONDITIONAL: return "UNCONDITIONAL";
        case EDGE_SWITCH_CASE: return "SWITCH_CASE";
        case EDGE_SWITCH_DEFAULT: return "SWITCH_DEFAULT";
        case EDGE_BACK_EDGE: return "BACK_EDGE";
        case EDGE_EXCEPTION: return "EXCEPTION";
        case EDGE_INDIRECT_BRANCH: return "INDIRECT_BRANCH";
        case EDGE_CALL: return "CALL";
        case EDGE_RETURN: return "RETURN";
        default: return "UNKNOWN";
    }
}

static const char* ir_type_name(IRType type) {
    switch (type) {
        case IR_TYPE_FUNCTION: return "FUNCTION";
        case IR_TYPE_FUNCTION_DECL: return "FUNCTION_DECL";
        case IR_TYPE_FUNCTION_DEF: return "FUNCTION_DEF";
        case IR_TYPE_GLOBAL_VARIABLE: return "GLOBAL_VARIABLE";
        case IR_TYPE_STRUCT_DEF: return "STRUCT_DEF";
        case IR_TYPE_UNION_DEF: return "UNION_DEF";
        case IR_TYPE_ENUM_DEF: return "ENUM_DEF";
        case IR_TYPE_ENUM_MEMBER: return "ENUM_MEMBER";
        case IR_TYPE_FIELD: return "FIELD";
        case IR_TYPE_TYPEDEF: return "TYPEDEF";
        case IR_TYPE_PARAMETER: return "PARAMETER";
        case IR_TYPE_VARIABLE: return "VARIABLE";
        default: return "ENTITY";
    }
}

static const char* linkage_name(IRLinkage linkage) {
    switch (linkage) {
        case IR_LINKAGE_NONE: return "NONE";
        case IR_LINKAGE_INTERNAL: return "INTERNAL";
        case IR_LINKAGE_EXTERNAL: return "EXTERNAL";
        case IR_LINKAGE_UNKNOWN: return "UNKNOWN";
        default: return "INVALID";
    }
}

static const char* storage_class_name(IRStorageClass storage_class) {
    switch (storage_class) {
        case IR_STORAGE_NONE: return "NONE";
        case IR_STORAGE_AUTO: return "AUTO";
        case IR_STORAGE_REGISTER: return "REGISTER";
        case IR_STORAGE_STATIC: return "STATIC";
        case IR_STORAGE_EXTERN: return "EXTERN";
        case IR_STORAGE_TYPEDEF: return "TYPEDEF";
        case IR_STORAGE_THREAD_LOCAL: return "THREAD_LOCAL";
        case IR_STORAGE_UNKNOWN: return "UNKNOWN";
        default: return "INVALID";
    }
}

static bool is_symbol_entity(IRType type) {
    switch (type) {
        case IR_TYPE_FUNCTION:
        case IR_TYPE_FUNCTION_DECL:
        case IR_TYPE_FUNCTION_DEF:
        case IR_TYPE_GLOBAL_VARIABLE:
        case IR_TYPE_STRUCT_DEF:
        case IR_TYPE_UNION_DEF:
        case IR_TYPE_ENUM_DEF:
        case IR_TYPE_ENUM_MEMBER:
        case IR_TYPE_FIELD:
        case IR_TYPE_TYPEDEF:
        case IR_TYPE_PARAMETER:
        case IR_TYPE_VARIABLE:
            return true;
        default:
            return false;
    }
}

static void write_source_text(FILE* output, const IR* ir, const IREntity* entity) {
    if (entity == NULL || entity->source_range.file_id == IR_INVALID_FILE_ID) {
        fputs("null", output);
        return;
    }
    const char* path = ir_get_file_path(ir, entity->source_range.file_id);
    FILE* source = path != NULL ? fopen(path, "r") : NULL;
    if (source == NULL) {
        fputs("null", output);
        return;
    }

    char snippet[2048] = {0};
    char line[1024];
    uint32_t line_number = 0;
    while (fgets(line, sizeof(line), source) != NULL) {
        line_number++;
        if (line_number >= entity->source_range.start_line &&
            line_number <= entity->source_range.end_line) {
            size_t used = strlen(snippet);
            if (used < sizeof(snippet) - 1) {
                strncat(snippet, line, sizeof(snippet) - used - 1);
            }
        }
        if (line_number >= entity->source_range.end_line) break;
    }
    fclose(source);
    if (snippet[0] == '\0') fputs("null", output);
    else write_json_string(output, snippet);
}

static void write_files(FILE* output, const IR* ir) {
    fputc('[', output);
    for (FileID file_id = 1; file_id <= (FileID)ir_file_count(ir); file_id++) {
        if (file_id != 1) fputc(',', output);
        fprintf(output, "{\"id\":%u,\"path\":", file_id);
        write_json_string(output, ir_get_file_path(ir, file_id));
        fputc('}', output);
    }
    fputc(']', output);
}

static void write_symbols(FILE* output, const IR* ir) {
    bool first = true;
    fputc('[', output);
    for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
        const IREntity* entity = ir_get_entity_const(ir, id);
        if (entity == NULL || entity->name == NULL || !is_symbol_entity(entity->type)) {
            continue;
        }
        if (!first) fputc(',', output);
        first = false;
        fprintf(
            output,
            "{\"id\":%" PRIu64 ",\"name\":",
            entity->id
        );
        write_json_string(output, entity->name);
        fprintf(
            output,
            ",\"type\":\"%s\",\"linkage\":\"%s\",\"storage_class\":\"%s\","
            "\"type_id\":%u,\"definition_id\":%" PRIu64 ",\"source_range\":",
            ir_type_name(entity->type),
            linkage_name(entity->linkage),
            storage_class_name(entity->storage_class),
            entity->type_id,
            entity->definition_id
        );
        write_source_range(output, entity);
        fputc('}', output);
    }
    fputc(']', output);
}

static void write_function_group(
    FILE* output,
    uint32_t group_id,
    const IR* ir,
    EntityID function_id
) {
    const IREntity* function = ir_get_entity_const(ir, function_id);
    fprintf(output, "{\"id\":%u,\"parent_id\":null,\"type\":\"FUNCTION_DEF\",\"name\":", group_id);
    write_json_string(output, function != NULL ? function->name : NULL);
    fputs(",\"provenance\":\"UNKNOWN\",\"status\":\"VALID\",\"source_range\":", output);
    write_source_range(output, function);
    fputc('}', output);
}

static void write_cfg_graph(FILE* output, const IR* ir, const CFG* cfg, const DFG* dfg) {
    uint32_t group_id = (uint32_t)cfg->block_count + 1;
    fputs("{\"graph_kind\":\"CFG\",\"entities\":[", output);
    write_function_group(output, group_id, ir, cfg->function_id);
    for (size_t i = 0; i < cfg->block_count; i++) {
        const BasicBlock* block = &cfg->blocks[i];
        EntityID origin_id = block->terminator_id;
        if (origin_id == IR_INVALID_ID && block->statement_count != 0) {
            origin_id = block->statements[0];
        }
        const IREntity* origin = ir_get_entity_const(ir, origin_id);
        fprintf(
            output,
            ",{\"id\":%u,\"parent_id\":%u,\"type\":\"CFG_BLOCK\",\"name\":\"%s\","
            "\"block_id\":%u,\"block_kind\":\"%s\",\"reachable\":%s,"
            "\"statement_ids\":[",
            block->id,
            group_id,
            cfg_block_kind_name(block->kind),
            block->id,
            cfg_block_kind_name(block->kind),
            block->is_reachable ? "true" : "false"
        );
        for (size_t j = 0; j < block->statement_count; j++) {
            if (j != 0) fputc(',', output);
            fprintf(output, "%" PRIu64, block->statements[j]);
        }
        fputs("],\"variable_ids\":[", output);
        bool first_variable = true;
        if (dfg != NULL) {
            for (size_t j = 0; j < dfg->node_count; j++) {
                const DFGNode* node = &dfg->nodes[j];
                if (node->block_id != block->id || node->variable_id == IR_INVALID_ID) {
                    continue;
                }
                bool seen = false;
                for (size_t k = 0; k < j; k++) {
                    if (dfg->nodes[k].block_id == block->id &&
                        dfg->nodes[k].variable_id == node->variable_id) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) {
                    if (!first_variable) fputc(',', output);
                    fprintf(output, "%" PRIu64, node->variable_id);
                    first_variable = false;
                }
            }
        }
        fputs("],\"source_range\":", output);
        write_source_range(output, origin);
        fputs(",\"source_text\":", output);
        write_source_text(output, ir, origin);
        fputc('}', output);
    }

    fputs("],\"edges\":[", output);
    for (size_t i = 0; i < cfg->edge_count; i++) {
        const CFGEdge* edge = &cfg->edges[i];
        if (i != 0) fputc(',', output);
        fprintf(
            output,
            "{\"id\":%u,\"source_id\":%u,\"target_id\":%u,"
            "\"kind\":\"CONTROL_FLOW\",\"edge_type\":\"%s\","
            "\"certainty\":\"%s\",\"trigger_id\":%" PRIu64 ","
            "\"is_back_edge\":%s}",
            edge->id,
            edge->source,
            edge->target,
            cfg_edge_type_name(edge->type),
            cfg_certainty_name(edge->certainty),
            edge->trigger_id,
            edge->is_back_edge ? "true" : "false"
        );
    }
    fputs("]}", output);
}

static void write_dfg_graph(FILE* output, const IR* ir, const DFG* dfg) {
    uint32_t group_id = (uint32_t)dfg->node_count + 1;
    fputs("{\"graph_kind\":\"DFG\",\"entities\":[", output);
    write_function_group(output, group_id, ir, dfg->function_id);
    for (size_t i = 0; i < dfg->node_count; i++) {
        const DFGNode* node = &dfg->nodes[i];
        const IREntity* variable = ir_get_entity_const(ir, node->variable_id);
        const IREntity* origin = ir_get_entity_const(ir, node->ir_entity_id);
        char name[512];
        if (variable != NULL && variable->name != NULL) {
            snprintf(name, sizeof(name), "%s %s", operation_name(node->op), variable->name);
        } else if (origin != NULL && origin->name != NULL) {
            snprintf(name, sizeof(name), "%s %s", operation_name(node->op), origin->name);
        } else {
            snprintf(name, sizeof(name), "%s", operation_name(node->op));
        }
        fprintf(
            output,
            ",{\"id\":%u,\"parent_id\":%u,\"type\":\"DFG_OPERATION\",\"name\":",
            node->id,
            group_id
        );
        write_json_string(output, name);
        fprintf(
            output,
            ",\"operation\":\"%s\",\"dfg_node_id\":%u,"
            "\"ir_entity_id\":%" PRIu64 ",\"variable_id\":%" PRIu64 ","
            "\"memory_location_id\":%u,\"block_id\":%u,\"type_id\":%u,"
            "\"source_range\":",
            operation_name(node->op),
            node->id,
            node->ir_entity_id,
            node->variable_id,
            node->mem_loc_id,
            node->block_id,
            node->type_id
        );
        write_source_range(output, origin);
        fputs(",\"source_text\":", output);
        write_source_text(output, ir, origin);
        fputc('}', output);
    }
    fputs("],\"edges\":[", output);
    for (size_t i = 0; i < dfg->arc_count; i++) {
        const DFGArc* arc = &dfg->arcs[i];
        if (i != 0) fputc(',', output);
        fprintf(
            output,
            "{\"id\":%u,\"source_id\":%u,\"target_id\":%u,"
            "\"kind\":\"%s\",\"certainty\":\"%s\","
            "\"variable_id\":%" PRIu64 ",\"memory_location_id\":%u,"
            "\"has_operand_index\":%s,\"operand_index\":%u,"
            "\"is_callee_target\":%s}",
            arc->id,
            arc->source,
            arc->target,
            arc->kind == DFG_EDGE_MEMORY_DEP ? "MEMORY_DEPENDENCY" : "DATA_DEPENDENCY",
            dfg_certainty_name(arc->certainty),
            arc->variable_id,
            arc->mem_loc_id,
            arc->has_operand_index ? "true" : "false",
            arc->operand_index,
            arc->is_callee_target ? "true" : "false"
        );
    }
    fputs("]}", output);
}

static void write_pdg_graph(FILE* output, const IR* ir, const PDG* pdg) {
    uint32_t group_id = (uint32_t)pdg->node_count + 1;
    fputs("{\"graph_kind\":\"PDG\",\"entities\":[", output);
    write_function_group(output, group_id, ir, pdg->function_id);
    for (size_t i = 0; i < pdg->node_count; i++) {
        const PDGNode* node = &pdg->nodes[i];
        const IREntity* origin = ir_get_entity_const(ir, node->ir_entity_id);
        fprintf(
            output,
            ",{\"id\":%u,\"parent_id\":%u,\"type\":\"PDG_%s\",\"name\":",
            node->id,
            group_id,
            node_kind_name(node->kind)
        );
        write_node_name(output, ir, node);
        fprintf(
            output,
            ",\"pdg_kind\":\"%s\",\"operation\":\"%s\","
            "\"dfg_node_id\":%u,\"ir_entity_id\":%" PRIu64 ","
            "\"variable_id\":%" PRIu64 ",\"memory_location_id\":%u,"
            "\"block_id\":%u,\"type_id\":%u,\"source_range\":",
            node_kind_name(node->kind),
            operation_name(node->operation),
            node->dfg_node_id,
            node->ir_entity_id,
            node->variable_id,
            node->mem_loc_id,
            node->block_id,
            node->type_id
        );
        write_source_range(output, origin);
        fputs(",\"source_text\":", output);
        write_source_text(output, ir, origin);
        fputc('}', output);
    }
    fputs("],\"edges\":[", output);
    for (size_t i = 0; i < pdg->edge_count; i++) {
        const PDGEdge* edge = &pdg->edges[i];
        if (i != 0) fputc(',', output);
        fprintf(
            output,
            "{\"id\":%u,\"source_id\":%u,\"target_id\":%u,\"kind\":\"%s\","
            "\"certainty\":\"%s\",\"dfg_arc_id\":%u,"
            "\"control_cfg_edge_id\":%u,\"control_trigger_id\":%" PRIu64 "}",
            edge->id,
            edge->source,
            edge->target,
            edge_kind_name(edge->kind),
            edge_certainty_name(edge),
            edge->dfg_arc_id,
            edge->control_cfg_edge_id,
            edge->control_trigger_id
        );
    }
    fputs("]}", output);
}

int analysis_graphs_write_json(
    FILE* output,
    const IR* ir,
    const CFG* cfg,
    const DFG* dfg,
    const PDG* pdg
) {
    if (output == NULL || ir == NULL || cfg == NULL || dfg == NULL || pdg == NULL ||
        cfg->function_id != dfg->function_id ||
        cfg->function_id != pdg->function_id) {
        return -1;
    }
    const IREntity* function = ir_get_entity_const(ir, cfg->function_id);
    if (function == NULL) return -1;

    fputs("{\"version\":\"0.1\",\"graph_kind\":\"BUNDLE\",\"files\":", output);
    write_files(output, ir);
    fputs(",\"function\":{\"id\":", output);
    fprintf(output, "%" PRIu64 ",\"name\":", cfg->function_id);
    write_json_string(output, function->name);
    fputs("},\"symbols\":", output);
    write_symbols(output, ir);
    fputs(",\"graphs\":{\"CFG\":", output);
    write_cfg_graph(output, ir, cfg, dfg);
    fputs(",\"DFG\":", output);
    write_dfg_graph(output, ir, dfg);
    fputs(",\"PDG\":", output);
    write_pdg_graph(output, ir, pdg);
    fputs("}}\n", output);
    return ferror(output) ? -1 : 0;
}
