#include "ir_ingestion.h"
#include "ir.h"
#include "frontend.h"

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>
#include <string.h>
#include <stdbool.h>

typedef struct {
    char** paths;
    size_t count;
    size_t capacity;
} IngestionFileList;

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
        free(list->paths[i]);
    }
    free(list->paths);
    list->paths = NULL;
    list->count = 0;
    list->capacity = 0;
}

static int file_list_append(IngestionFileList* list, const char* path) {
    if (list->count == list->capacity) {
        size_t new_cap = list->capacity == 0 ? 16 : list->capacity * 2;
        char** grown = (char**)realloc(list->paths, new_cap * sizeof(*grown));
        if (grown == NULL) {
            return -1;
        }
        list->paths = grown;
        list->capacity = new_cap;
    }

    char* copy = strdup(path);
    if (copy == NULL) {
        return -1;
    }

    list->paths[list->count++] = copy;
    return 0;
}

static int compare_ingestion_paths(const void* a, const void* b) {
    const char* path_a = *(const char* const*)a;
    const char* path_b = *(const char* const*)b;

    bool header_a = is_header_file(path_a);
    bool header_b = is_header_file(path_b);
    if (header_a != header_b) {
        return header_a ? -1 : 1; /* Always ingest .h headers before .c sources */
    }

    return strcmp(path_a, path_b);
}

static int collect_project_files(
    const char* dir_path,
    bool is_root,
    IngestionFileList* out_files
) {
    DIR* directory = opendir(dir_path);
    if (!directory) {
        if (is_root) {
            perror("opendir");
        }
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

        char full_path[1024];
        int ret = snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, entry->d_name);
        if (ret < 0 || (size_t)ret >= sizeof(full_path)) {
            continue;
        }

        struct stat st;
        if (stat(full_path, &st) != 0) {
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            /* Subdirectory open errors are ignored symmetrically with previous behavior */
            (void)collect_project_files(full_path, false, out_files);
        } else if (S_ISREG(st.st_mode) && is_c_or_h_file(entry->d_name)) {
            if (file_list_append(out_files, full_path) != 0) {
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
        .reconcile_config = ir_reconcile_default_config(),
        .clang_args = NULL,
        .num_clang_args = 0,
        .tu_table = NULL
    };
    return cfg;
}

int ir_ingest_directory_ex(
    IR* ir,
    const char* project_root,
    const IRIngestionConfig* config
) {
    if (ir == NULL || project_root == NULL || config == NULL) {
        return -1;
    }
    if (config->frontend != FRONTEND_CLANG && config->frontend != FRONTEND_TREE_SITTER) {
        return -1;
    }
    if (config->num_clang_args < 0 ||
        (config->num_clang_args > 0 && config->clang_args == NULL)) {
        return -1;
    }

    /* Stage 1: Discover all candidate files and order .h headers before .c sources */
    IngestionFileList files = {0};
    if (collect_project_files(project_root, true, &files) != 0) {
        file_list_destroy(&files);
        return -1;
    }

    if (files.count > 1) {
        qsort(files.paths, files.count, sizeof(*files.paths), compare_ingestion_paths);
    }

    /* Prepare TUTable (external if supplied, temporary internal if automatic passes need TU tracking) */
    TUTable* owned_tus = NULL;
    TUTable* active_tus = config->tu_table;
    if (active_tus == NULL && (config->auto_reconcile || config->auto_resolve_calls)) {
        owned_tus = tu_table_create();
        active_tus = owned_tus;
    }

    IRProvenance provenance = config->frontend == FRONTEND_CLANG
        ? IR_PROV_CLANG
        : IR_PROV_TREE_SITTER;

    /* Stage 2: Parse each file into IR (interning TypeIDs & enriching linkage) and record TU memberships */
    int files_ingested = 0;
    for (size_t i = 0; i < files.count; i++) {
        const char* full_path = files.paths[i];
        FileID fid = ir_register_file(ir, full_path);
        if (fid == IR_INVALID_FILE_ID) {
            continue;
        }

        size_t entities_before = ir_entity_count(ir);
        int parse_res = -1;
        if (config->frontend == FRONTEND_CLANG) {
            parse_res = parse_c_clang(
                ir,
                fid,
                full_path,
                config->clang_args,
                config->num_clang_args
            );
        } else {
            parse_res = parse_c_treesitter_file(ir, fid, full_path);
        }

        if (parse_res == 0) {
            files_ingested++;

            if (active_tus != NULL && is_c_source_file(full_path)) {
                TranslationUnitID tu_id = tu_table_register(
                    active_tus,
                    fid,
                    provenance,
                    config->clang_args,
                    config->num_clang_args > 0 ? (size_t)config->num_clang_args : 0
                );
                if (tu_id != TU_INVALID_ID) {
                    size_t entities_after = ir_entity_count(ir);
                    for (EntityID eid = (EntityID)(entities_before + 1); eid <= entities_after; eid++) {
                        if (ir_get_entity_const(ir, eid) != NULL) {
                            (void)tu_table_add_entity(active_tus, tu_id, eid);
                        }
                    }
                }
            }
        }
    }

    /* Stage 3: Automatic cross-file symbol reconciliation */
    if (config->auto_reconcile && files_ingested > 0) {
        if (ir_reconcile_symbols_ex(ir, active_tus, &config->reconcile_config) < 0) {
            tu_table_destroy(owned_tus);
            file_list_destroy(&files);
            return -1;
        }
    }

    /* Stage 4: Post-reconciliation call-site resolution */
    if (config->auto_resolve_calls && files_ingested > 0) {
        if (ir_resolve_calls(ir, active_tus) < 0) {
            tu_table_destroy(owned_tus);
            file_list_destroy(&files);
            return -1;
        }
    }

    tu_table_destroy(owned_tus);
    file_list_destroy(&files);
    return files_ingested;
}

int ir_ingest_directory(IR* ir, const char* project_root, FrontendKind frontend) {
    IRIngestionConfig cfg = ir_ingestion_default_config(frontend);
    return ir_ingest_directory_ex(ir, project_root, &cfg);
}
