#include "../../include/ir_ingestion.h"
#include "../../include/ir.h"
#include "../../include/frontend.h"

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>
#include <string.h>
#include <stdbool.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef struct {
    char* path;
    RepoID repo_id;
} IngestionFileEntry;

typedef struct {
    IngestionFileEntry* entries;
    size_t count;
    size_t capacity;
} IngestionFileList;

static bool dir_has_git_marker(const char* dir_path) {
    if (dir_path == NULL || dir_path[0] == '\0') {
        return false;
    }
    char git_path[PATH_MAX];
    int n = snprintf(git_path, sizeof(git_path), "%s/.git", dir_path);
    if (n < 0 || (size_t)n >= sizeof(git_path)) {
        return false;
    }
    struct stat st;
    return lstat(git_path, &st) == 0;
}

static bool is_header_file(const char* filename) {
    if (filename == NULL) {
        return false;
    }
    size_t length = strlen(filename);
    return length >= 3 && strcmp(filename + length - 2, ".h") == 0;
}

static bool is_c_source_file(const char* filename) {
    if (filename == NULL) {
        return false;
    }
    size_t length = strlen(filename);
    return length >= 3 && strcmp(filename + length - 2, ".c") == 0;
}

static bool is_c_or_h_file(const char* filename) {
    return is_header_file(filename) || is_c_source_file(filename);
}

static void file_list_destroy(IngestionFileList* list) {
    if (list == NULL) {
        return;
    }
    for (size_t i = 0; i < list->count; i++) {
        free(list->entries[i].path);
    }
    free(list->entries);
    list->entries = NULL;
    list->count = 0;
    list->capacity = 0;
}

static int file_list_append(IngestionFileList* list, const char* path, RepoID repo_id) {
    if (list->count == list->capacity) {
        size_t new_cap = list->capacity == 0 ? 16 : list->capacity * 2;
        IngestionFileEntry* grown = (IngestionFileEntry*)realloc(
            list->entries,
            new_cap * sizeof(*grown)
        );
        if (grown == NULL) {
            return -1;
        }
        list->entries = grown;
        list->capacity = new_cap;
    }

    char* copy = strdup(path);
    if (copy == NULL) {
        return -1;
    }

    list->entries[list->count].path = copy;
    list->entries[list->count].repo_id = repo_id != IR_INVALID_REPO_ID ? repo_id : IR_DEFAULT_REPO_ID;
    list->count++;
    return 0;
}

static int compare_ingestion_entries(const void* a, const void* b) {
    const IngestionFileEntry* entry_a = (const IngestionFileEntry*)a;
    const IngestionFileEntry* entry_b = (const IngestionFileEntry*)b;
    const char* path_a = entry_a->path;
    const char* path_b = entry_b->path;

    bool header_a = is_header_file(path_a);
    bool header_b = is_header_file(path_b);
    if (header_a != header_b) {
        return header_a ? -1 : 1; /* Always ingest .h headers before .c sources */
    }

    return strcmp(path_a, path_b);
}

static bool is_excluded_directory(
    const char* name,
    const IRIngestionConfig* config
) {
    for (size_t i = 0; i < config->excluded_directory_count; i++) {
        if (strcmp(name, config->excluded_directory_names[i]) == 0) {
            return true;
        }
    }
    return false;
}

