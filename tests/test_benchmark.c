#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif

#include "ir.h"
#include "frontend.h"
#include "ir_reconcile.h"
#include "ir_ingestion.h"
#include "cfg/cfg.h"
#include "dfg/dfg.h"
#include "export/analysis_json.h"
#include "pdg.h"
#include "pdg_json.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <libproc.h>
#include <sys/sysctl.h>
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* ============================================================================
 * Cross-Platform High-Resolution Timers, Memory & Host Hardware Detection
 * ============================================================================ */

static uint64_t bench_wall_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint64_t bench_cpu_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

typedef struct {
    uint64_t rss_bytes;
    uint64_t footprint_bytes;
    uint64_t peak_bytes;
} BenchMemSample;

static BenchMemSample bench_sample_memory(void) {
    BenchMemSample m = {0, 0, 0};

#if defined(__APPLE__)
    struct rusage_info_v4 ri;
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t*)&ri) == 0) {
        m.rss_bytes = ri.ri_resident_size;
        m.footprint_bytes = ri.ri_phys_footprint;
        m.peak_bytes = ri.ri_lifetime_max_phys_footprint;
        return m;
    }
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
        m.rss_bytes = (uint64_t)ru.ru_maxrss;
        m.footprint_bytes = m.rss_bytes;
        m.peak_bytes = m.rss_bytes;
    }
#elif defined(__linux__)
    FILE* fp = fopen("/proc/self/status", "r");
    if (fp != NULL) {
        char line[256];
        while (fgets(line, sizeof(line), fp) != NULL) {
            unsigned long long kb = 0;
            if (strncmp(line, "VmRSS:", 6) == 0 && sscanf(line + 6, "%llu", &kb) == 1) {
                m.rss_bytes = (uint64_t)kb * 1024ULL;
                m.footprint_bytes = m.rss_bytes;
            } else if (strncmp(line, "VmHWM:", 6) == 0 && sscanf(line + 6, "%llu", &kb) == 1) {
                m.peak_bytes = (uint64_t)kb * 1024ULL;
            }
        }
        fclose(fp);
    }
    if (m.peak_bytes == 0) {
        struct rusage ru;
        if (getrusage(RUSAGE_SELF, &ru) == 0) {
            m.peak_bytes = (uint64_t)ru.ru_maxrss * 1024ULL;
            if (m.rss_bytes == 0) {
                m.rss_bytes = m.peak_bytes;
                m.footprint_bytes = m.peak_bytes;
            }
        }
    }
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
        m.peak_bytes = (uint64_t)ru.ru_maxrss * 1024ULL;
        m.rss_bytes = m.peak_bytes;
        m.footprint_bytes = m.peak_bytes;
    }
#endif
    return m;
}

typedef struct {
    char os_name[128];
    char os_release[128];
    char arch[128];
    char cpu_model[256];
    long logical_cpus;
    uint64_t ram_bytes;
} HostInfo;

static void detect_host_info(HostInfo* out) {
    memset(out, 0, sizeof(*out));
    struct utsname uts;
    if (uname(&uts) == 0) {
        snprintf(out->os_name, sizeof(out->os_name), "%s", uts.sysname);
        snprintf(out->os_release, sizeof(out->os_release), "%s", uts.release);
        snprintf(out->arch, sizeof(out->arch), "%s", uts.machine);
    } else {
        snprintf(out->os_name, sizeof(out->os_name), "unknown");
        snprintf(out->os_release, sizeof(out->os_release), "unknown");
        snprintf(out->arch, sizeof(out->arch), "unknown");
    }

    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    out->logical_cpus = ncpu > 0 ? ncpu : 1;
    snprintf(out->cpu_model, sizeof(out->cpu_model), "%s", out->arch);

#if defined(__APPLE__)
    size_t len = sizeof(out->cpu_model);
    if (sysctlbyname("machdep.cpu.brand_string", out->cpu_model, &len, NULL, 0) != 0) {
        snprintf(out->cpu_model, sizeof(out->cpu_model), "Apple Silicon / %s", out->arch);
    }
    uint64_t mem = 0;
    size_t mlen = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &mlen, NULL, 0) == 0) {
        out->ram_bytes = mem;
    }
#elif defined(__linux__)
    FILE* cpu_fp = fopen("/proc/cpuinfo", "r");
    if (cpu_fp != NULL) {
        char line[256];
        while (fgets(line, sizeof(line), cpu_fp) != NULL) {
            if (strncmp(line, "model name", 10) == 0 ||
                strncmp(line, "Model", 5) == 0 ||
                strncmp(line, "Processor", 9) == 0) {
                const char* colon = strchr(line, ':');
                if (colon != NULL) {
                    colon++;
                    while (*colon == ' ' || *colon == '\t') colon++;
                    snprintf(out->cpu_model, sizeof(out->cpu_model), "%s", colon);
                    size_t clen = strlen(out->cpu_model);
                    while (clen > 0 && (out->cpu_model[clen - 1] == '\n' || out->cpu_model[clen - 1] == '\r')) {
                        out->cpu_model[--clen] = '\0';
                    }
                    if (clen > 0) break;
                }
            }
        }
        fclose(cpu_fp);
    }
    FILE* mem_fp = fopen("/proc/meminfo", "r");
    if (mem_fp != NULL) {
        char line[256];
        while (fgets(line, sizeof(line), mem_fp) != NULL) {
            unsigned long long kb = 0;
            if (strncmp(line, "MemTotal:", 9) == 0 && sscanf(line + 9, "%llu", &kb) == 1) {
                out->ram_bytes = (uint64_t)kb * 1024ULL;
                break;
            }
        }
        fclose(mem_fp);
    }
#endif
}

/* ============================================================================
 * File Discovery & Helpers (Matching ingestion.c Semantics)
 * ============================================================================ */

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

typedef struct {
    char** paths;
    size_t count;
    size_t capacity;
} BenchFileList;

static bool is_hdr_file(const char* name) {
    size_t n = strlen(name);
    return n >= 3 && strcmp(name + n - 2, ".h") == 0;
}

static bool is_c_file(const char* name) {
    size_t n = strlen(name);
    return n >= 3 && strcmp(name + n - 2, ".c") == 0;
}

static int cmp_bench_paths(const void* a, const void* b) {
    const char* pa = *(const char* const*)a;
    const char* pb = *(const char* const*)b;
    bool ha = is_hdr_file(pa);
    bool hb = is_hdr_file(pb);
    if (ha != hb) return ha ? -1 : 1;
    return strcmp(pa, pb);
}

static bool is_name_excluded(const char* name, const char* const* excl, size_t excl_count) {
    for (size_t i = 0; i < excl_count; i++) {
        if (excl[i] != NULL && strcmp(name, excl[i]) == 0) {
            return true;
        }
    }
    return false;
}

static int bench_file_list_push(BenchFileList* list, const char* path) {
    if (list->count == list->capacity) {
        size_t ncap = list->capacity == 0 ? 32 : list->capacity * 2;
        char** grown = (char**)realloc(list->paths, ncap * sizeof(*grown));
        if (grown == NULL) return -1;
        list->paths = grown;
        list->capacity = ncap;
    }
    char* copy = strdup(path);
    if (copy == NULL) return -1;
    list->paths[list->count++] = copy;
    return 0;
}

static void bench_file_list_free(BenchFileList* list) {
    for (size_t i = 0; i < list->count; i++) {
        free(list->paths[i]);
    }
    free(list->paths);
    memset(list, 0, sizeof(*list));
}

