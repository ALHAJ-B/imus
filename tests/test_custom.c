#include "ir_ingestion.h"
#include "cfg/cfg.h"
#include "dfg/dfg.h"
#include "export/analysis_json.h"
#include "pdg.h"
#include "pdg_json.h"

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* Directories we want the parser to ignore globally by default */
static const char* const default_excluded_directories[] = {
    "build",
    "build-lima",
    "CMakeFiles",
    "cmake-build-debug",
    "cmake-build-release",
    "experiments",
    "tests",
    "venv",
    "node_modules",
    "third_party",
    "vendor"
};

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

static void export_function_graphs(
    const IR* ir,
    const CFGTable* cfgs,
    const DFGTable* dfgs,
    const char* output_directory,
    const char* frontend_name,
    EntityID function_id
) {
    const IREntity* entity = ir_get_entity_const(ir, function_id);
    const char* function_name = (entity != NULL && entity->name != NULL) ? entity->name : "unknown";

    const CFG* cfg = cfg_table_get_for_function(cfgs, function_id);
    const DFG* dfg = dfg_table_get_for_function(dfgs, function_id);
    if (cfg == NULL || dfg == NULL) {
        return;
    }

    PDG* pdg = pdg_build_function(ir, cfg, dfg);
    if (pdg == NULL || pdg_validate(pdg, ir, cfg, dfg, NULL) != 0) {
        if (pdg) pdg_destroy(pdg);
        return;
    }

    size_t data_edges = 0;
    size_t control_edges = 0;
    for (size_t i = 0; i < pdg->edge_count; i++) {
        if (pdg->edges[i].kind == PDG_EDGE_DATA_FLOW) data_edges++;
        if (pdg->edges[i].kind == PDG_EDGE_CONTROL_DEP) control_edges++;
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
        fprintf(stderr, "output path is too long for function '%s'\n", function_name);
        pdg_destroy(pdg);
        return;
    }

    FILE* output = fopen(output_path, "w");
    if (output == NULL) {
        fprintf(stderr, "could not export analysis graphs to '%s'\n", output_path);
        pdg_destroy(pdg);
        return;
    }

    int write_result = analysis_graphs_write_json(output, ir, cfg, dfg, pdg);
    int close_result = fclose(output);
    if (write_result != 0 || close_result != 0) {
        fprintf(stderr, "failed writing JSON for '%s' to '%s'\n", function_name, output_path);
    } else {
        printf(
            "  Graphs %-20s CFG=%zu DFG=%zu PDG=%zu data=%zu control=%zu -> %s\n",
            function_name,
            cfg->block_count,
            dfg->node_count,
            pdg->node_count,
            data_edges,
            control_edges,
            output_path
        );
    }

    pdg_destroy(pdg);
}