static int collect_project_files(
    const char* dir_path,
    const IRIngestionConfig* config,
    RepoID current_repo_id,
    RepoID* next_repo_id,
    IngestionFileList* out_files
) {
    DIR* directory = opendir(dir_path);
    if (!directory) {
        perror(dir_path);
        return -1;
    }

    while (1) {
        errno = 0;
        struct dirent* entry = readdir(directory);
        if (entry == NULL) {
            if (errno != 0) {
                perror("readdir");
                closedir(directory);
                return -1;
            }
            break;
        }

        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0 ||
            entry->d_name[0] == '.') {
            continue;
        }

        char full_path[PATH_MAX];
        int ret = snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, entry->d_name);
        if (ret < 0 || (size_t)ret >= sizeof(full_path)) {
            fprintf(stderr, "ingestion: path is too long: %s/%s\n", dir_path, entry->d_name);
            closedir(directory);
            return -1;
        }

        struct stat st;
        if (lstat(full_path, &st) != 0) {
            perror(full_path);
            closedir(directory);
            return -1;
        }

        /* Skip directory symlinks to prevent infinite recursion on symlink cycles;
         * allow symlinks pointing directly to regular .c/.h files. Ignore non-C/H
         * symlinks and warn-skip broken symlinks (e.g. host absolute symlinks inside a VM). */
        if (S_ISLNK(st.st_mode)) {
            if (!is_c_or_h_file(entry->d_name)) {
                continue;
            }
            struct stat target_st;
            if (stat(full_path, &target_st) != 0) {
                if (errno == ENOENT || errno == ELOOP) {
                    fprintf(
                        stderr,
                        "ingestion: skipping broken symlink '%s': %s\n",
                        full_path,
                        strerror(errno)
                    );
                    continue;
                }
                perror(full_path);
                closedir(directory);
                return -1;
            }
            if (S_ISREG(target_st.st_mode)) {
                if (file_list_append(out_files, full_path, current_repo_id) != 0) {
                    closedir(directory);
                    return -1;
                }
            }
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            if (!is_excluded_directory(entry->d_name, config)) {
                RepoID child_repo_id = current_repo_id;
                if (dir_has_git_marker(full_path)) {
                    child_repo_id = (*next_repo_id)++;
                }
                if (collect_project_files(full_path, config, child_repo_id, next_repo_id, out_files) != 0) {
                    closedir(directory);
                    return -1;
                }
            }
        } else if (S_ISREG(st.st_mode) && is_c_or_h_file(entry->d_name)) {
            if (file_list_append(out_files, full_path, current_repo_id) != 0) {
                closedir(directory);
                return -1;
            }
        }
    }

    closedir(directory);
    return 0;
}

IRIngestionConfig ir_ingestion_default_config(FrontendKind frontend) {
    IRIngestionConfig cfg = {
        .frontend = frontend,
        .auto_reconcile = true,
        .auto_resolve_calls = true,
        .allow_partial_reconcile = false,
        .fallback_to_treesitter = false,
        .reconcile_config = ir_reconcile_default_config(),
        .clang_args = NULL,
        .num_clang_args = 0,
        .tu_table = NULL,
        .excluded_directory_names = NULL,
        .excluded_directory_count = 0
    };
    return cfg;
}