static void bench_collect_files(
    const char* dir,
    const char* const* excl_dirs,
    size_t excl_dir_count,
    const char* const* excl_files,
    size_t excl_file_count,
    BenchFileList* out
) {
    DIR* d = opendir(dir);
    if (d == NULL) return;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char full[PATH_MAX];
        int n = snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;

        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) {
            if (!is_hdr_file(e->d_name) && !is_c_file(e->d_name)) continue;
            if (is_name_excluded(e->d_name, excl_files, excl_file_count)) continue;
            struct stat tst;
            if (stat(full, &tst) == 0 && S_ISREG(tst.st_mode)) {
                (void)bench_file_list_push(out, full);
            }
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (!is_name_excluded(e->d_name, excl_dirs, excl_dir_count)) {
                bench_collect_files(full, excl_dirs, excl_dir_count, excl_files, excl_file_count, out);
            }
        } else if (S_ISREG(st.st_mode) && (is_hdr_file(e->d_name) || is_c_file(e->d_name))) {
            if (!is_name_excluded(e->d_name, excl_files, excl_file_count)) {
                (void)bench_file_list_push(out, full);
            }
        }
    }
    closedir(d);
}

static size_t dir_bytes_recursive(const char* dir_path, size_t* out_files) {
    size_t total = 0;
    DIR* d = opendir(dir_path);
    if (d == NULL) return 0;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char full[PATH_MAX];
        int n = snprintf(full, sizeof(full), "%s/%s", dir_path, e->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            total += dir_bytes_recursive(full, out_files);
        } else if (S_ISREG(st.st_mode)) {
            total += (size_t)st.st_size;
            if (out_files != NULL) (*out_files)++;
        }
    }
    closedir(d);
    return total;
}

static void write_json_escaped(FILE* out, const char* s) {
    fputc('"', out);
    if (s != NULL) {
        for (const unsigned char* p = (const unsigned char*)s; *p != '\0'; p++) {
            switch (*p) {
                case '"':  fputs("\\\"", out); break;
                case '\\': fputs("\\\\", out); break;
                case '\n': fputs("\\n", out); break;
                case '\r': fputs("\\r", out); break;
                case '\t': fputs("\\t", out); break;
                default:
                    if (*p < 0x20) fprintf(out, "\\u%04x", (unsigned)*p);
                    else fputc(*p, out);
                    break;
            }
        }
    }
    fputc('"', out);
}

/* ============================================================================
 * Per-Phase Benchmark Data Structures
 * ============================================================================ */

typedef struct {
    const char* path;
    double wall_ms;
    double libclang_parse_ms;
    double libclang_dispose_ms;
    double imus_extract_ms;
    size_t entities_added;
    bool is_header;
    bool ok;
} FileTiming;

typedef struct {
    const char* name;
    double cfg_ms;
    double dfg_ms;
    double pdg_ms;
    size_t blocks;
    size_t dfg_nodes;
    size_t pdg_nodes;
    size_t pdg_edges;
} FnTiming;

static int cmp_file_timing_desc(const void* a, const void* b) {
    double da = ((const FileTiming*)a)->wall_ms;
    double db = ((const FileTiming*)b)->wall_ms;
    return (db > da) - (db < da);
}

static int cmp_fn_timing_desc(const void* a, const void* b) {
    const FnTiming* fa = (const FnTiming*)a;
    const FnTiming* fb = (const FnTiming*)b;
    double ta = fa->cfg_ms + fa->dfg_ms + fa->pdg_ms;
    double tb = fb->cfg_ms + fb->dfg_ms + fb->pdg_ms;
    return (tb > ta) - (tb < ta);
}

typedef struct {
    double discover_ms;
    double parse_ms;
    double parse_libclang_ms;
    double parse_libclang_phases1_7_ms;
    double parse_libclang_dispose_ms;
    double parse_imus_extract_ms;
    double parse_imus_ast_walk_ms;
    double parse_merge_ms;
    double parse_headers_ms;
    double parse_headers_libclang_ms;
    double parse_headers_extract_ms;
    double parse_sources_ms;
    double parse_sources_libclang_ms;
    double parse_sources_extract_ms;
    double include_res_ms;
    double reconcile_sym_ms;
    double resolve_calls_ms;
    double resolve_refs_ms;
    double cfg_ms;
    double dfg_ms;
    double pdg_ms;
    double export_twotier_ms;
    double export_legacy_ms;
    double total_core_ms;
    double total_full_ms;
    double total_cpu_ms;
} PhaseTimings;

typedef struct {
    size_t files_discovered;
    size_t headers_count;
    size_t sources_count;
    size_t files_ingested;
    size_t files_failed;
    size_t tu_count;
    size_t clang_tus_parsed;
    size_t clang_orphan_headers;
    size_t clang_workers;
    bool complete;

    size_t ir_entities;
    size_t type_nodes;
    size_t includes_total;
    int includes_resolved_project;
    int reconciled_decls;
    int resolved_call_edges;
    int resolved_refs;

    size_t fn_defs;
    size_t fn_decls;
    size_t struct_defs;
    size_t typedefs;
    size_t call_exprs;
    size_t ref_exprs;

    size_t cfg_count;
    size_t cfg_blocks;
    size_t cfg_edges;

    size_t dfg_count;
    size_t dfg_nodes;
    size_t dfg_data_arcs;
    size_t dfg_mem_arcs;
    size_t dfg_mem_locs;

    size_t pdg_count;
    size_t pdg_nodes;
    size_t pdg_data_edges;
    size_t pdg_mem_edges;
    size_t pdg_ctrl_edges;

    size_t twotier_files;
    size_t twotier_bytes;
    size_t legacy_files;
    size_t legacy_bytes;
} StructuralSummary;

static void accumulate_min_max_mean(
    const PhaseTimings* runs,
    int count,
    PhaseTimings* out_mean,
    PhaseTimings* out_min,
    PhaseTimings* out_max
) {
    memset(out_mean, 0, sizeof(*out_mean));
    if (count <= 0) {
        memset(out_min, 0, sizeof(*out_min));
        memset(out_max, 0, sizeof(*out_max));
        return;
    }
    *out_min = runs[0];
    *out_max = runs[0];

    for (int i = 0; i < count; i++) {
        #define ACC_FIELD(field) do { \
            out_mean->field += runs[i].field / (double)count; \
            if (runs[i].field < out_min->field) out_min->field = runs[i].field; \
            if (runs[i].field > out_max->field) out_max->field = runs[i].field; \
        } while (0)

        ACC_FIELD(discover_ms);
        ACC_FIELD(parse_ms);
        ACC_FIELD(parse_libclang_ms);
        ACC_FIELD(parse_libclang_phases1_7_ms);
        ACC_FIELD(parse_libclang_dispose_ms);
        ACC_FIELD(parse_imus_extract_ms);
        ACC_FIELD(parse_imus_ast_walk_ms);
        ACC_FIELD(parse_merge_ms);
        ACC_FIELD(parse_headers_ms);
        ACC_FIELD(parse_headers_libclang_ms);
        ACC_FIELD(parse_headers_extract_ms);
        ACC_FIELD(parse_sources_ms);
        ACC_FIELD(parse_sources_libclang_ms);
        ACC_FIELD(parse_sources_extract_ms);
        ACC_FIELD(include_res_ms);
        ACC_FIELD(reconcile_sym_ms);
        ACC_FIELD(resolve_calls_ms);
        ACC_FIELD(resolve_refs_ms);
        ACC_FIELD(cfg_ms);
        ACC_FIELD(dfg_ms);
        ACC_FIELD(pdg_ms);
        ACC_FIELD(export_twotier_ms);
        ACC_FIELD(export_legacy_ms);
        ACC_FIELD(total_core_ms);
        ACC_FIELD(total_full_ms);
        ACC_FIELD(total_cpu_ms);
        #undef ACC_FIELD
    }
}

