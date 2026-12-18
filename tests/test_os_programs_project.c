#include "ir_ingestion.h"
#include "cfg/cfg.h"
#include "dfg/dfg.h"
#include "export/analysis_json.h"
#include "pdg.h"
#include "pdg_json.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* const excluded_directories[] = {"build", "tests"};
static const char* const representative_functions[] = {
    "my_malloc",
    "vm_run",
    "stack_push"
};

static EntityID find_function(const IR* ir, const char* name) {
    for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
        const IREntity* entity = ir_get_entity_const(ir, id);
        if (entity != NULL &&
            entity->type == IR_TYPE_FUNCTION_DEF &&
            entity->name != NULL &&
            strcmp(entity->name, name) == 0) {
            return id;
        }
    }
    return IR_INVALID_ID;
}

static void count_project_metrics(
    const IR* ir,
    size_t* out_functions,
    size_t* out_internal_symbols,
    size_t* out_cross_file_definitions,
    size_t* out_resolved_calls,
    size_t* out_unresolved_calls
) {
    *out_functions = 0;
    *out_internal_symbols = 0;
    *out_cross_file_definitions = 0;
    *out_resolved_calls = 0;
    *out_unresolved_calls = 0;

    for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
        const IREntity* entity = ir_get_entity_const(ir, id);
        if (entity == NULL) continue;

        if (entity->type == IR_TYPE_FUNCTION_DEF) {
            (*out_functions)++;
        }
        if (entity->linkage == IR_LINKAGE_INTERNAL) {
            (*out_internal_symbols)++;
        }
        if ((entity->type == IR_TYPE_FUNCTION_DECL ||
             entity->type == IR_TYPE_GLOBAL_VARIABLE) &&
            entity->definition_id != IR_INVALID_ID) {
            const IREntity* definition = ir_get_entity_const(ir, entity->definition_id);
            if (definition != NULL &&
                definition->source_range.file_id != entity->source_range.file_id) {
                (*out_cross_file_definitions)++;
            }
        }
        if (entity->type == IR_TYPE_CALL_EXPR) {
            if (entity->definition_id == IR_INVALID_ID) {
                (*out_unresolved_calls)++;
            }
        }
        for (size_t edge_index = 0; edge_index < entity->relations.count; edge_index++) {
            if (entity->relations.data[edge_index].kind == IR_EDGE_CALL) {
                (*out_resolved_calls)++;
            }
        }
    }
}

static void export_representative_graphs(
    const IR* ir,
    const CFGTable* cfgs,
    const DFGTable* dfgs,
    const char* output_directory,
    const char* frontend_name,
    const char* function_name
) {
    EntityID function_id = find_function(ir, function_name);
    if (function_id == IR_INVALID_ID) {
        fprintf(stderr, "%s: missing function definition '%s'\n", frontend_name, function_name);
        exit(EXIT_FAILURE);
    }

    const CFG* cfg = cfg_table_get_for_function(cfgs, function_id);
    const DFG* dfg = dfg_table_get_for_function(dfgs, function_id);
    if (cfg == NULL || dfg == NULL) {
        fprintf(stderr, "%s: no CFG/DFG for '%s'\n", frontend_name, function_name);
        exit(EXIT_FAILURE);
    }

    PDG* pdg = pdg_build_function(ir, cfg, dfg);
    if (pdg == NULL || pdg_validate(pdg, ir, cfg, dfg, NULL) != 0) {
        fprintf(stderr, "%s: invalid PDG for '%s'\n", frontend_name, function_name);
        pdg_destroy(pdg);
        exit(EXIT_FAILURE);
    }

    size_t data_edges = 0;
    size_t control_edges = 0;
    for (size_t i = 0; i < pdg->edge_count; i++) {
        if (pdg->edges[i].kind == PDG_EDGE_DATA_FLOW) data_edges++;
        if (pdg->edges[i].kind == PDG_EDGE_CONTROL_DEP) control_edges++;
    }
    if (data_edges == 0 || control_edges == 0) {
        fprintf(
            stderr,
            "%s: expected data and control dependencies for '%s' (data=%zu control=%zu)\n",
            frontend_name,
            function_name,
            data_edges,
            control_edges
        );
        pdg_destroy(pdg);
        exit(EXIT_FAILURE);
    }

    char output_path[PATH_MAX];
    int path_length = snprintf(
        output_path,
        sizeof(output_path),
        "%s/%s_%s.analysis.json",
        output_directory,
        frontend_name,
        function_name
    );
    if (path_length < 0 || (size_t)path_length >= sizeof(output_path)) {
        fprintf(stderr, "output path is too long\n");
        pdg_destroy(pdg);
        exit(EXIT_FAILURE);
    }
    FILE* output = fopen(output_path, "w");
    if (output == NULL) {
        fprintf(stderr, "could not export analysis graphs to '%s'\n", output_path);
        pdg_destroy(pdg);
        exit(EXIT_FAILURE);
    }
    int write_result = analysis_graphs_write_json(output, ir, cfg, dfg, pdg);
    int close_result = fclose(output);
    if (write_result != 0 || close_result != 0) {
        fprintf(stderr, "could not export analysis graphs to '%s'\n", output_path);
        pdg_destroy(pdg);
        exit(EXIT_FAILURE);
    }

    printf(
        "  Graphs %-10s CFG=%zu DFG=%zu PDG=%zu data=%zu control=%zu -> %s\n",
        function_name,
        cfg->block_count,
        dfg->node_count,
        pdg->node_count,
        data_edges,
        control_edges,
        output_path
    );
    pdg_destroy(pdg);
}