int ir_ingest_directory_report(
    IR* ir,
    const char* project_root,
    const IRIngestionConfig* config,
    IRIngestionReport* report
) {
    if (report != NULL) {
        *report = (IRIngestionReport){0};
    }
    if (ir == NULL || project_root == NULL || config == NULL) {
        return -1;
    }
    if (config->frontend != FRONTEND_CLANG && config->frontend != FRONTEND_TREE_SITTER) {
        return -1;
    }
    if (config->num_clang_args < 0 ||
        (config->num_clang_args > 0 && config->clang_args == NULL) ||
        (config->excluded_directory_count > 0 &&
            config->excluded_directory_names == NULL)) {
        return -1;
    }
    for (size_t i = 0; i < config->excluded_directory_count; i++) {
        if (config->excluded_directory_names[i] == NULL) {
            return -1;
        }
    }

    /* Stage 1: Discover all candidate files and order .h headers before .c sources */
    IngestionFileList files = {0};
    RepoID next_repo_id = IR_DEFAULT_REPO_ID + 1;
    if (collect_project_files(project_root, config, IR_DEFAULT_REPO_ID, &next_repo_id, &files) != 0) {
        if (report != NULL) {
            report->discovered_files = files.count;
            report->failed_files = 1;
        }
        file_list_destroy(&files);
        return -1;
    }
    if (report != NULL) {
        report->discovered_files = files.count;
    }

    if (files.count > 1) {
        qsort(files.entries, files.count, sizeof(*files.entries), compare_ingestion_entries);
    }

    /* Prepare TUTable (external if supplied, temporary internal if automatic passes need TU tracking) */
    TUTable* owned_tus = NULL;
    TUTable* active_tus = config->tu_table;
    if (active_tus == NULL) {
        owned_tus = tu_table_create();
        if (owned_tus == NULL) {
            file_list_destroy(&files);
            return -1;
        }
        active_tus = owned_tus;
    }

    IRProvenance provenance = config->frontend == FRONTEND_CLANG
        ? IR_PROV_CLANG
        : IR_PROV_TREE_SITTER;

    /* Stage 2: Parse project files into IR (interning TypeIDs & enriching linkage) and record TU memberships */
    size_t files_ingested = 0;
    size_t files_failed = 0;
    size_t fallback_files = 0;

    if (config->frontend == FRONTEND_CLANG && files.count > 0) {
        FileID* fids = (FileID*)calloc(files.count, sizeof(FileID));
        const char** file_paths = (const char**)calloc(files.count, sizeof(const char*));
        ClangBatchFileReport* reports = (ClangBatchFileReport*)calloc(files.count, sizeof(ClangBatchFileReport));
        if (fids == NULL || file_paths == NULL || reports == NULL) {
            free(fids);
            free(file_paths);
            free(reports);
            tu_table_destroy(owned_tus);
            file_list_destroy(&files);
            return -1;
        }
        for (size_t i = 0; i < files.count; i++) {
            file_paths[i] = files.entries[i].path;
            fids[i] = ir_register_file(ir, files.entries[i].path);
            if (fids[i] == IR_INVALID_FILE_ID) {
                fprintf(stderr, "ingestion: could not register '%s'\n", files.entries[i].path);
            } else {
                (void)ir_set_file_repo_id(ir, fids[i], files.entries[i].repo_id);
            }
        }

        ClangBatchTimings batch_timings = {0};
        int batch_rc = parse_c_clang_batch(
            ir,
            active_tus,
            fids,
            file_paths,
            files.count,
            config->clang_args,
            config->num_clang_args,
            0,
            reports,
            &batch_timings
        );

        if (batch_rc != 0) {
            files_failed = files.count;
        } else {
            for (size_t i = 0; i < files.count; i++) {
                if (reports[i].ok) {
                    files_ingested++;
                    continue;
                }

                bool recovered = false;
                if (config->fallback_to_treesitter && fids[i] != IR_INVALID_FILE_ID) {
#ifndef IMUS_NO_TREESITTER
                    fprintf(
                        stderr,
                        "ingestion: Clang failed for '%s'; falling back to Tree-sitter (syntax-only)\n",
                        files.entries[i].path
                    );
                    size_t entities_before = ir_entity_count(ir);
                    int ts_rc = parse_c_treesitter_file(ir, fids[i], files.entries[i].path);
                    size_t entities_after = ir_entity_count(ir);
                    bool ts_ok = (ts_rc == 0);
                    bool found_ts_tu = false;
                    IRStatus ts_tu_status = IR_STATUS_ERROR_NODE;
                    for (EntityID eid = (EntityID)(entities_before + 1);
                         ts_ok && eid <= entities_after;
                         eid++) {
                        const IREntity* ent = ir_get_entity_const(ir, eid);
                        if (ent != NULL &&
                            ent->type == IR_TYPE_TRANSLATION_UNIT &&
                            ent->source_range.file_id == fids[i]) {
                            found_ts_tu = true;
                            ts_tu_status = ent->status;
                            if (ent->status != IR_STATUS_VALID && ent->status != IR_STATUS_PARTIAL) {
                                ts_ok = false;
                            }
                        }
                    }
                    /*
                     * Accept IR_STATUS_PARTIAL on Clang -> Tree-sitter fallback when
                     * Tree-sitter extracted real declarations beyond the TU root (common
                     * for macro-heavy C files like SQLite/curl without build headers).
                     */
                    if (ts_tu_status == IR_STATUS_PARTIAL && entities_after <= entities_before + 1) {
                        ts_ok = false;
                    }
                    if (ts_ok && found_ts_tu) {
                        if (active_tus != NULL && is_c_source_file(files.entries[i].path)) {
                            TranslationUnitID tu_id = tu_table_register(
                                active_tus,
                                fids[i],
                                IR_PROV_TREE_SITTER,
                                NULL,
                                0
                            );
                            if (tu_id != TU_INVALID_ID) {
                                for (EntityID eid = (EntityID)(entities_before + 1);
                                     eid <= entities_after;
                                     eid++) {
                                    if (ir_get_entity_const(ir, eid) != NULL) {
                                        (void)tu_table_add_entity(active_tus, tu_id, eid);
                                    }
                                }
                            }
                        }
                        recovered = true;
                        fallback_files++;
                        files_ingested++;
                    }
#endif
                }

                if (!recovered) {
                    fprintf(
                        stderr,
                        "ingestion: incomplete or failed parse for '%s'\n",
                        files.entries[i].path
                    );
                    files_failed++;
                }
            }
        }

        free(reports);
        free(file_paths);
        free(fids);
    } else {
        for (size_t i = 0; i < files.count; i++) {
            const char* full_path = files.entries[i].path;
            FileID fid = ir_register_file(ir, full_path);
            if (fid == IR_INVALID_FILE_ID) {
                fprintf(stderr, "ingestion: could not register '%s'\n", full_path);
                files_failed++;
                continue;
            }
            (void)ir_set_file_repo_id(ir, fid, files.entries[i].repo_id);

            size_t entities_before = ir_entity_count(ir);
            int parse_res = -1;
#ifdef IMUS_NO_TREESITTER
            fprintf(stderr, "ingestion: Tree-sitter frontend is not enabled in this build\n");
            parse_res = -1;
#else
            parse_res = parse_c_treesitter_file(ir, fid, full_path);
#endif

            size_t entities_after = ir_entity_count(ir);
            bool file_complete = parse_res == 0;
            bool found_translation_unit = false;
            for (EntityID eid = (EntityID)(entities_before + 1);
                 file_complete && eid <= entities_after;
                 eid++) {
                const IREntity* entity = ir_get_entity_const(ir, eid);
                if (entity != NULL &&
                    entity->type == IR_TYPE_TRANSLATION_UNIT &&
                    entity->source_range.file_id == fid) {
                    found_translation_unit = true;
                    if (entity->status != IR_STATUS_VALID) {
                        file_complete = false;
                    }
                }
            }
            if (!found_translation_unit) {
                file_complete = false;
            }

            if (file_complete && active_tus != NULL && is_c_source_file(full_path)) {
                TranslationUnitID tu_id = tu_table_register(
                    active_tus,
                    fid,
                    provenance,
                    config->clang_args,
                    config->num_clang_args > 0 ? (size_t)config->num_clang_args : 0
                );
                if (tu_id == TU_INVALID_ID) {
                    file_complete = false;
                } else {
                    for (EntityID eid = (EntityID)(entities_before + 1);
                         eid <= entities_after;
                         eid++) {
                        if (ir_get_entity_const(ir, eid) != NULL &&
                            tu_table_add_entity(active_tus, tu_id, eid) != 0) {
                            file_complete = false;
                            break;
                        }
                    }
                }
            }

            if (file_complete) {
                files_ingested++;
            } else {
                fprintf(
                    stderr,
                    "ingestion: incomplete or failed parse for '%s'\n",
                    full_path
                );
                files_failed++;
            }
        }
    }

    if (report != NULL) {
        report->ingested_files = files_ingested;
        report->failed_files = files_failed;
        report->fallback_files = fallback_files;
        report->input_complete = files_failed == 0;
    }

    /* Resolve syntactic #include targets across all discovered project FileIDs */
    if (file_include_table_resolve(
            ir_get_include_table(ir),
            ir,
            project_root,
            config->clang_args,
            config->num_clang_args) < 0) {
        tu_table_destroy(owned_tus);
        file_list_destroy(&files);
        return -1;
    }

    /* Never reconcile symbols or calls against a partial project unless explicitly opted in. */
    if (files_failed != 0 && !config->allow_partial_reconcile) {
        tu_table_destroy(owned_tus);
        file_list_destroy(&files);
        return -1;
    }

    /* Stage 3: Automatic cross-file symbol reconciliation */
    bool postprocessing_complete = true;
    if (config->auto_reconcile && files_ingested > 0) {
        if (ir_reconcile_symbols_ex(ir, active_tus, &config->reconcile_config) < 0) {
            postprocessing_complete = false;
        }
    }

    /* Stage 4: Post-reconciliation call-site & lexical reference resolution */
    if (postprocessing_complete && config->auto_resolve_calls && files_ingested > 0) {
        if (ir_resolve_calls(ir, active_tus) < 0) {
            postprocessing_complete = false;
        }
    }
    if (postprocessing_complete && config->auto_reconcile && files_ingested > 0) {
        if (ir_resolve_references(ir, active_tus) < 0) {
            postprocessing_complete = false;
        }
    }

    tu_table_destroy(owned_tus);
    file_list_destroy(&files);
    if (report != NULL) {
        report->postprocessing_complete = postprocessing_complete;
        report->complete = (files_failed == 0 && postprocessing_complete);
    }
    return (files_failed == 0 && postprocessing_complete) ? (int)files_ingested : -1;
}

int ir_ingest_directory_ex(
    IR* ir,
    const char* project_root,
    const IRIngestionConfig* config
) {
    return ir_ingest_directory_report(ir, project_root, config, NULL);
}

int ir_ingest_directory(IR* ir, const char* project_root, FrontendKind frontend) {
    IRIngestionConfig cfg = ir_ingestion_default_config(frontend);
    return ir_ingest_directory_ex(ir, project_root, &cfg);
}