static int run_frontend_benchmark(
    const char* project_root,
    const char* out_dir,
    const char* frontend_name,
    FrontendKind frontend,
    const char* const* clang_args,
    int num_clang_args,
    const char* const* excl_dirs,
    size_t excl_dir_count,
    const char* const* excl_files,
    size_t excl_file_count,
    int warmup_runs,
    int measured_runs,
    bool strict_mode,
    bool include_legacy_export,
    FILE* json_out,
    bool* io_first_json_entry
) {
    int total_iterations = warmup_runs + measured_runs;
    PhaseTimings* timings = (PhaseTimings*)calloc((size_t)measured_runs, sizeof(PhaseTimings));
    if (timings == NULL) return -1;

    StructuralSummary summary;
    memset(&summary, 0, sizeof(summary));
    BenchMemSample mem_start = bench_sample_memory();
    BenchMemSample mem_end = mem_start;

    printf("\n--------------------------------------------------------------------------------\n");
    printf("Benchmarking Frontend: %s (warmup=%d, measured=%d, legacy_export=%s)\n",
           frontend_name, warmup_runs, measured_runs, include_legacy_export ? "ON" : "OFF");
    printf("--------------------------------------------------------------------------------\n");

    for (int iter = 0; iter < total_iterations; iter++) {
        bool is_measured = (iter >= warmup_runs);
        bool is_last = (iter == total_iterations - 1);
        uint64_t t_run_wall0 = bench_wall_ns();
        uint64_t t_run_cpu0 = bench_cpu_ns();

        /* Phase 1: File Discovery & Sort */
        uint64_t t0 = bench_wall_ns();
        BenchFileList files = {0, 0, 0};
        bench_collect_files(project_root, excl_dirs, excl_dir_count, excl_files, excl_file_count, &files);
        if (files.count > 1) {
            qsort(files.paths, files.count, sizeof(char*), cmp_bench_paths);
        }
        double discover_ms = (double)(bench_wall_ns() - t0) / 1e6;

        if (files.count == 0) {
            fprintf(stderr, "%s: no .c or .h files discovered under '%s'\n", frontend_name, project_root);
            bench_file_list_free(&files);
            free(timings);
            return -1;
        }

        /* Phase 2: Frontend Parsing & TU Registration */
        IR* ir = ir_create();
        TUTable* tus = tu_table_create();
        FileTiming* file_timings = (FileTiming*)calloc(files.count, sizeof(FileTiming));
        IRProvenance prov = (frontend == FRONTEND_CLANG) ? IR_PROV_CLANG : IR_PROV_TREE_SITTER;
        size_t ingested = 0, failed = 0, hdrs = 0, srcs = 0;

        double parse_libclang_phases1_7_ms = 0.0;
        double parse_libclang_dispose_ms = 0.0;
        double parse_imus_ast_walk_ms = 0.0;
        double parse_imus_extract_ms = 0.0;
        double parse_merge_ms = 0.0;
        double parse_headers_ms = 0.0;
        double parse_headers_libclang_ms = 0.0;
        double parse_headers_extract_ms = 0.0;
        double parse_sources_ms = 0.0;
        double parse_sources_libclang_ms = 0.0;
        double parse_sources_extract_ms = 0.0;
        size_t clang_tus_parsed = 0;
        size_t clang_orphan_headers = 0;
        size_t clang_workers = 0;

        t0 = bench_wall_ns();
        if (frontend == FRONTEND_CLANG) {
            FileID* fids = (FileID*)calloc(files.count, sizeof(FileID));
            ClangBatchFileReport* reports = (ClangBatchFileReport*)calloc(files.count, sizeof(ClangBatchFileReport));
            for (size_t i = 0; i < files.count; i++) {
                if (is_hdr_file(files.paths[i])) hdrs++; else srcs++;
                fids[i] = ir_register_file(ir, files.paths[i]);
            }
            ClangBatchTimings bt = {0};
            int brc = parse_c_clang_batch(
                ir,
                tus,
                fids,
                (const char* const*)files.paths,
                files.count,
                clang_args,
                num_clang_args,
                0,
                reports,
                &bt
            );
            if (brc == 0) {
                ingested = bt.files_ingested;
                failed = bt.files_failed;
                clang_tus_parsed = bt.tus_parsed;
                clang_orphan_headers = bt.orphan_headers;
                clang_workers = bt.worker_threads;
                parse_libclang_phases1_7_ms = (double)bt.libclang_parse_ns / 1e6;
                parse_libclang_dispose_ms = (double)bt.libclang_dispose_ns / 1e6;
                parse_imus_ast_walk_ms = (double)bt.imus_extract_ns / 1e6;
                parse_merge_ms = (double)bt.merge_ns / 1e6;
                parse_imus_extract_ms = parse_imus_ast_walk_ms + parse_merge_ms;

                for (size_t i = 0; i < files.count; i++) {
                    double f_lc_p = (double)reports[i].timings.libclang_parse_ns / 1e6;
                    double f_lc_d = (double)reports[i].timings.libclang_dispose_ns / 1e6;
                    double f_ext = (double)reports[i].timings.imus_extract_ns / 1e6;
                    double f_tot = f_lc_p + f_lc_d + f_ext;
                    if (reports[i].is_header) {
                        parse_headers_ms += f_tot;
                        parse_headers_libclang_ms += f_lc_p + f_lc_d;
                        parse_headers_extract_ms += f_ext;
                    } else {
                        parse_sources_ms += f_tot;
                        parse_sources_libclang_ms += f_lc_p + f_lc_d;
                        parse_sources_extract_ms += f_ext;
                    }
                    file_timings[i] = (FileTiming){
                        .path = files.paths[i],
                        .wall_ms = f_tot,
                        .libclang_parse_ms = f_lc_p,
                        .libclang_dispose_ms = f_lc_d,
                        .imus_extract_ms = f_ext,
                        .entities_added = reports[i].entities_added,
                        .is_header = reports[i].is_header,
                        .ok = reports[i].ok
                    };
                }
            } else {
                failed = files.count;
            }
            free(reports);
            free(fids);
        } else {
            for (size_t i = 0; i < files.count; i++) {
                bool is_hdr = is_hdr_file(files.paths[i]);
                if (is_hdr) hdrs++; else srcs++;
                uint64_t tf0 = bench_wall_ns();
                FileID fid = ir_register_file(ir, files.paths[i]);
                size_t before = ir_entity_count(ir);
                int rc = -1;
#ifdef IMUS_NO_TREESITTER
                rc = -1;
#else
                rc = parse_c_treesitter_file(ir, fid, files.paths[i]);
#endif
                size_t after = ir_entity_count(ir);

                bool ok = (fid != IR_INVALID_FILE_ID && rc == 0);
                bool found_tu = false;
                for (EntityID eid = (EntityID)(before + 1); ok && eid <= after; eid++) {
                    const IREntity* ent = ir_get_entity_const(ir, eid);
                    if (ent != NULL &&
                        ent->type == IR_TYPE_TRANSLATION_UNIT &&
                        ent->source_range.file_id == fid) {
                        found_tu = true;
                        if (ent->status != IR_STATUS_VALID) ok = false;
                    }
                }
                if (!found_tu) ok = false;

                if (ok && is_c_file(files.paths[i])) {
                    TranslationUnitID tuid = tu_table_register(
                        tus,
                        fid,
                        prov,
                        clang_args,
                        num_clang_args > 0 ? (size_t)num_clang_args : 0
                    );
                    if (tuid == TU_INVALID_ID) {
                        ok = false;
                    } else {
                        for (EntityID eid = (EntityID)(before + 1); eid <= after; eid++) {
                            if (ir_get_entity_const(ir, eid) != NULL &&
                                tu_table_add_entity(tus, tuid, eid) != 0) {
                                ok = false;
                                break;
                            }
                        }
                    }
                }

                if (ok) ingested++; else failed++;
                double f_wall_ms = (double)(bench_wall_ns() - tf0) / 1e6;
                parse_imus_extract_ms += f_wall_ms;
                if (is_hdr) {
                    parse_headers_ms += f_wall_ms;
                    parse_headers_extract_ms += f_wall_ms;
                } else {
                    parse_sources_ms += f_wall_ms;
                    parse_sources_extract_ms += f_wall_ms;
                }

                file_timings[i] = (FileTiming){
                    .path = files.paths[i],
                    .wall_ms = f_wall_ms,
                    .libclang_parse_ms = 0.0,
                    .libclang_dispose_ms = 0.0,
                    .imus_extract_ms = f_wall_ms,
                    .entities_added = after - before,
                    .is_header = is_hdr,
                    .ok = ok
                };
            }
        }
        double parse_ms = (double)(bench_wall_ns() - t0) / 1e6;
        double parse_libclang_ms = parse_libclang_phases1_7_ms + parse_libclang_dispose_ms;

        if (ingested == 0 || (strict_mode && failed > 0)) {
            fprintf(stderr, "%s: ingestion failed (discovered=%zu ingested=%zu failed=%zu)\n",
                    frontend_name, files.count, ingested, failed);
            free(file_timings);
            tu_table_destroy(tus);
            ir_destroy(ir);
            bench_file_list_free(&files);
            free(timings);
            return -1;
        }

        /* Phase 3: Syntactic #include Resolution */
        t0 = bench_wall_ns();
        int inc_resolved = file_include_table_resolve(
            ir_get_include_table(ir), ir, project_root, clang_args, num_clang_args
        );
        double include_res_ms = (double)(bench_wall_ns() - t0) / 1e6;

        /* Phase 4: Cross-File Reconciliation, Call Resolution & Reference Resolution */
        bool is_complete = (failed == 0);
        int reconciled_decls = 0;
        int resolved_calls = 0;
        int resolved_refs = 0;
        double reconcile_sym_ms = 0.0;
        double resolve_calls_ms = 0.0;
        double resolve_refs_ms = 0.0;

        if (is_complete) {
            IRReconcileConfig rec_cfg = ir_reconcile_default_config();
            t0 = bench_wall_ns();
            reconciled_decls = ir_reconcile_symbols_ex(ir, tus, &rec_cfg);
            reconcile_sym_ms = (double)(bench_wall_ns() - t0) / 1e6;

            t0 = bench_wall_ns();
            resolved_calls = ir_resolve_calls(ir, tus);
            resolve_calls_ms = (double)(bench_wall_ns() - t0) / 1e6;

            t0 = bench_wall_ns();
            resolved_refs = ir_resolve_references(ir, tus);
            resolve_refs_ms = (double)(bench_wall_ns() - t0) / 1e6;

            if (reconciled_decls < 0 || resolved_calls < 0 || resolved_refs < 0) {
                is_complete = false;
            }
        } else if (iter == 0) {
            fprintf(stderr,
                    "  [note] %s: %zu/%zu files failed parse; skipping cross-file reconciliation (pass --strict to fail)\n",
                    frontend_name, failed, files.count);
        }

        /* Count function definitions */
        size_t fn_count = 0;
        for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
            const IREntity* e = ir_get_entity_const(ir, id);
            if (e != NULL && e->type == IR_TYPE_FUNCTION_DEF) fn_count++;
        }

        /* Phase 5: Intraprocedural CFG Construction */
        CFGTable* cfgs = cfg_table_create();
        FnTiming* fn_timings = (FnTiming*)calloc(fn_count > 0 ? fn_count : 1, sizeof(FnTiming));
        size_t fn_idx = 0;
        t0 = bench_wall_ns();
        for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
            const IREntity* e = ir_get_entity_const(ir, id);
            if (e == NULL || e->type != IR_TYPE_FUNCTION_DEF) continue;
            uint64_t tc0 = bench_wall_ns();
            cfg_table_build_function(cfgs, ir, id);
            const CFG* c = cfg_table_get_for_function(cfgs, id);
            fn_timings[fn_idx].name = e->name != NULL ? e->name : "<anon>";
            fn_timings[fn_idx].cfg_ms = (double)(bench_wall_ns() - tc0) / 1e6;
            fn_timings[fn_idx].blocks = c != NULL ? c->block_count : 0;
            fn_idx++;
        }
        double cfg_ms = (double)(bench_wall_ns() - t0) / 1e6;

        /* Phase 6: Intraprocedural DFG Construction */
        DFGTable* dfgs = dfg_table_create();
        fn_idx = 0;
        t0 = bench_wall_ns();
        for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
            const IREntity* e = ir_get_entity_const(ir, id);
            if (e == NULL || e->type != IR_TYPE_FUNCTION_DEF) continue;
            uint64_t td0 = bench_wall_ns();
            const CFG* c = cfg_table_get_for_function(cfgs, id);
            if (c != NULL) dfg_table_build_function(dfgs, ir, id, c);
            const DFG* d = dfg_table_get_for_function(dfgs, id);
            fn_timings[fn_idx].dfg_ms = (double)(bench_wall_ns() - td0) / 1e6;
            fn_timings[fn_idx].dfg_nodes = d != NULL ? d->node_count : 0;
            fn_idx++;
        }
        double dfg_ms = (double)(bench_wall_ns() - t0) / 1e6;

        /* Phase 7: Operation-Level PDG Construction & Validation */
        PDG** all_pdgs = (PDG**)calloc(fn_count > 0 ? fn_count : 1, sizeof(PDG*));
        size_t pdg_count = 0;
        fn_idx = 0;
        t0 = bench_wall_ns();
        for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
            const IREntity* e = ir_get_entity_const(ir, id);
            if (e == NULL || e->type != IR_TYPE_FUNCTION_DEF) continue;
            uint64_t tp0 = bench_wall_ns();
            const CFG* c = cfg_table_get_for_function(cfgs, id);
            const DFG* d = dfg_table_get_for_function(dfgs, id);
            if (c != NULL && d != NULL) {
                PDG* p = pdg_build_function(ir, c, d);
                if (p != NULL && pdg_validate(p, ir, c, d, NULL) == 0) {
                    all_pdgs[pdg_count++] = p;
                    fn_timings[fn_idx].pdg_nodes = p->node_count;
                    fn_timings[fn_idx].pdg_edges = p->edge_count;
                } else if (p != NULL) {
                    pdg_destroy(p);
                }
            }
            fn_timings[fn_idx].pdg_ms = (double)(bench_wall_ns() - tp0) / 1e6;
            fn_idx++;
        }
        double pdg_ms = (double)(bench_wall_ns() - t0) / 1e6;

        /* Phase 8a: Two-Tier JSON Export (project.analysis.json + functions/fn_*.json) */
        char twotier_dir[PATH_MAX];
        snprintf(twotier_dir, sizeof(twotier_dir), "%s/%s", out_dir, frontend_name);
        AnalysisExportOptions opts = analysis_export_default_options();
        opts.project_root = project_root;
        opts.analysis_level = fn_count > 0 ? "L3" : "L0";
        opts.symbols_reconciled = is_complete;
        opts.calls_resolved = is_complete;

        t0 = bench_wall_ns();
        (void)analysis_export_directory(
            twotier_dir, ir, tus, cfgs, dfgs,
            (const PDG* const*)all_pdgs, pdg_count, &opts
        );
        double export_twotier_ms = (double)(bench_wall_ns() - t0) / 1e6;
        double total_core_ms = (double)(bench_wall_ns() - t_run_wall0) / 1e6;

        /* Phase 8b: Optional Legacy Per-Function JSON Export */
        double export_legacy_ms = 0.0;
        size_t legacy_files_written = 0;
        size_t legacy_bytes_written = 0;
        if (include_legacy_export) {
            t0 = bench_wall_ns();
            for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
                const IREntity* e = ir_get_entity_const(ir, id);
                if (e == NULL || e->type != IR_TYPE_FUNCTION_DEF || e->name == NULL) continue;
                const CFG* c = cfg_table_get_for_function(cfgs, id);
                const DFG* d = dfg_table_get_for_function(dfgs, id);
                if (c == NULL || d == NULL) continue;
                PDG* p = pdg_build_function(ir, c, d);
                if (p == NULL || pdg_validate(p, ir, c, d, NULL) != 0) {
                    if (p != NULL) pdg_destroy(p);
                    continue;
                }
                char fpath[PATH_MAX];
                int flen = snprintf(fpath, sizeof(fpath), "%s/%s_%s.analysis.json",
                                    out_dir, frontend_name, e->name);
                if (flen > 0 && (size_t)flen < sizeof(fpath)) {
                    FILE* fp = fopen(fpath, "w");
                    if (fp != NULL) {
                        (void)analysis_graphs_write_json(fp, ir, c, d, p);
                        fclose(fp);
                        struct stat fst;
                        if (stat(fpath, &fst) == 0) {
                            legacy_files_written++;
                            legacy_bytes_written += (size_t)fst.st_size;
                        }
                    }
                }
                pdg_destroy(p);
            }
            export_legacy_ms = (double)(bench_wall_ns() - t0) / 1e6;
        }

        double total_full_ms = (double)(bench_wall_ns() - t_run_wall0) / 1e6;
        double total_cpu_ms = (double)(bench_cpu_ns() - t_run_cpu0) / 1e6;
        mem_end = bench_sample_memory();

        if (is_measured) {
            timings[iter - warmup_runs] = (PhaseTimings){
                .discover_ms = discover_ms,
                .parse_ms = parse_ms,
                .parse_libclang_ms = parse_libclang_ms,
                .parse_libclang_phases1_7_ms = parse_libclang_phases1_7_ms,
                .parse_libclang_dispose_ms = parse_libclang_dispose_ms,
                .parse_imus_extract_ms = parse_imus_extract_ms,
                .parse_imus_ast_walk_ms = parse_imus_ast_walk_ms,
                .parse_merge_ms = parse_merge_ms,
                .parse_headers_ms = parse_headers_ms,
                .parse_headers_libclang_ms = parse_headers_libclang_ms,
                .parse_headers_extract_ms = parse_headers_extract_ms,
                .parse_sources_ms = parse_sources_ms,
                .parse_sources_libclang_ms = parse_sources_libclang_ms,
                .parse_sources_extract_ms = parse_sources_extract_ms,
                .include_res_ms = include_res_ms,
                .reconcile_sym_ms = reconcile_sym_ms,
                .resolve_calls_ms = resolve_calls_ms,
                .resolve_refs_ms = resolve_refs_ms,
                .cfg_ms = cfg_ms,
                .dfg_ms = dfg_ms,
                .pdg_ms = pdg_ms,
                .export_twotier_ms = export_twotier_ms,
                .export_legacy_ms = export_legacy_ms,
                .total_core_ms = total_core_ms,
                .total_full_ms = total_full_ms,
                .total_cpu_ms = total_cpu_ms
            };
        }

        if (is_last) {
            size_t total_ent = ir_entity_count(ir);
            size_t by_type[64];
            memset(by_type, 0, sizeof(by_type));
            for (EntityID id = 1; id <= total_ent; id++) {
                const IREntity* e = ir_get_entity_const(ir, id);
                if (e != NULL && (size_t)e->type < 64) by_type[e->type]++;
            }

            size_t cfg_blocks = 0, cfg_edges = 0;
            for (size_t i = 1; i <= cfg_table_count(cfgs); i++) {
                const CFG* c = cfg_table_get(cfgs, (CfgID)i);
                if (c != NULL) { cfg_blocks += c->block_count; cfg_edges += c->edge_count; }
            }

            size_t dfg_nodes = 0, dfg_data = 0, dfg_mem = 0, dfg_locs = 0;
            for (size_t i = 1; i <= dfg_table_count(dfgs); i++) {
                const DFG* d = dfg_table_get(dfgs, (DfgID)i);
                if (d != NULL) {
                    dfg_nodes += d->node_count;
                    dfg_locs += d->location_count;
                    for (size_t a = 0; a < d->arc_count; a++) {
                        if (d->arcs[a].kind == DFG_EDGE_MEMORY_DEP) dfg_mem++;
                        else dfg_data++;
                    }
                }
            }

            size_t pdg_nodes = 0, pdg_data = 0, pdg_mem = 0, pdg_ctrl = 0;
            for (size_t i = 0; i < pdg_count; i++) {
                pdg_nodes += all_pdgs[i]->node_count;
                for (size_t e = 0; e < all_pdgs[i]->edge_count; e++) {
                    if (all_pdgs[i]->edges[e].kind == PDG_EDGE_DATA_FLOW) pdg_data++;
                    else if (all_pdgs[i]->edges[e].kind == PDG_EDGE_MEMORY_DEP) pdg_mem++;
                    else if (all_pdgs[i]->edges[e].kind == PDG_EDGE_CONTROL_DEP) pdg_ctrl++;
                }
            }

            size_t twotier_files = 0;
            size_t twotier_bytes = dir_bytes_recursive(twotier_dir, &twotier_files);

            summary = (StructuralSummary){
                .files_discovered = files.count,
                .headers_count = hdrs,
                .sources_count = srcs,
                .files_ingested = ingested,
                .files_failed = failed,
                .tu_count = tu_table_count(tus),
                .clang_tus_parsed = clang_tus_parsed,
                .clang_orphan_headers = clang_orphan_headers,
                .clang_workers = clang_workers,
                .complete = is_complete,
                .ir_entities = total_ent,
                .type_nodes = type_table_count(ir_get_type_table_const(ir)),
                .includes_total = file_include_table_count(ir_get_include_table_const(ir)),
                .includes_resolved_project = inc_resolved >= 0 ? inc_resolved : 0,
                .reconciled_decls = reconciled_decls >= 0 ? reconciled_decls : 0,
                .resolved_call_edges = resolved_calls >= 0 ? resolved_calls : 0,
                .resolved_refs = resolved_refs >= 0 ? resolved_refs : 0,
                .fn_defs = by_type[IR_TYPE_FUNCTION_DEF],
                .fn_decls = by_type[IR_TYPE_FUNCTION_DECL],
                .struct_defs = by_type[IR_TYPE_STRUCT_DEF],
                .typedefs = by_type[IR_TYPE_TYPEDEF],
                .call_exprs = by_type[IR_TYPE_CALL_EXPR],
                .ref_exprs = by_type[IR_TYPE_REFERENCE_EXPR],
                .cfg_count = cfg_table_count(cfgs),
                .cfg_blocks = cfg_blocks,
                .cfg_edges = cfg_edges,
                .dfg_count = dfg_table_count(dfgs),
                .dfg_nodes = dfg_nodes,
                .dfg_data_arcs = dfg_data,
                .dfg_mem_arcs = dfg_mem,
                .dfg_mem_locs = dfg_locs,
                .pdg_count = pdg_count,
                .pdg_nodes = pdg_nodes,
                .pdg_data_edges = pdg_data,
                .pdg_mem_edges = pdg_mem,
                .pdg_ctrl_edges = pdg_ctrl,
                .twotier_files = twotier_files,
                .twotier_bytes = twotier_bytes,
                .legacy_files = legacy_files_written,
                .legacy_bytes = legacy_bytes_written
            };

            PhaseTimings mean_t, min_t, max_t;
            accumulate_min_max_mean(timings, measured_runs, &mean_t, &min_t, &max_t);
            double denom = mean_t.total_core_ms > 0.0 ? mean_t.total_core_ms : 1.0;

            printf("Files: %zu/%zu ingested (%zu .h, %zu .c, TUs=%zu, status=%s)\n",
                   summary.files_ingested, summary.files_discovered,
                   summary.headers_count, summary.sources_count, summary.tu_count,
                   summary.complete ? "COMPLETE" : "PARTIAL");
            printf("IR Entities: %zu | TypeTable: %zu | Includes: %zu (project=%d)\n",
                   summary.ir_entities, summary.type_nodes,
                   summary.includes_total, summary.includes_resolved_project);
            printf("Reconciled Decls: %d | Resolved Calls: %d | Resolved Refs: %d\n",
                   summary.reconciled_decls, summary.resolved_call_edges, summary.resolved_refs);
            printf("CFGs: %zu (%zu BBs, %zu edges) | DFGs: %zu (%zu nodes, %zu arcs, %zu locs) | PDGs: %zu (%zu nodes, %zu edges)\n",
                   summary.cfg_count, summary.cfg_blocks, summary.cfg_edges,
                   summary.dfg_count, summary.dfg_nodes, summary.dfg_data_arcs + summary.dfg_mem_arcs, summary.dfg_mem_locs,
                   summary.pdg_count, summary.pdg_nodes,
                   summary.pdg_data_edges + summary.pdg_mem_edges + summary.pdg_ctrl_edges);
            printf("Two-Tier Export: %zu files / %.2f MiB (%s)\n",
                   summary.twotier_files, (double)summary.twotier_bytes / 1048576.0, twotier_dir);
            if (include_legacy_export) {
                printf("Legacy Export:   %zu files / %.2f MiB\n",
                       summary.legacy_files, (double)summary.legacy_bytes / 1048576.0);
            }
            printf("Memory: RSS=%.2f MiB | Footprint=%.2f MiB | Peak=%.2f MiB\n\n",
                   (double)mem_end.rss_bytes / 1048576.0,
                   (double)mem_end.footprint_bytes / 1048576.0,
                   (double)mem_end.peak_bytes / 1048576.0);

            printf("Per-Phase Timings (%d measured runs):\n", measured_runs);
            printf("  %-34s %10s %10s %10s %8s\n", "Phase", "Mean(ms)", "Min(ms)", "Max(ms)", "%Core");
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "1. File Discovery & Sort", mean_t.discover_ms, min_t.discover_ms, max_t.discover_ms, 100.0 * mean_t.discover_ms / denom);
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "2. Frontend Parse & IR/TU", mean_t.parse_ms, min_t.parse_ms, max_t.parse_ms, 100.0 * mean_t.parse_ms / denom);
            if (frontend == FRONTEND_CLANG) {
                double work_denom = (mean_t.parse_libclang_ms + mean_t.parse_imus_extract_ms) > 0.0
                    ? (mean_t.parse_libclang_ms + mean_t.parse_imus_extract_ms) : 1.0;
                printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%  (%.1f%% of work: Phases 1-7=%.2f ms, dispose=%.2f ms)\n",
                       "   +- libclang work (all threads)",
                       mean_t.parse_libclang_ms, min_t.parse_libclang_ms, max_t.parse_libclang_ms,
                       100.0 * mean_t.parse_libclang_ms / denom,
                       100.0 * mean_t.parse_libclang_ms / work_denom,
                       mean_t.parse_libclang_phases1_7_ms, mean_t.parse_libclang_dispose_ms);
                printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%  (%.1f%% of work: AST walk=%.2f ms, merge=%.2f ms)\n",
                       "   `- IMUS AST & Merge work",
                       mean_t.parse_imus_extract_ms, min_t.parse_imus_extract_ms, max_t.parse_imus_extract_ms,
                       100.0 * mean_t.parse_imus_extract_ms / denom,
                       100.0 * mean_t.parse_imus_extract_ms / work_denom,
                       mean_t.parse_imus_ast_walk_ms, mean_t.parse_merge_ms);
                printf("      [Batch Clang] threads=%zu | TUs parsed=%zu (%zu .c + %zu orphan .h; %zu .h extracted in-TU)\n",
                       summary.clang_workers, summary.clang_tus_parsed,
                       summary.sources_count, summary.clang_orphan_headers,
                       summary.headers_count >= summary.clang_orphan_headers
                           ? summary.headers_count - summary.clang_orphan_headers : 0);
            }
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "3. #include Resolution", mean_t.include_res_ms, min_t.include_res_ms, max_t.include_res_ms, 100.0 * mean_t.include_res_ms / denom);
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "4a. Symbol Reconciliation", mean_t.reconcile_sym_ms, min_t.reconcile_sym_ms, max_t.reconcile_sym_ms, 100.0 * mean_t.reconcile_sym_ms / denom);
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "4b. Call-Site Resolution", mean_t.resolve_calls_ms, min_t.resolve_calls_ms, max_t.resolve_calls_ms, 100.0 * mean_t.resolve_calls_ms / denom);
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "4c. Reference Resolution", mean_t.resolve_refs_ms, min_t.resolve_refs_ms, max_t.resolve_refs_ms, 100.0 * mean_t.resolve_refs_ms / denom);
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "5. CFG Construction", mean_t.cfg_ms, min_t.cfg_ms, max_t.cfg_ms, 100.0 * mean_t.cfg_ms / denom);
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "6. DFG & Alias Fixpoint", mean_t.dfg_ms, min_t.dfg_ms, max_t.dfg_ms, 100.0 * mean_t.dfg_ms / denom);
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "7. PDG Build & Validation", mean_t.pdg_ms, min_t.pdg_ms, max_t.pdg_ms, 100.0 * mean_t.pdg_ms / denom);
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "8a. Two-Tier JSON Export", mean_t.export_twotier_ms, min_t.export_twotier_ms, max_t.export_twotier_ms, 100.0 * mean_t.export_twotier_ms / denom);
            printf("  %-34s %10.2f %10.2f %10.2f %7.2f%%\n", "Core Pipeline Total (Wall)", mean_t.total_core_ms, min_t.total_core_ms, max_t.total_core_ms, 100.0);
            if (include_legacy_export) {
                printf("  %-34s %10.2f %10.2f %10.2f\n", "8b. Legacy Per-Fn JSON Export", mean_t.export_legacy_ms, min_t.export_legacy_ms, max_t.export_legacy_ms);
                printf("  %-34s %10.2f %10.2f %10.2f\n", "Full Run Total (Wall)", mean_t.total_full_ms, min_t.total_full_ms, max_t.total_full_ms);
            }
            printf("  %-34s %10.2f %10.2f %10.2f\n", "Process CPU Time", mean_t.total_cpu_ms, min_t.total_cpu_ms, max_t.total_cpu_ms);

            qsort(file_timings, files.count, sizeof(FileTiming), cmp_file_timing_desc);
            size_t top_files = files.count < 10 ? files.count : 10;
            printf("\nTop %zu Slowest Files (%s):\n", top_files, frontend_name);
            for (size_t i = 0; i < top_files; i++) {
                if (frontend == FRONTEND_CLANG) {
                    double lc_ms = file_timings[i].libclang_parse_ms + file_timings[i].libclang_dispose_ms;
                    printf("  %2zu. %-44s %8.2f ms [libclang=%6.2f ms (p1-7=%6.2f, disp=%4.2f) | extract=%6.2f ms] (%zu entities%s)\n",
                           i + 1, file_timings[i].path, file_timings[i].wall_ms,
                           lc_ms, file_timings[i].libclang_parse_ms, file_timings[i].libclang_dispose_ms,
                           file_timings[i].imus_extract_ms,
                           file_timings[i].entities_added, file_timings[i].ok ? "" : ", FAILED");
                } else {
                    printf("  %2zu. %-44s %8.2f ms (%zu entities%s)\n",
                           i + 1, file_timings[i].path, file_timings[i].wall_ms,
                           file_timings[i].entities_added, file_timings[i].ok ? "" : ", FAILED");
                }
            }

            if (fn_count > 0) {
                qsort(fn_timings, fn_count, sizeof(FnTiming), cmp_fn_timing_desc);
                size_t top_fns = fn_count < 10 ? fn_count : 10;
                printf("\nTop %zu Slowest Functions (CFG + DFG + PDG):\n", top_fns);
                for (size_t i = 0; i < top_fns; i++) {
                    printf("  %2zu. %-36s %8.2f ms (CFG=%.2f, DFG=%.2f, PDG=%.2f) [BB=%zu, DFG=%zu, PDG=%zu/%zu]\n",
                           i + 1, fn_timings[i].name,
                           fn_timings[i].cfg_ms + fn_timings[i].dfg_ms + fn_timings[i].pdg_ms,
                           fn_timings[i].cfg_ms, fn_timings[i].dfg_ms, fn_timings[i].pdg_ms,
                           fn_timings[i].blocks, fn_timings[i].dfg_nodes,
                           fn_timings[i].pdg_nodes, fn_timings[i].pdg_edges);
                }
            }

            /* Serialize JSON entry for this frontend */
            if (json_out != NULL) {
                if (!(*io_first_json_entry)) fputs(",\n", json_out);
                *io_first_json_entry = false;
                fprintf(json_out, "    {\n      \"frontend\": ");
                write_json_escaped(json_out, frontend_name);
                fprintf(json_out, ",\n      \"complete\": %s,\n", summary.complete ? "true" : "false");
                fprintf(json_out,
                        "      \"structural\": {\n"
                        "        \"files_discovered\": %zu, \"headers\": %zu, \"sources\": %zu, \"files_ingested\": %zu, \"files_failed\": %zu, \"tus\": %zu,\n"
                        "        \"ir_entities\": %zu, \"types\": %zu, \"includes_total\": %zu, \"includes_resolved_project\": %d,\n"
                        "        \"reconciled_decls\": %d, \"resolved_call_edges\": %d, \"resolved_refs\": %d,\n"
                        "        \"function_defs\": %zu, \"function_decls\": %zu, \"structs\": %zu, \"typedefs\": %zu, \"call_exprs\": %zu, \"ref_exprs\": %zu,\n"
                        "        \"cfgs\": %zu, \"cfg_blocks\": %zu, \"cfg_edges\": %zu,\n"
                        "        \"dfgs\": %zu, \"dfg_nodes\": %zu, \"dfg_data_arcs\": %zu, \"dfg_mem_arcs\": %zu, \"dfg_mem_locs\": %zu,\n"
                        "        \"pdgs\": %zu, \"pdg_nodes\": %zu, \"pdg_data_edges\": %zu, \"pdg_mem_edges\": %zu, \"pdg_ctrl_edges\": %zu,\n"
                        "        \"twotier_files\": %zu, \"twotier_bytes\": %zu, \"legacy_files\": %zu, \"legacy_bytes\": %zu\n"
                        "      },\n",
                        summary.files_discovered, summary.headers_count, summary.sources_count,
                        summary.files_ingested, summary.files_failed, summary.tu_count,
                        summary.ir_entities, summary.type_nodes, summary.includes_total, summary.includes_resolved_project,
                        summary.reconciled_decls, summary.resolved_call_edges, summary.resolved_refs,
                        summary.fn_defs, summary.fn_decls, summary.struct_defs, summary.typedefs, summary.call_exprs, summary.ref_exprs,
                        summary.cfg_count, summary.cfg_blocks, summary.cfg_edges,
                        summary.dfg_count, summary.dfg_nodes, summary.dfg_data_arcs, summary.dfg_mem_arcs, summary.dfg_mem_locs,
                        summary.pdg_count, summary.pdg_nodes, summary.pdg_data_edges, summary.pdg_mem_edges, summary.pdg_ctrl_edges,
                        summary.twotier_files, summary.twotier_bytes, summary.legacy_files, summary.legacy_bytes);
                fprintf(json_out,
                        "      \"memory_mb\": { \"start_rss\": %.2f, \"end_rss\": %.2f, \"end_footprint\": %.2f, \"peak\": %.2f },\n",
                        (double)mem_start.rss_bytes / 1048576.0,
                        (double)mem_end.rss_bytes / 1048576.0,
                        (double)mem_end.footprint_bytes / 1048576.0,
                        (double)mem_end.peak_bytes / 1048576.0);
                fprintf(json_out,
                        "      \"mean_ms\": {\n"
                        "        \"discover\": %.3f, \"parse\": %.3f,\n"
                        "        \"parse_libclang\": %.3f, \"parse_libclang_phases1_7\": %.3f, \"parse_libclang_dispose\": %.3f,\n"
                        "        \"parse_imus_extract\": %.3f, \"parse_imus_ast_walk\": %.3f,\n"
                        "        \"parse_headers\": %.3f, \"parse_headers_libclang\": %.3f, \"parse_headers_extract\": %.3f,\n"
                        "        \"parse_sources\": %.3f, \"parse_sources_libclang\": %.3f, \"parse_sources_extract\": %.3f,\n"
                        "        \"include_resolve\": %.3f,\n"
                        "        \"reconcile_symbols\": %.3f, \"resolve_calls\": %.3f, \"resolve_references\": %.3f,\n"
                        "        \"cfg\": %.3f, \"dfg\": %.3f, \"pdg\": %.3f,\n"
                        "        \"export_twotier\": %.3f, \"export_legacy\": %.3f,\n"
                        "        \"total_core_wall\": %.3f, \"total_full_wall\": %.3f, \"total_cpu\": %.3f\n"
                        "      },\n",
                        mean_t.discover_ms, mean_t.parse_ms,
                        mean_t.parse_libclang_ms, mean_t.parse_libclang_phases1_7_ms, mean_t.parse_libclang_dispose_ms,
                        mean_t.parse_imus_extract_ms, mean_t.parse_imus_ast_walk_ms,
                        mean_t.parse_headers_ms, mean_t.parse_headers_libclang_ms, mean_t.parse_headers_extract_ms,
                        mean_t.parse_sources_ms, mean_t.parse_sources_libclang_ms, mean_t.parse_sources_extract_ms,
                        mean_t.include_res_ms,
                        mean_t.reconcile_sym_ms, mean_t.resolve_calls_ms, mean_t.resolve_refs_ms,
                        mean_t.cfg_ms, mean_t.dfg_ms, mean_t.pdg_ms,
                        mean_t.export_twotier_ms, mean_t.export_legacy_ms,
                        mean_t.total_core_ms, mean_t.total_full_ms, mean_t.total_cpu_ms);

                fputs("      \"slowest_files\": [\n", json_out);
                for (size_t i = 0; i < top_files; i++) {
                    fprintf(json_out, "        { \"path\": ");
                    write_json_escaped(json_out, file_timings[i].path);
                    fprintf(json_out,
                            ", \"wall_ms\": %.3f, \"libclang_ms\": %.3f, \"libclang_phases1_7_ms\": %.3f, \"libclang_dispose_ms\": %.3f, \"imus_extract_ms\": %.3f, \"entities\": %zu }%s\n",
                            file_timings[i].wall_ms,
                            file_timings[i].libclang_parse_ms + file_timings[i].libclang_dispose_ms,
                            file_timings[i].libclang_parse_ms,
                            file_timings[i].libclang_dispose_ms,
                            file_timings[i].imus_extract_ms,
                            file_timings[i].entities_added,
                            (i + 1 < top_files) ? "," : "");
                }
                fputs("      ],\n      \"slowest_functions\": [\n", json_out);
                size_t top_fns = fn_count < 10 ? fn_count : 10;
                for (size_t i = 0; i < top_fns; i++) {
                    fprintf(json_out, "        { \"name\": ");
                    write_json_escaped(json_out, fn_timings[i].name);
                    fprintf(json_out,
                            ", \"cfg_ms\": %.3f, \"dfg_ms\": %.3f, \"pdg_ms\": %.3f, \"blocks\": %zu, \"dfg_nodes\": %zu, \"pdg_nodes\": %zu, \"pdg_edges\": %zu }%s\n",
                            fn_timings[i].cfg_ms, fn_timings[i].dfg_ms, fn_timings[i].pdg_ms,
                            fn_timings[i].blocks, fn_timings[i].dfg_nodes,
                            fn_timings[i].pdg_nodes, fn_timings[i].pdg_edges,
                            (i + 1 < top_fns) ? "," : "");
                }
                fputs("      ]\n    }", json_out);
            }
        }

        for (size_t i = 0; i < pdg_count; i++) pdg_destroy(all_pdgs[i]);
        free(all_pdgs);
        free(fn_timings);
        free(file_timings);
        cfg_table_destroy(cfgs);
        dfg_table_destroy(dfgs);
        tu_table_destroy(tus);
        ir_destroy(ir);
        bench_file_list_free(&files);
    }

    free(timings);
    return 0;
}