static void analyze_project(
    const char* project_root,
    const char* output_directory,
    const char* frontend_name,
    FrontendKind frontend,
    const char* const* clang_args,
    int clang_arg_count
) {
    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    if (ir == NULL || tus == NULL) {
        fprintf(stderr, "could not create IR/TUTable\n");
        tu_table_destroy(tus);
        ir_destroy(ir);
        exit(EXIT_FAILURE);
    }

    IRIngestionConfig config = ir_ingestion_default_config(frontend);
    config.tu_table = tus;
    config.clang_args = clang_args;
    config.num_clang_args = clang_arg_count;
    config.excluded_directory_names = excluded_directories;
    config.excluded_directory_count =
        sizeof(excluded_directories) / sizeof(excluded_directories[0]);

    IRIngestionReport report = {0};
    int ingested = ir_ingest_directory_report(ir, project_root, &config, &report);
    if (ingested < 0 || !report.complete ||
        report.failed_files != 0 ||
        report.discovered_files != report.ingested_files ||
        ir_file_count(ir) != report.ingested_files) {
        fprintf(
            stderr,
            "%s: incomplete ingestion (discovered=%zu ingested=%zu failed=%zu)\n",
            frontend_name,
            report.discovered_files,
            report.ingested_files,
            report.failed_files
        );
        tu_table_destroy(tus);
        ir_destroy(ir);
        exit(EXIT_FAILURE);
    }

    size_t functions, internal_symbols, cross_file_definitions;
    size_t resolved_calls, unresolved_calls;
    count_project_metrics(
        ir,
        &functions,
        &internal_symbols,
        &cross_file_definitions,
        &resolved_calls,
        &unresolved_calls
    );
    if (functions == 0 || internal_symbols == 0 ||
        cross_file_definitions == 0 || resolved_calls == 0 ||
        unresolved_calls == 0 || type_table_count(ir_get_type_table_const(ir)) == 0) {
        fprintf(
            stderr,
            "%s: expected project-level types, linkage, reconciliation and calls "
            "(functions=%zu internal=%zu cross-file=%zu resolved=%zu unresolved=%zu)\n",
            frontend_name,
            functions,
            internal_symbols,
            cross_file_definitions,
            resolved_calls,
            unresolved_calls
        );
        tu_table_destroy(tus);
        ir_destroy(ir);
        exit(EXIT_FAILURE);
    }

    printf(
        "%s: files=%zu functions=%zu internal=%zu cross-file=%zu "
        "resolved-calls=%zu unresolved-calls=%zu types=%zu\n",
        frontend_name,
        report.ingested_files,
        functions,
        internal_symbols,
        cross_file_definitions,
        resolved_calls,
        unresolved_calls,
        type_table_count(ir_get_type_table_const(ir))
    );

    CFGTable* cfgs = cfg_table_create();
    DFGTable* dfgs = dfg_table_create();
    if (cfgs == NULL || dfgs == NULL) {
        fprintf(stderr, "could not create CFG/DFG tables\n");
        cfg_table_destroy(cfgs);
        dfg_table_destroy(dfgs);
        tu_table_destroy(tus);
        ir_destroy(ir);
        exit(EXIT_FAILURE);
    }

    int cfg_count = cfg_table_build_from_ir(cfgs, ir);
    int dfg_count = dfg_table_build_from_ir(dfgs, ir, cfgs);
    if (cfg_count <= 0 || dfg_count <= 0 ||
        (size_t)cfg_count != cfg_table_count(cfgs) ||
        (size_t)dfg_count != dfg_table_count(dfgs)) {
        fprintf(stderr, "%s: CFG/DFG construction failed\n", frontend_name);
        cfg_table_destroy(cfgs);
        dfg_table_destroy(dfgs);
        tu_table_destroy(tus);
        ir_destroy(ir);
        exit(EXIT_FAILURE);
    }
    printf("  CFGs=%d DFGs=%d includes=%zu\n",
           cfg_count,
           dfg_count,
           file_include_table_count(ir_get_include_table_const(ir)));

    for (size_t i = 0;
         i < sizeof(representative_functions) / sizeof(representative_functions[0]);
         i++) {
        export_representative_graphs(
            ir,
            cfgs,
            dfgs,
            output_directory,
            frontend_name,
            representative_functions[i]
        );
    }

    /* Build PDGs for all functions and export full multi-level two-tier project index */
    size_t max_pdgs = cfg_table_count(cfgs);
    PDG** all_pdgs = max_pdgs > 0 ? (PDG**)calloc(max_pdgs, sizeof(*all_pdgs)) : NULL;
    size_t pdg_count = 0;
    for (EntityID eid = 1; all_pdgs != NULL && eid <= ir_entity_count(ir); eid++) {
        const IREntity* e = ir_get_entity_const(ir, eid);
        if (e == NULL || e->type != IR_TYPE_FUNCTION_DEF) continue;
        const CFG* f_cfg = cfg_table_get_for_function(cfgs, eid);
        const DFG* f_dfg = dfg_table_get_for_function(dfgs, eid);
        if (f_cfg == NULL || f_dfg == NULL) continue;
        PDG* f_pdg = pdg_build_function(ir, f_cfg, f_dfg);
        if (f_pdg != NULL && pdg_validate(f_pdg, ir, f_cfg, f_dfg, NULL) == 0) {
            all_pdgs[pdg_count++] = f_pdg;
        } else {
            pdg_destroy(f_pdg);
        }
    }

    char project_out_dir[PATH_MAX];
    int p_len = snprintf(
        project_out_dir,
        sizeof(project_out_dir),
        "%s/%s",
        output_directory,
        frontend_name
    );
    AnalysisExportOptions export_opts = analysis_export_default_options();
    export_opts.project_root = project_root;
    export_opts.analysis_level = "L3";
    if (p_len <= 0 || (size_t)p_len >= sizeof(project_out_dir) ||
        analysis_export_directory(
            project_out_dir,
            ir,
            tus,
            cfgs,
            dfgs,
            (const PDG* const*)all_pdgs,
            pdg_count,
            &export_opts) != 0) {
        fprintf(stderr, "%s: failed to export two-tier project directory\n", frontend_name);
        for (size_t i = 0; i < pdg_count; i++) pdg_destroy(all_pdgs[i]);
        free(all_pdgs);
        cfg_table_destroy(cfgs);
        dfg_table_destroy(dfgs);
        tu_table_destroy(tus);
        ir_destroy(ir);
        exit(EXIT_FAILURE);
    }
    printf("  Project index -> %s/project.analysis.json (%zu function bundles)\n",
           project_out_dir,
           pdg_count);

    for (size_t i = 0; i < pdg_count; i++) pdg_destroy(all_pdgs[i]);
    free(all_pdgs);
    cfg_table_destroy(cfgs);
    dfg_table_destroy(dfgs);
    tu_table_destroy(tus);
    ir_destroy(ir);
}

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <os_programs_root> <output_directory>\n", argv[0]);
        return EXIT_FAILURE;
    }

    const char* project_root = argv[1];

    char include_paths[7][PATH_MAX + 3];
    const char* include_directories[] = {
        "",
        "/allocator",
        "/arena",
        "/debug",
        "/mutex",
        "/vmm",
        "/containers"
    };
    const char* clang_args[9];
    for (size_t i = 0; i < 7; i++) {
        int length = snprintf(
            include_paths[i],
            sizeof(include_paths[i]),
            "-I%s%s",
            project_root,
            include_directories[i]
        );
        if (length < 0 || (size_t)length >= sizeof(include_paths[i])) {
            fprintf(stderr, "include path is too long\n");
            return EXIT_FAILURE;
        }
        clang_args[i] = include_paths[i];
    }
    clang_args[7] = "-pthread";
    clang_args[8] = "-std=gnu11";

    printf("Analyzing C sources only; assembly and tests are excluded.\n");
    analyze_project(
        project_root,
        argv[2],
        "clang",
        FRONTEND_CLANG,
        clang_args,
        (int)(sizeof(clang_args) / sizeof(clang_args[0]))
    );
#ifdef IMUS_NO_TREESITTER
    printf("Tree-sitter libraries not installed on this host; exported Clang project graphs.\n");
#else
    analyze_project(
        project_root,
        argv[2],
        "treesitter",
        FRONTEND_TREE_SITTER,
        clang_args,
        (int)(sizeof(clang_args) / sizeof(clang_args[0]))
    );
#endif
    return EXIT_SUCCESS;
}