static int analyze_project(
    const char* project_root,
    const char* output_directory,
    const char* frontend_name,
    FrontendKind frontend,
    const char* const* clang_args,
    int clang_arg_count,
    const char* const* excluded_dirs,
    size_t excluded_dir_count,
    bool strict_mode
) {
    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    if (ir == NULL || tus == NULL) {
        fprintf(stderr, "could not create IR/TUTable\n");
        if (tus) tu_table_destroy(tus);
        if (ir) ir_destroy(ir);
        return -1;
    }

    IRIngestionConfig config = ir_ingestion_default_config(frontend);
    config.tu_table = tus;
    config.clang_args = clang_args;
    config.num_clang_args = clang_arg_count;
    config.excluded_directory_names = excluded_dirs;
    config.excluded_directory_count = excluded_dir_count;

    IRIngestionReport report = {0};
    int ingested = ir_ingest_directory_report(ir, project_root, &config, &report);

    if (report.discovered_files == 0) {
        fprintf(
            stderr,
            "%s: no .c or .h files discovered under '%s'\n",
            frontend_name,
            project_root
        );
        tu_table_destroy(tus);
        ir_destroy(ir);
        return -1;
    }

    if (report.ingested_files == 0) {
        fprintf(
            stderr,
            "%s: 0/%zu files ingested (failed=%zu). Check compiler flags / missing headers above.\n",
            frontend_name,
            report.discovered_files,
            report.failed_files
        );
        tu_table_destroy(tus);
        ir_destroy(ir);
        return -1;
    }

    bool is_complete = (ingested >= 0 &&
                        report.complete &&
                        report.failed_files == 0 &&
                        report.discovered_files == report.ingested_files);

    if (!is_complete) {
        if (strict_mode) {
            fprintf(
                stderr,
                "%s: incomplete ingestion in strict mode (discovered=%zu ingested=%zu failed=%zu)\n",
                frontend_name,
                report.discovered_files,
                report.ingested_files,
                report.failed_files
            );
            tu_table_destroy(tus);
            ir_destroy(ir);
            return -1;
        }
        fprintf(
            stderr,
            "WARNING [%s]: partial ingestion (discovered=%zu ingested=%zu failed=%zu) — "
            "exporting intraprocedural graphs without cross-file reconciliation\n",
            frontend_name,
            report.discovered_files,
            report.ingested_files,
            report.failed_files
        );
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

    printf(
        "%s: files=%zu/%zu (%s) functions=%zu internal=%zu cross-file=%zu "
        "resolved-calls=%zu unresolved-calls=%zu types=%zu\n",
        frontend_name,
        report.ingested_files,
        report.discovered_files,
        is_complete ? "complete" : "partial",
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
        if (cfgs) cfg_table_destroy(cfgs);
        if (dfgs) dfg_table_destroy(dfgs);
        tu_table_destroy(tus);
        ir_destroy(ir);
        return -1;
    }

    int cfg_count = 0;
    int dfg_count = 0;
    if (functions > 0) {
        cfg_count = cfg_table_build_from_ir(cfgs, ir);
        dfg_count = dfg_table_build_from_ir(dfgs, ir, cfgs);
        if (cfg_count < 0 || dfg_count < 0 ||
            (size_t)cfg_count != cfg_table_count(cfgs) ||
            (size_t)dfg_count != dfg_table_count(dfgs)) {
            fprintf(stderr, "%s: CFG/DFG construction failed\n", frontend_name);
            cfg_table_destroy(cfgs);
            dfg_table_destroy(dfgs);
            tu_table_destroy(tus);
            ir_destroy(ir);
            return -1;
        }
    }
    printf("  CFGs=%d DFGs=%d includes=%zu\n",
           cfg_count,
           dfg_count,
           file_include_table_count(ir_get_include_table_const(ir)));

    if (functions > 0) {
        printf("  Exporting individual function graphs...\n");
        for (EntityID eid = 1; eid <= ir_entity_count(ir); eid++) {
            const IREntity* e = ir_get_entity_const(ir, eid);
            if (e != NULL && e->type == IR_TYPE_FUNCTION_DEF && e->name != NULL) {
                export_function_graphs(ir, cfgs, dfgs, output_directory, frontend_name, eid);
            }
        }
    }

    /* Build PDGs for all functions and export multi-level two-tier project index */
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
    export_opts.analysis_level = functions > 0 ? "L3" : "L0";
    export_opts.symbols_reconciled = is_complete;
    export_opts.calls_resolved = is_complete;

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
        return -1;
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
    return 0;
}

static bool has_std_flag(const char* const* args, int count) {
    for (int i = 0; i < count; i++) {
        if (args[i] != NULL && strncmp(args[i], "-std=", 5) == 0) {
            return true;
        }
    }
    return false;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(
            stderr,
            "usage: %s <project_root> <output_directory> [--strict] [--exclude-dir=<name>...] [clang_args...]\n",
            argv[0]
        );
        fprintf(stderr, "example: %s ../my_project ./output -I../my_project/include\n", argv[0]);
        return EXIT_FAILURE;
    }

    const char* project_root = argv[1];
    const char* output_directory = argv[2];

    struct stat dir_st;
    if (stat(project_root, &dir_st) != 0) {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd)) == NULL) {
            strcpy(cwd, "<unknown>");
        }
        fprintf(
            stderr,
            "error: cannot access project directory '%s' (cwd: %s): %s\n",
            project_root,
            cwd,
            strerror(errno)
        );
        if (strncmp(project_root, "/Users/", 7) == 0) {
            fprintf(
                stderr,
                "hint: '/Users/...' is a macOS host path. Inside an Alpine/Linux VM, "
                "ensure the host directory is mounted into the VM and pass the guest mount path.\n"
            );
        } else if (project_root[0] == '~') {
            fprintf(
                stderr,
                "hint: '~' was not expanded by the shell (avoid quoting '~' or pass an explicit path).\n"
            );
        }
        return EXIT_FAILURE;
    }
    if (!S_ISDIR(dir_st.st_mode)) {
        fprintf(stderr, "error: '%s' is not a directory\n", project_root);
        return EXIT_FAILURE;
    }

    size_t base_excl_count =
        sizeof(default_excluded_directories) / sizeof(default_excluded_directories[0]);
    const char** excluded_dirs =
        (const char**)malloc((base_excl_count + (size_t)argc) * sizeof(*excluded_dirs));
    const char** clang_args =
        (const char**)malloc(((size_t)argc + 6) * sizeof(*clang_args));
    if (excluded_dirs == NULL || clang_args == NULL) {
        fprintf(stderr, "failed to allocate configuration arrays\n");
        free((void*)excluded_dirs);
        free((void*)clang_args);
        return EXIT_FAILURE;
    }

    size_t excl_count = 0;
    for (size_t i = 0; i < base_excl_count; i++) {
        excluded_dirs[excl_count++] = default_excluded_directories[i];
    }

    bool strict_mode = false;
    int clang_arg_count = 0;
    for (int i = 3; i < argc; i++) {
        const char* arg = argv[i];
        if (strcmp(arg, "--strict") == 0) {
            strict_mode = true;
        } else if (strncmp(arg, "--exclude-dir=", 14) == 0 && arg[14] != '\0') {
            excluded_dirs[excl_count++] = arg + 14;
        } else {
            clang_args[clang_arg_count++] = arg;
        }
    }

    /* Append POSIX/GNU feature test macros (essential for musl/Alpine & Linux IPC/scheduler APIs) */
    clang_args[clang_arg_count++] = "-D_GNU_SOURCE";
    clang_args[clang_arg_count++] = "-D_DEFAULT_SOURCE";
    clang_args[clang_arg_count++] = "-pthread";
    if (!has_std_flag(clang_args, clang_arg_count)) {
        clang_args[clang_arg_count++] = "-std=gnu11";
    }

    printf("Analyzing C project at '%s'...\n", project_root);
    int clang_rc = analyze_project(
        project_root,
        output_directory,
        "clang",
        FRONTEND_CLANG,
        clang_args,
        clang_arg_count,
        excluded_dirs,
        excl_count,
        strict_mode
    );

    int ts_rc = 0;
#ifdef IMUS_NO_TREESITTER
    printf("Tree-sitter libraries not installed on this host; exported Clang project graphs.\n");
#else
    ts_rc = analyze_project(
        project_root,
        output_directory,
        "treesitter",
        FRONTEND_TREE_SITTER,
        clang_args,
        clang_arg_count,
        excluded_dirs,
        excl_count,
        strict_mode
    );
#endif

    free((void*)excluded_dirs);
    free((void*)clang_args);

    if (strict_mode) {
        return (clang_rc == 0 && ts_rc == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    /* In default exploratory mode, succeed if Clang (or Tree-sitter) produced project graphs */
    if (clang_rc != 0 && ts_rc != 0) {
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