static bool has_std_arg(const char* const* args, int count) {
    for (int i = 0; i < count; i++) {
        if (args[i] != NULL && strncmp(args[i], "-std=", 5) == 0) return true;
    }
    return false;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr,
                "usage: %s <project_root> <bench_out_dir> [--warmup=N] [--runs=N] "
                "[--frontend=clang|treesitter|both] [--strict] [--include-legacy] "
                "[--exclude-dir=NAME...] [clang_args...]\n",
                argv[0]);
        return EXIT_FAILURE;
    }

    const char* project_root = argv[1];
    const char* out_dir = argv[2];

    struct stat dir_st;
    if (stat(project_root, &dir_st) != 0 || !S_ISDIR(dir_st.st_mode)) {
        fprintf(stderr, "error: cannot access target project directory '%s': %s\n",
                project_root, strerror(errno));
        return EXIT_FAILURE;
    }

    size_t base_excl_count = sizeof(default_excluded_directories) / sizeof(default_excluded_directories[0]);
    const char** excl_dirs = (const char**)malloc((base_excl_count + (size_t)argc) * sizeof(*excl_dirs));
    const char** excl_files = (const char**)malloc(((size_t)argc + 1) * sizeof(*excl_files));
    const char** clang_args = (const char**)malloc(((size_t)argc + 6) * sizeof(*clang_args));
    if (excl_dirs == NULL || excl_files == NULL || clang_args == NULL) {
        free((void*)excl_dirs);
        free((void*)excl_files);
        free((void*)clang_args);
        return EXIT_FAILURE;
    }

    size_t excl_count = 0;
    size_t excl_file_count = 0;
    for (size_t i = 0; i < base_excl_count; i++) {
        excl_dirs[excl_count++] = default_excluded_directories[i];
    }

    int warmup_runs = 1;
    int measured_runs = 3;
    const char* frontend_mode = "both";
    bool strict_mode = false;
    bool include_legacy = false;
    int clang_arg_count = 0;

    for (int i = 3; i < argc; i++) {
        const char* arg = argv[i];
        if (strncmp(arg, "--warmup=", 9) == 0) {
            warmup_runs = atoi(arg + 9);
            if (warmup_runs < 0) warmup_runs = 0;
        } else if (strncmp(arg, "--runs=", 7) == 0) {
            measured_runs = atoi(arg + 7);
            if (measured_runs < 1) measured_runs = 1;
        } else if (strncmp(arg, "--frontend=", 11) == 0) {
            frontend_mode = arg + 11;
        } else if (strcmp(arg, "--strict") == 0) {
            strict_mode = true;
        } else if (strcmp(arg, "--include-legacy") == 0) {
            include_legacy = true;
        } else if (strncmp(arg, "--exclude-dir=", 14) == 0 && arg[14] != '\0') {
            excl_dirs[excl_count++] = arg + 14;
        } else if (strncmp(arg, "--exclude-file=", 15) == 0 && arg[15] != '\0') {
            excl_files[excl_file_count++] = arg + 15;
        } else {
            clang_args[clang_arg_count++] = arg;
        }
    }

    clang_args[clang_arg_count++] = "-D_GNU_SOURCE";
    clang_args[clang_arg_count++] = "-D_DEFAULT_SOURCE";
    clang_args[clang_arg_count++] = "-pthread";
    if (!has_std_arg(clang_args, clang_arg_count)) {
        clang_args[clang_arg_count++] = "-std=gnu11";
    }

    HostInfo host;
    detect_host_info(&host);

    printf("================================================================================\n");
    printf("IMUS C Analysis Pipeline Benchmark\n");
    printf("Host:   %s %s (%s) | CPU: %s (%ld logical cores) | RAM: %.2f GiB\n",
           host.os_name, host.os_release, host.arch, host.cpu_model,
           host.logical_cpus, (double)host.ram_bytes / (1024.0 * 1024.0 * 1024.0));
    printf("Target: %s -> %s\n", project_root, out_dir);
    printf("================================================================================\n");

    char json_path[PATH_MAX];
    snprintf(json_path, sizeof(json_path), "%s/pipeline_benchmark.json", out_dir);
    FILE* json_out = fopen(json_path, "w");
    if (json_out != NULL) {
        fputs("{\n  \"host\": {\n", json_out);
        fputs("    \"os\": ", json_out); write_json_escaped(json_out, host.os_name); fputs(",\n", json_out);
        fputs("    \"release\": ", json_out); write_json_escaped(json_out, host.os_release); fputs(",\n", json_out);
        fputs("    \"arch\": ", json_out); write_json_escaped(json_out, host.arch); fputs(",\n", json_out);
        fputs("    \"cpu_model\": ", json_out); write_json_escaped(json_out, host.cpu_model); fputs(",\n", json_out);
        fprintf(json_out, "    \"logical_cpus\": %ld,\n    \"ram_bytes\": %llu\n  },\n",
                host.logical_cpus, (unsigned long long)host.ram_bytes);
        fputs("  \"config\": {\n", json_out);
        fputs("    \"project_root\": ", json_out); write_json_escaped(json_out, project_root); fputs(",\n", json_out);
        fprintf(json_out, "    \"warmup_runs\": %d,\n    \"measured_runs\": %d,\n    \"strict\": %s,\n    \"include_legacy\": %s\n  },\n",
                warmup_runs, measured_runs, strict_mode ? "true" : "false", include_legacy ? "true" : "false");
        fputs("  \"frontends\": [\n", json_out);
    }

    bool first_json = true;
    int clang_rc = 0;
    int ts_rc = 0;
    bool run_clang = (strcmp(frontend_mode, "clang") == 0 || strcmp(frontend_mode, "both") == 0);
    bool run_ts = (strcmp(frontend_mode, "treesitter") == 0 || strcmp(frontend_mode, "both") == 0);

    if (run_clang) {
        clang_rc = run_frontend_benchmark(
            project_root, out_dir, "clang", FRONTEND_CLANG,
            clang_args, clang_arg_count, excl_dirs, excl_count, excl_files, excl_file_count,
            warmup_runs, measured_runs, strict_mode, include_legacy,
            json_out, &first_json
        );
    }

    if (run_ts) {
#ifdef IMUS_NO_TREESITTER
        printf("\n[skip] Tree-sitter libraries not installed on this host.\n");
#else
        ts_rc = run_frontend_benchmark(
            project_root, out_dir, "treesitter", FRONTEND_TREE_SITTER,
            clang_args, clang_arg_count, excl_dirs, excl_count, excl_files, excl_file_count,
            warmup_runs, measured_runs, strict_mode, include_legacy,
            json_out, &first_json
        );
#endif
    }

    if (json_out != NULL) {
        fputs("\n  ]\n}\n", json_out);
        fclose(json_out);
        printf("\nSaved C pipeline benchmark JSON -> %s\n", json_path);
    }

    free((void*)excl_dirs);
    free((void*)excl_files);
    free((void*)clang_args);

    if (strict_mode) {
        return (clang_rc == 0 && ts_rc == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    return (clang_rc == 0 || ts_rc == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
