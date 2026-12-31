#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#if !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif
#if !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif

#include "cli.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#ifndef CLI_DRY_RUN
#include "ir.h"
#include "ir_ingestion.h"
#include "cfg/cfg.h"
#include "dfg/dfg.h"
#include "export/analysis_json.h"
#include "../experiments/pdg_proto/pdg.h"
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define IMUS_VERSION_STRING "1.0.0"

#ifndef CLI_DRY_RUN
static const char *const kDefaultExcludedDirs[] = {
  "build",
  "build-lima",
  "CMakeFiles",
  "cmake-build-debug",
  "cmake-build-release",
  "experiments",
  "venv",
  "node_modules",
  "third_party",
  "vendor",
  ".imus"
};
#endif

static int cli_ascii_strcasecmp(const char *a, const char *b) {
  while (*a != '\0' && *b != '\0') {
    int ca = tolower((unsigned char)*a);
    int cb = tolower((unsigned char)*b);
    if (ca != cb) {
      return ca - cb;
    }
    a++;
    b++;
  }
  return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static bool cli_is_valid_frontend(const char *frontend) {
  if (frontend == NULL || frontend[0] == '\0') {
    return false;
  }
  return cli_ascii_strcasecmp(frontend, "clang") == 0 ||
         cli_ascii_strcasecmp(frontend, "treesitter") == 0;
}

static bool cli_is_valid_analysis_level(const char *level) {
  if (level == NULL || level[0] == '\0') {
    return false;
  }
  return cli_ascii_strcasecmp(level, "L0") == 0 ||
         cli_ascii_strcasecmp(level, "L1") == 0 ||
         cli_ascii_strcasecmp(level, "L2") == 0 ||
         cli_ascii_strcasecmp(level, "L3") == 0;
}

#ifndef CLI_DRY_RUN
static int cli_parse_level_number(const char *level) {
  if (level == NULL || level[0] == '\0') {
    return 3;
  }
  if (cli_ascii_strcasecmp(level, "L0") == 0) return 0;
  if (cli_ascii_strcasecmp(level, "L1") == 0) return 1;
  if (cli_ascii_strcasecmp(level, "L2") == 0) return 2;
  return 3;
}
#endif

static int cli_validate_config(const CLIConfig *configuration) {
  if (configuration == NULL) {
    return 1;
  }

  if (configuration->directory == NULL || configuration->directory[0] == '\0') {
    fprintf(stderr, "Error: target directory must not be empty\n");
    return 1;
  }

  struct stat dir_st;
  if (stat(configuration->directory, &dir_st) != 0) {
    fprintf(stderr, "Error: cannot access target directory '%s': %s\n",
            configuration->directory, strerror(errno));
    return 1;
  }
  if (!S_ISDIR(dir_st.st_mode)) {
    fprintf(stderr, "Error: target path '%s' is not a directory\n",
            configuration->directory);
    return 1;
  }

  if (configuration->output_directory != NULL &&
      configuration->output_directory[0] == '\0') {
    fprintf(stderr, "Error: output directory must not be empty\n");
    return 1;
  }

  if (!cli_is_valid_frontend(configuration->frontend)) {
    fprintf(stderr,
            "Error: unsupported frontend '%s' (expected 'clang' or 'treesitter')\n",
            configuration->frontend ? configuration->frontend : "(null)");
    return 1;
  }

  if (!cli_is_valid_analysis_level(configuration->analysis_level)) {
    fprintf(stderr,
            "Error: invalid analysis level '%s' (expected L0, L1, L2, or L3)\n",
            configuration->analysis_level ? configuration->analysis_level : "(null)");
    return 1;
  }

  if (configuration->compile_commands != NULL) {
    if (configuration->compile_commands[0] == '\0') {
      fprintf(stderr, "Error: compile_commands path must not be empty\n");
      return 1;
    }
    struct stat cc_st;
    if (stat(configuration->compile_commands, &cc_st) != 0) {
      fprintf(stderr, "Error: cannot access compile_commands file '%s': %s\n",
              configuration->compile_commands, strerror(errno));
      return 1;
    }
    if (!S_ISREG(cc_st.st_mode)) {
      fprintf(stderr, "Error: compile_commands path '%s' is not a regular file\n",
              configuration->compile_commands);
      return 1;
    }
  }

  return 0;
}

void init_default_config(CLIConfig *configuration) {
  if (configuration == NULL) {
    return;
  }

  configuration->directory = ".";
  configuration->output_directory = NULL;
  configuration->frontend = "clang";
  configuration->include_patterns = NULL;
  configuration->exclude_patterns = NULL;
  configuration->compile_commands = NULL;

  configuration->include_tests = false;
  configuration->analysis_level = "L3";
  configuration->no_call_graph = false;
  configuration->no_reconcile = false;
  configuration->allow_partial_reconcile = true;
  configuration->verbose = false;
  configuration->quiet = false;
}

void init_default_visualize_config(VisualizeConfig *configuration) {
  if (configuration == NULL) {
    return;
  }
  configuration->input_path = ".imus";
  configuration->host = "127.0.0.1";
  configuration->port = 8080;
  configuration->no_open = false;
  configuration->quiet = false;
}

#ifndef CLI_DRY_RUN

typedef struct {
  char **items;
  size_t count;
  size_t capacity;
} CliStrList;

static void cli_strlist_free(CliStrList *list) {
  if (list == NULL) return;
  for (size_t i = 0; i < list->count; i++) {
    free(list->items[i]);
  }
  free(list->items);
  list->items = NULL;
  list->count = 0;
  list->capacity = 0;
}

static int cli_strlist_push(CliStrList *list, const char *s) {
  if (list->count == list->capacity) {
    size_t ncap = list->capacity == 0 ? 16 : list->capacity * 2;
    char **grown = (char **)realloc(list->items, ncap * sizeof(*grown));
    if (grown == NULL) return -1;
    list->items = grown;
    list->capacity = ncap;
  }
  char *copy = strdup(s);
  if (copy == NULL) return -1;
  list->items[list->count++] = copy;
  return 0;
}

static bool cli_is_excluded_name(const char *name, const char *const *excl, size_t excl_count) {
  for (size_t i = 0; i < excl_count; i++) {
    if (excl[i] != NULL && strcmp(name, excl[i]) == 0) {
      return true;
    }
  }
  return false;
}

static bool cli_strlist_contains(const CliStrList *list, const char *s) {
  for (size_t i = 0; i < list->count; i++) {
    if (list->items[i] != NULL && strcmp(list->items[i], s) == 0) {
      return true;
    }
  }
  return false;
}

static int cli_strlist_push_unique(CliStrList *list, const char *s) {
  if (cli_strlist_contains(list, s)) return 0;
  return cli_strlist_push(list, s);
}

static bool cli_strlist_contains_pair(const CliStrList *list, const char *a, const char *b) {
  for (size_t i = 0; i + 1 < list->count; i++) {
    if (list->items[i] != NULL && list->items[i + 1] != NULL &&
        strcmp(list->items[i], a) == 0 && strcmp(list->items[i + 1], b) == 0) {
      return true;
    }
  }
  return false;
}

static int cli_strlist_push_pair_unique(CliStrList *list, const char *a, const char *b) {
  if (cli_strlist_contains_pair(list, a, b)) return 0;
  if (cli_strlist_push(list, a) != 0) return -1;
  return cli_strlist_push(list, b);
}

static bool cli_is_system_libc_header_name(const char *name) {
  static const char *const kSysHeaders[] = {
    "assert.h", "ctype.h", "errno.h", "fcntl.h", "float.h",
    "inttypes.h", "limits.h", "locale.h", "math.h", "pthread.h",
    "setjmp.h", "signal.h", "stdarg.h", "stdbool.h", "stddef.h",
    "stdint.h", "stdio.h", "stdlib.h", "string.h", "strings.h",
    "time.h", "unistd.h", "wchar.h", "wctype.h"
  };
  for (size_t i = 0; i < sizeof(kSysHeaders) / sizeof(kSysHeaders[0]); i++) {
    if (strcmp(name, kSysHeaders[i]) == 0) {
      return true;
    }
  }
  return false;
}

static bool cli_has_h_extension(const char *name) {
  size_t len = strlen(name);
  return len > 2 && strcmp(name + len - 2, ".h") == 0;
}

static bool cli_dir_has_git_marker(const char *dir_path) {
  char git_path[PATH_MAX];
  int n = snprintf(git_path, sizeof(git_path), "%s/.git", dir_path);
  if (n < 0 || (size_t)n >= sizeof(git_path)) {
    return false;
  }
  struct stat st;
  return lstat(git_path, &st) == 0;
}

static void cli_collect_include_dirs_ex(
  const char *dir_path,
  int depth,
  bool root_is_git_repo,
  const char *const *excl_dirs,
  size_t excl_count,
  CliStrList *out_args,
  size_t *nested_repo_count
) {
  /*
   * When analyzing a multi-repo parent workspace (root has no .git), never auto-pool
   * nested repositories' include directories into shared global clang_args. Otherwise
   * sibling repos cross-contaminate each other's #include search paths.
   */
  if (!root_is_git_repo && depth > 0 && cli_dir_has_git_marker(dir_path)) {
    if (nested_repo_count != NULL) {
      (*nested_repo_count)++;
    }
    return;
  }

  DIR *d = opendir(dir_path);
  if (d == NULL) return;

  bool has_headers = false;
  bool shadows_libc = false;
  CliStrList subdirs = {0};

  struct dirent *ent;
  while ((ent = readdir(d)) != NULL) {
    if (ent->d_name[0] == '.') continue;
    if (cli_is_excluded_name(ent->d_name, excl_dirs, excl_count)) continue;

    char child[PATH_MAX];
    int cn = snprintf(child, sizeof(child), "%s/%s", dir_path, ent->d_name);
    if (cn < 0 || (size_t)cn >= sizeof(child)) continue;

    struct stat st;
    if (lstat(child, &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) {
      (void)cli_strlist_push(&subdirs, child);
    } else if (S_ISREG(st.st_mode) && cli_has_h_extension(ent->d_name)) {
      has_headers = true;
      if (cli_is_system_libc_header_name(ent->d_name)) {
        shadows_libc = true;
      }
    }
  }
  closedir(d);

  /*
   * Never auto-add bundled libc/WASM shim directories (e.g. ext/wasm/libc/include/time.h)
   * that would shadow host /usr/include headers.
   * Use -I for the repository root and top-level include/; use -idirafter for deeper
   * subdirectories so system headers always resolve first.
   */
  if (!shadows_libc && (depth == 0 || has_headers)) {
    const char *base = strrchr(dir_path, '/');
    base = (base != NULL) ? base + 1 : dir_path;
    bool use_front_I = (depth == 0) || (depth == 1 && strcmp(base, "include") == 0);
    if (use_front_I) {
      char flag[PATH_MAX + 3];
      int n = snprintf(flag, sizeof(flag), "-I%s", dir_path);
      if (n > 0 && (size_t)n < sizeof(flag)) {
        (void)cli_strlist_push_unique(out_args, flag);
      }
    } else {
      (void)cli_strlist_push_pair_unique(out_args, "-idirafter", dir_path);
    }
  }

  for (size_t i = 0; i < subdirs.count; i++) {
    cli_collect_include_dirs_ex(
      subdirs.items[i],
      depth + 1,
      root_is_git_repo,
      excl_dirs,
      excl_count,
      out_args,
      nested_repo_count
    );
  }
  cli_strlist_free(&subdirs);
}

static void cli_collect_include_dirs(
  const char *dir_path,
  const char *const *excl_dirs,
  size_t excl_count,
  CliStrList *out_args
) {
  bool root_is_git_repo = cli_dir_has_git_marker(dir_path);
  size_t nested_repo_count = 0;
  cli_collect_include_dirs_ex(
    dir_path,
    0,
    root_is_git_repo,
    excl_dirs,
    excl_count,
    out_args,
    &nested_repo_count
  );
  if (!root_is_git_repo && nested_repo_count > 1) {
    fprintf(
      stderr,
      "Note: detected %zu nested git repositories under '%s'; isolating auto-discovered include paths and symbol resolution per repository.\n",
      nested_repo_count,
      dir_path
    );
  }
}

/* Minimal JSON string reader for compile_commands.json extraction */
static const char *cli_json_skip_ws(const char *p) {
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  return p;
}

static const char *cli_json_read_string(const char *p, char *buf, size_t buf_sz) {
  if (*p != '"') return NULL;
  p++;
  size_t out = 0;
  while (*p != '\0' && *p != '"') {
    char c = *p++;
    if (c == '\\' && *p != '\0') {
      char esc = *p++;
      switch (esc) {
        case 'n': c = '\n'; break;
        case 'r': c = '\r'; break;
        case 't': c = '\t'; break;
        case '"': c = '"'; break;
        case '\\': c = '\\'; break;
        case '/': c = '/'; break;
        default: c = esc; break;
      }
    }
    if (out + 1 < buf_sz) {
      buf[out++] = c;
    }
  }
  buf[out] = '\0';
  if (*p == '"') p++;
  return p;
}

static void cli_resolve_cc_dir_path(
  const char *entry_dir,
  const char *raw_path,
  char *out,
  size_t out_sz
) {
  if (raw_path[0] == '/' || entry_dir == NULL || entry_dir[0] == '\0') {
    snprintf(out, out_sz, "%s", raw_path);
  } else {
    snprintf(out, out_sz, "%s/%s", entry_dir, raw_path);
  }
}

static void cli_ingest_cc_arg_tokens(
  const char *entry_dir,
  char *const *tokens,
  size_t count,
  CliStrList *out_args,
  bool *out_saw_std
) {
  for (size_t i = 0; i < count; i++) {
    const char *tok = tokens[i];
    if (tok == NULL || tok[0] == '\0') continue;

    if (strncmp(tok, "-I", 2) == 0) {
      const char *val = tok + 2;
      if (val[0] == '\0' && i + 1 < count) val = tokens[++i];
      if (val[0] != '\0') {
        char resolved[PATH_MAX];
        cli_resolve_cc_dir_path(entry_dir, val, resolved, sizeof(resolved));
        char flag[PATH_MAX + 3];
        int n = snprintf(flag, sizeof(flag), "-I%s", resolved);
        if (n > 0 && (size_t)n < sizeof(flag)) {
          (void)cli_strlist_push_unique(out_args, flag);
        }
      }
    } else if (strcmp(tok, "-isystem") == 0 || strcmp(tok, "-iquote") == 0 ||
               strcmp(tok, "-idirafter") == 0) {
      if (i + 1 < count && tokens[i + 1][0] != '\0') {
        char resolved[PATH_MAX];
        cli_resolve_cc_dir_path(entry_dir, tokens[i + 1], resolved, sizeof(resolved));
        (void)cli_strlist_push_pair_unique(out_args, tok, resolved);
        i++;
      }
    } else if (strncmp(tok, "-D", 2) == 0 || strncmp(tok, "-U", 2) == 0) {
      if (tok[2] != '\0') {
        (void)cli_strlist_push_unique(out_args, tok);
      } else if (i + 1 < count && tokens[i + 1][0] != '\0') {
        char flag[512];
        int n = snprintf(flag, sizeof(flag), "%c%c%s", tok[0], tok[1], tokens[i + 1]);
        if (n > 0 && (size_t)n < sizeof(flag)) {
          (void)cli_strlist_push_unique(out_args, flag);
        }
        i++;
      }
    } else if (strncmp(tok, "-std=", 5) == 0) {
      if (out_saw_std != NULL && !*out_saw_std) {
        (void)cli_strlist_push_unique(out_args, tok);
        *out_saw_std = true;
      }
    }
  }
}

static void cli_split_shell_command(const char *cmd, CliStrList *out_tokens) {
  const char *p = cmd;
  char tok[PATH_MAX];
  while (*p != '\0') {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p == '\0') break;
    size_t len = 0;
    char quote = '\0';
    while (*p != '\0') {
      char c = *p;
      if (quote == '\0') {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') break;
        if (c == '\'' || c == '"') {
          quote = c;
          p++;
          continue;
        }
        if (c == '\\' && p[1] != '\0') {
          p++;
          c = *p;
        }
      } else {
        if (c == quote) {
          quote = '\0';
          p++;
          continue;
        }
        if (quote == '"' && c == '\\' && p[1] != '\0') {
          p++;
          c = *p;
        }
      }
      if (len + 1 < sizeof(tok)) tok[len++] = c;
      p++;
    }
    tok[len] = '\0';
    (void)cli_strlist_push(out_tokens, tok);
  }
}

/*
 * Extract deduplicated project-wide -I / -isystem / -iquote / -idirafter / -D / -U / -std=
 * flags from a Clang JSON Compilation Database (compile_commands.json).
 */
static int cli_load_compile_commands(
  const char *cc_path,
  CliStrList *out_args,
  bool *out_saw_std
) {
  FILE *fp = fopen(cc_path, "rb");
  if (fp == NULL) return -1;
  if (fseek(fp, 0, SEEK_END) != 0) {
    fclose(fp);
    return -1;
  }
  long fsz = ftell(fp);
  if (fsz < 0 || fseek(fp, 0, SEEK_SET) != 0) {
    fclose(fp);
    return -1;
  }
  char *buf = (char *)malloc((size_t)fsz + 1);
  if (buf == NULL) {
    fclose(fp);
    return -1;
  }
  size_t nread = fread(buf, 1, (size_t)fsz, fp);
  fclose(fp);
  buf[nread] = '\0';

  const char *p = buf;
  while (*p != '\0') {
    while (*p != '\0' && *p != '{') p++;
    if (*p != '{') break;
    p++;

    char entry_dir[PATH_MAX] = {0};
    CliStrList entry_tokens = {0};

    while (*p != '\0' && *p != '}') {
      p = cli_json_skip_ws(p);
      if (*p == '}') break;
      if (*p == ',') {
        p++;
        continue;
      }
      if (*p != '"') {
        p++;
        continue;
      }

      char key[64];
      p = cli_json_read_string(p, key, sizeof(key));
      if (p == NULL) break;
      p = cli_json_skip_ws(p);
      if (*p == ':') p++;
      p = cli_json_skip_ws(p);

      if (strcmp(key, "directory") == 0 && *p == '"') {
        p = cli_json_read_string(p, entry_dir, sizeof(entry_dir));
        if (p == NULL) break;
      } else if (strcmp(key, "command") == 0 && *p == '"') {
        size_t cap = 16384;
        char *cmd = (char *)malloc(cap);
        if (cmd != NULL) {
          p = cli_json_read_string(p, cmd, cap);
          if (p != NULL) {
            cli_split_shell_command(cmd, &entry_tokens);
          }
          free(cmd);
          if (p == NULL) break;
        }
      } else if (strcmp(key, "arguments") == 0 && *p == '[') {
        p++;
        while (*p != '\0' && *p != ']') {
          p = cli_json_skip_ws(p);
          if (*p == ']') break;
          if (*p == ',') {
            p++;
            continue;
          }
          if (*p == '"') {
            char arg[PATH_MAX];
            p = cli_json_read_string(p, arg, sizeof(arg));
            if (p == NULL) break;
            (void)cli_strlist_push(&entry_tokens, arg);
          } else {
            p++;
          }
        }
        if (*p == ']') p++;
      } else if (*p == '"') {
        char discard[256];
        p = cli_json_read_string(p, discard, sizeof(discard));
        if (p == NULL) break;
      } else if (*p == '[') {
        int depth = 1;
        p++;
        while (*p != '\0' && depth > 0) {
          if (*p == '"') {
            char discard[64];
            p = cli_json_read_string(p, discard, sizeof(discard));
            if (p == NULL) break;
          } else {
            if (*p == '[') depth++;
            else if (*p == ']') depth--;
            p++;
          }
        }
      } else {
        while (*p != '\0' && *p != ',' && *p != '}') p++;
      }
    }
    if (*p == '}') p++;

    if (entry_tokens.count > 0) {
      cli_ingest_cc_arg_tokens(
        entry_dir,
        entry_tokens.items,
        entry_tokens.count,
        out_args,
        out_saw_std
      );
    }
    cli_strlist_free(&entry_tokens);
  }

  free(buf);
  return 0;
}

static int cli_mkdir_p(const char *path) {
  char tmp[PATH_MAX];
  int n = snprintf(tmp, sizeof(tmp), "%s", path);
  if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;

  for (char *p = tmp + 1; *p != '\0'; p++) {
    if (*p == '/') {
      *p = '\0';
      if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        return -1;
      }
      *p = '/';
    }
  }
  if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
    return -1;
  }
  return 0;
}

#endif /* !CLI_DRY_RUN */

int run_analysis_pipeline(CLIConfig *configuration) {
  if (cli_validate_config(configuration) != 0) {
    return 1;
  }

  char default_out[PATH_MAX];
  const char *effective_out = configuration->output_directory;
  if (effective_out == NULL) {
    if (strcmp(configuration->directory, ".") == 0) {
      snprintf(default_out, sizeof(default_out), ".imus");
    } else {
      snprintf(default_out, sizeof(default_out), "%s/.imus", configuration->directory);
    }
    effective_out = default_out;
  }

  if (!configuration->quiet) {
    printf("Starting IMUS...\n");
    printf("----------------------------------\n");
    printf("Target Directory: %s\n", configuration->directory);
    printf("Output Directory: %s\n", effective_out);
    printf("Frontend: %s\n", configuration->frontend);
    printf("Analysis level: %s\n", configuration->analysis_level);

    if (configuration->verbose) {
      printf("Include tests: %s\n", configuration->include_tests ? "YES" : "NO");
      printf("Cross File reconciliation: %s\n",
             configuration->no_reconcile ? "DISABLED" : "ENABLED");
      printf("Call Graph resolution: %s\n",
             configuration->no_call_graph ? "DISABLED" : "ENABLED");
      if (configuration->compile_commands != NULL) {
        printf("Compile commands: %s\n", configuration->compile_commands);
      }
      if (configuration->include_patterns != NULL) {
        printf("Include pattern: %s\n", configuration->include_patterns);
      }
      if (configuration->exclude_patterns != NULL) {
        printf("Exclude pattern: %s\n", configuration->exclude_patterns);
      }
    }
  }

#ifdef CLI_DRY_RUN
  if (!configuration->quiet) {
    printf("----------------------------------\n");
    printf("Analysis Completed.\n");
  }
  return 0;
#else
  FrontendKind frontend = cli_ascii_strcasecmp(configuration->frontend, "treesitter") == 0
    ? FRONTEND_TREE_SITTER
    : FRONTEND_CLANG;
  int level_num = cli_parse_level_number(configuration->analysis_level);

#ifdef IMUS_NO_TREESITTER
  if (frontend == FRONTEND_TREE_SITTER) {
    fprintf(stderr, "Error: Tree-sitter frontend is not enabled in this build (use -f clang)\n");
    return 1;
  }
#endif

  if (cli_mkdir_p(effective_out) != 0) {
    fprintf(stderr, "Error: could not create output directory '%s': %s\n",
            effective_out, strerror(errno));
    return 1;
  }

  if (configuration->include_patterns != NULL && configuration->include_patterns[0] != '\0' &&
      !configuration->quiet) {
    fprintf(stderr, "Warning: --include is not yet implemented and will be ignored.\n");
  }

  /* Assemble excluded directory list */
  CliStrList excl_list = {0};
  size_t base_excl = sizeof(kDefaultExcludedDirs) / sizeof(kDefaultExcludedDirs[0]);
  for (size_t i = 0; i < base_excl; i++) {
    if (cli_strlist_push(&excl_list, kDefaultExcludedDirs[i]) != 0) {
      cli_strlist_free(&excl_list);
      return 1;
    }
  }
  if (!configuration->include_tests) {
    if (cli_strlist_push(&excl_list, "tests") != 0 ||
        cli_strlist_push(&excl_list, "test") != 0) {
      cli_strlist_free(&excl_list);
      return 1;
    }
  }
  if (configuration->exclude_patterns != NULL && configuration->exclude_patterns[0] != '\0') {
    char *copy = strdup(configuration->exclude_patterns);
    if (copy != NULL) {
      char *tok = strtok(copy, ",");
      while (tok != NULL) {
        while (*tok == ' ' || *tok == '\t') tok++;
        if (*tok != '\0') {
          (void)cli_strlist_push(&excl_list, tok);
        }
        tok = strtok(NULL, ",");
      }
      free(copy);
    }
  }

  /* Collect compile_commands.json flags (if provided), project include dirs, and C11/POSIX defaults */
  CliStrList clang_args = {0};
  bool cc_saw_std = false;
  if (configuration->compile_commands != NULL) {
    if (cli_load_compile_commands(configuration->compile_commands, &clang_args, &cc_saw_std) != 0) {
      fprintf(stderr, "Warning: failed to read compile_commands file '%s'\n",
              configuration->compile_commands);
    }
  }
  cli_collect_include_dirs(
    configuration->directory,
    (const char *const *)excl_list.items,
    excl_list.count,
    &clang_args
  );
#ifdef IMUS_CLI_EXTRA_INCLUDE
  if (IMUS_CLI_EXTRA_INCLUDE[0] != '\0') {
    (void)cli_strlist_push_unique(&clang_args, IMUS_CLI_EXTRA_INCLUDE);
  }
#endif
  (void)cli_strlist_push_unique(&clang_args, "-D_GNU_SOURCE");
  (void)cli_strlist_push_unique(&clang_args, "-D_DEFAULT_SOURCE");
  (void)cli_strlist_push_unique(&clang_args, "-pthread");
  if (!cc_saw_std) {
    (void)cli_strlist_push_unique(&clang_args, "-std=gnu11");
  }

  IR *ir = ir_create();
  TUTable *tus = tu_table_create();
  if (ir == NULL || tus == NULL) {
    fprintf(stderr, "Error: failed to allocate IR/TUTable\n");
    tu_table_destroy(tus);
    ir_destroy(ir);
    cli_strlist_free(&clang_args);
    cli_strlist_free(&excl_list);
    return 1;
  }

  IRIngestionConfig ing_cfg = ir_ingestion_default_config(frontend);
  ing_cfg.tu_table = tus;
  ing_cfg.auto_reconcile = (!configuration->no_reconcile && level_num >= 1);
  ing_cfg.auto_resolve_calls = (!configuration->no_call_graph && !configuration->no_reconcile && level_num >= 1);
  ing_cfg.allow_partial_reconcile = configuration->allow_partial_reconcile;
  ing_cfg.fallback_to_treesitter = (frontend == FRONTEND_CLANG);
  ing_cfg.clang_args = (const char *const *)clang_args.items;
  ing_cfg.num_clang_args = (int)clang_args.count;
  ing_cfg.excluded_directory_names = (const char *const *)excl_list.items;
  ing_cfg.excluded_directory_count = excl_list.count;

  if (!configuration->quiet) {
    printf("[1/4] Discovering & ingesting source files...\n");
    fflush(stdout);
  }
  IRIngestionReport report = {0};
  int ing_rc = ir_ingest_directory_report(ir, configuration->directory, &ing_cfg, &report);

  if (report.discovered_files == 0) {
    fprintf(stderr, "Error: no .c or .h files discovered under '%s'\n", configuration->directory);
    tu_table_destroy(tus);
    ir_destroy(ir);
    cli_strlist_free(&clang_args);
    cli_strlist_free(&excl_list);
    return 1;
  }

  if (report.ingested_files == 0) {
    fprintf(stderr, "Error: 0/%zu files ingested (failed=%zu)\n",
            report.discovered_files, report.failed_files);
    tu_table_destroy(tus);
    ir_destroy(ir);
    cli_strlist_free(&clang_args);
    cli_strlist_free(&excl_list);
    return 1;
  }

  bool is_complete = (ing_rc >= 0 && report.complete && report.failed_files == 0);
  bool postproc_ran = (is_complete || (configuration->allow_partial_reconcile && report.postprocessing_complete));
  if (!is_complete && !configuration->quiet) {
    if (postproc_ran) {
      fprintf(stderr,
              "Warning: partial ingestion (%zu/%zu files ingested, %zu failed); "
              "ran best-effort cross-file reconciliation on available files.\n",
              report.ingested_files, report.discovered_files, report.failed_files);
    } else {
      fprintf(stderr,
              "Warning: partial ingestion (%zu/%zu files ingested, %zu failed); "
              "exporting available graphs without full cross-file reconciliation "
              "(pass --allow-partial-reconcile to enable).\n",
              report.ingested_files, report.discovered_files, report.failed_files);
    }
  }

  size_t fn_count = 0;
  for (EntityID eid = 1; eid <= ir_entity_count(ir); eid++) {
    const IREntity *e = ir_get_entity_const(ir, eid);
    if (e != NULL && e->type == IR_TYPE_FUNCTION_DEF) {
      fn_count++;
    }
  }

  CFGTable *cfgs = NULL;
  DFGTable *dfgs = NULL;
  PDG **all_pdgs = NULL;
  size_t pdg_count = 0;

  if (level_num >= 2 && fn_count > 0) {
    if (!configuration->quiet) {
      printf("[2/4] Building CFGs & DFGs for %zu functions...\n", fn_count);
      fflush(stdout);
    }
    cfgs = cfg_table_create();
    dfgs = dfg_table_create();
    if (cfgs == NULL || dfgs == NULL) {
      fprintf(stderr, "Error: failed to allocate CFG/DFG tables\n");
      cfg_table_destroy(cfgs);
      dfg_table_destroy(dfgs);
      tu_table_destroy(tus);
      ir_destroy(ir);
      cli_strlist_free(&clang_args);
      cli_strlist_free(&excl_list);
      return 1;
    }

    if (cfg_table_build_from_ir(cfgs, ir) < 0 ||
        dfg_table_build_from_ir(dfgs, ir, cfgs) < 0) {
      fprintf(stderr, "Error: CFG/DFG construction failed\n");
      cfg_table_destroy(cfgs);
      dfg_table_destroy(dfgs);
      tu_table_destroy(tus);
      ir_destroy(ir);
      cli_strlist_free(&clang_args);
      cli_strlist_free(&excl_list);
      return 1;
    }

    if (level_num >= 3 && cfg_table_count(cfgs) > 0) {
      if (!configuration->quiet) {
        printf("[3/4] Building & validating PDGs for %zu functions...\n", cfg_table_count(cfgs));
        fflush(stdout);
      }
      all_pdgs = (PDG **)calloc(cfg_table_count(cfgs), sizeof(*all_pdgs));
      if (all_pdgs != NULL) {
        for (EntityID eid = 1; eid <= ir_entity_count(ir); eid++) {
          const IREntity *e = ir_get_entity_const(ir, eid);
          if (e == NULL || e->type != IR_TYPE_FUNCTION_DEF) continue;
          const CFG *f_cfg = cfg_table_get_for_function(cfgs, eid);
          const DFG *f_dfg = dfg_table_get_for_function(dfgs, eid);
          if (f_cfg == NULL || f_dfg == NULL) continue;
          PDG *f_pdg = pdg_build_function(ir, f_cfg, f_dfg);
          if (f_pdg != NULL && pdg_validate(f_pdg, ir, f_cfg, f_dfg, NULL) == 0) {
            all_pdgs[pdg_count++] = f_pdg;
          } else {
            pdg_destroy(f_pdg);
          }
        }
      }
    }
  }

  AnalysisExportOptions export_opts = analysis_export_default_options();
  export_opts.project_root = configuration->directory;
  export_opts.analysis_level = configuration->analysis_level;
  export_opts.symbols_reconciled = (postproc_ran && ing_cfg.auto_reconcile);
  export_opts.calls_resolved = (postproc_ran && ing_cfg.auto_resolve_calls);

  if (!configuration->quiet) {
    printf("[4/4] Exporting two-tier JSON to '%s'...\n", effective_out);
    fflush(stdout);
  }
  int exp_rc = analysis_export_directory(
    effective_out,
    ir,
    tus,
    cfgs,
    dfgs,
    (const PDG *const *)all_pdgs,
    pdg_count,
    &export_opts
  );

  if (exp_rc != 0) {
    fprintf(stderr, "Error: failed to export analysis JSON to '%s'\n", effective_out);
  } else if (!configuration->quiet) {
    if (report.fallback_files > 0) {
      printf("Files: %zu/%zu ingested (%s, ts-fallback=%zu) | Entities: %zu | Functions: %zu\n",
             report.ingested_files,
             report.discovered_files,
             is_complete ? "COMPLETE" : "PARTIAL",
             report.fallback_files,
             ir_entity_count(ir),
             fn_count);
    } else {
      printf("Files: %zu/%zu ingested (%s) | Entities: %zu | Functions: %zu\n",
             report.ingested_files,
             report.discovered_files,
             is_complete ? "COMPLETE" : "PARTIAL",
             ir_entity_count(ir),
             fn_count);
    }
    if (level_num >= 2) {
      printf("Graphs: CFGs=%zu | DFGs=%zu | PDGs=%zu\n",
             cfgs ? cfg_table_count(cfgs) : 0,
             dfgs ? dfg_table_count(dfgs) : 0,
             pdg_count);
    }
    printf("Exported: %s/project.analysis.json\n", effective_out);
    printf("----------------------------------\n");
    printf("Analysis Completed. Run 'imus visualize%s%s' to explore.\n",
           configuration->output_directory != NULL ? " -i " : "",
           configuration->output_directory != NULL ? configuration->output_directory : "");
  }

  for (size_t i = 0; i < pdg_count; i++) pdg_destroy(all_pdgs[i]);
  free(all_pdgs);
  cfg_table_destroy(cfgs);
  dfg_table_destroy(dfgs);
  tu_table_destroy(tus);
  ir_destroy(ir);
  cli_strlist_free(&clang_args);
  cli_strlist_free(&excl_list);

  return exp_rc == 0 ? 0 : 1;
#endif /* CLI_DRY_RUN */
}

static int resolve_visualize_target(
  const char *input_path,
  char *out_data_dir,
  size_t data_dir_cap,
  char *out_json_name,
  size_t json_name_cap
) {
  if (input_path == NULL || input_path[0] == '\0') {
    fprintf(stderr, "Error: visualize input path must not be empty\n");
    return 1;
  }

  struct stat st;
  if (stat(input_path, &st) != 0) {
    fprintf(stderr, "Error: cannot access '%s': %s\n", input_path, strerror(errno));
    if (strcmp(input_path, ".imus") == 0) {
      fprintf(stderr, "Hint: run 'imus analyse' first to generate analysis graphs.\n");
    }
    return 1;
  }

  char abs_path[PATH_MAX];
  if (realpath(input_path, abs_path) == NULL) {
    snprintf(abs_path, sizeof(abs_path), "%s", input_path);
  }

  if (S_ISREG(st.st_mode)) {
    const char *slash = strrchr(abs_path, '/');
    if (slash == NULL) {
      snprintf(out_data_dir, data_dir_cap, ".");
      snprintf(out_json_name, json_name_cap, "%s", abs_path);
    } else {
      size_t dlen = (size_t)(slash - abs_path);
      if (dlen == 0) dlen = 1;
      if (dlen >= data_dir_cap) dlen = data_dir_cap - 1;
      memcpy(out_data_dir, abs_path, dlen);
      out_data_dir[dlen] = '\0';
      snprintf(out_json_name, json_name_cap, "%s", slash + 1);
    }
    return 0;
  }

  if (S_ISDIR(st.st_mode)) {
    char candidate[PATH_MAX];
    struct stat cst;

    snprintf(candidate, sizeof(candidate), "%s/project.analysis.json", abs_path);
    if (stat(candidate, &cst) == 0 && S_ISREG(cst.st_mode)) {
      snprintf(out_data_dir, data_dir_cap, "%s", abs_path);
      snprintf(out_json_name, json_name_cap, "project.analysis.json");
      return 0;
    }

    snprintf(candidate, sizeof(candidate), "%s/clang/project.analysis.json", abs_path);
    if (stat(candidate, &cst) == 0 && S_ISREG(cst.st_mode)) {
      snprintf(out_data_dir, data_dir_cap, "%s/clang", abs_path);
      snprintf(out_json_name, json_name_cap, "project.analysis.json");
      return 0;
    }

    snprintf(candidate, sizeof(candidate), "%s/treesitter/project.analysis.json", abs_path);
    if (stat(candidate, &cst) == 0 && S_ISREG(cst.st_mode)) {
      snprintf(out_data_dir, data_dir_cap, "%s/treesitter", abs_path);
      snprintf(out_json_name, json_name_cap, "project.analysis.json");
      return 0;
    }

    fprintf(stderr, "Error: no 'project.analysis.json' found in '%s'\n", input_path);
    fprintf(stderr, "Hint: run 'imus analyse' first or pass -i <path/to/export>.\n");
    return 1;
  }

  fprintf(stderr, "Error: '%s' is neither a directory nor a regular JSON file\n", input_path);
  return 1;
}

static int cli_get_executable_dir(char *out_dir, size_t cap) {
  char exe_path[PATH_MAX];
  bool ok = false;

#if defined(__APPLE__)
  uint32_t sz = (uint32_t)sizeof(exe_path);
  if (_NSGetExecutablePath(exe_path, &sz) == 0) {
    ok = true;
  }
#elif defined(__linux__)
  ssize_t n = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
  if (n > 0) {
    exe_path[n] = '\0';
    ok = true;
  }
#endif

  if (!ok) return -1;

  char resolved[PATH_MAX];
  const char *src = realpath(exe_path, resolved) != NULL ? resolved : exe_path;
  const char *slash = strrchr(src, '/');
  if (slash == NULL) return -1;

  size_t dlen = (size_t)(slash - src);
  if (dlen == 0) dlen = 1;
  if (dlen >= cap) return -1;
  memcpy(out_dir, src, dlen);
  out_dir[dlen] = '\0';
  return 0;
}

static int resolve_graph_ui_dir(char *out_ui_dir, size_t cap) {
  char installed_ui[PATH_MAX];
  char exe_dir[PATH_MAX];
  const char *candidates[6];
  size_t count = 0;

  const char *env_dir = getenv("IMUS_GRAPH_UI_DIR");
  if (env_dir != NULL && env_dir[0] != '\0') {
    candidates[count++] = env_dir;
  }
  if (cli_get_executable_dir(exe_dir, sizeof(exe_dir)) == 0) {
    int n = snprintf(installed_ui, sizeof(installed_ui), "%s/../share/imus/graph-ui", exe_dir);
    if (n > 0 && (size_t)n < sizeof(installed_ui)) {
      candidates[count++] = installed_ui;
    }
  }
  candidates[count++] = "graph-ui";
#ifdef IMUS_GRAPH_UI_DIR
  if (IMUS_GRAPH_UI_DIR[0] != '\0') {
    candidates[count++] = IMUS_GRAPH_UI_DIR;
  }
#endif
  candidates[count++] = "../graph-ui";

  for (size_t i = 0; i < count; i++) {
    char html_path[PATH_MAX];
    struct stat st;
    snprintf(html_path, sizeof(html_path), "%s/analysis.html", candidates[i]);
    if (stat(html_path, &st) == 0 && S_ISREG(st.st_mode)) {
      if (realpath(candidates[i], out_ui_dir) == NULL) {
        snprintf(out_ui_dir, cap, "%s", candidates[i]);
      }
      return 0;
    }
  }

  fprintf(stderr, "Error: could not locate graph-ui/analysis.html\n");
  return 1;
}

int run_visualize_command(const VisualizeConfig *configuration) {
  if (configuration == NULL) {
    return 1;
  }
  if (configuration->port < 1 || configuration->port > 65535) {
    fprintf(stderr, "Error: invalid port %d (expected 1..65535)\n", configuration->port);
    return 1;
  }

  char data_dir[PATH_MAX];
  char json_name[256];
  if (resolve_visualize_target(
        configuration->input_path,
        data_dir, sizeof(data_dir),
        json_name, sizeof(json_name)) != 0) {
    return 1;
  }

  char ui_dir[PATH_MAX];
  if (resolve_graph_ui_dir(ui_dir, sizeof(ui_dir)) != 0) {
    return 1;
  }

  const char *bind_host =
    (configuration->host != NULL && configuration->host[0] != '\0')
      ? configuration->host
      : "127.0.0.1";
  const char *url_host =
    (strcmp(bind_host, "0.0.0.0") == 0 || strcmp(bind_host, "::") == 0)
      ? "127.0.0.1"
      : bind_host;

  char url[512];
  snprintf(url, sizeof(url),
           "http://%s:%d/ui/analysis.html?project=/data/%s",
           url_host, configuration->port, json_name);

  if (!configuration->quiet) {
    printf("IMUS Visualizer\n");
    printf("----------------------------------\n");
    printf("UI Assets:  %s\n", ui_dir);
    printf("Analysis:   %s/%s\n", data_dir, json_name);
    printf("Bind:       %s:%d\n", bind_host, configuration->port);
    printf("URL:        %s\n", url);
    printf("Press Ctrl+C to stop the server.\n");
    fflush(stdout);
  }

#ifdef CLI_DRY_RUN
  return 0;
#else
  static const char *const kPyServerScript =
    "import gzip, http.server, mimetypes, os, sys, threading, webbrowser\n"
    "bind_host = sys.argv[1]\n"
    "port = int(sys.argv[2])\n"
    "ui_dir = os.path.abspath(sys.argv[3])\n"
    "data_dir = os.path.abspath(sys.argv[4])\n"
    "json_name = sys.argv[5]\n"
    "open_url = sys.argv[6]\n"
    "should_open = sys.argv[7] == '1'\n"
    "COMPRESS_EXTS = {'.json', '.js', '.html', '.css', '.svg'}\n"
    "class DualRootHandler(http.server.SimpleHTTPRequestHandler):\n"
    "    def end_headers(self):\n"
    "        self.send_header('Cache-Control', 'no-cache')\n"
    "        super().end_headers()\n"
    "    def do_GET(self):\n"
    "        try:\n"
    "            clean = self.path.split('?', 1)[0].split('#', 1)[0]\n"
    "            if clean == '/' or clean == '':\n"
    "                self.send_response(302)\n"
    "                self.send_header('Location', f'/ui/analysis.html?project=/data/{json_name}')\n"
    "                self.end_headers()\n"
    "                return\n"
    "            fs_path = self.translate_path(self.path)\n"
    "            ext = os.path.splitext(fs_path)[1].lower()\n"
    "            accept_enc = self.headers.get('Accept-Encoding', '')\n"
    "            if ext in COMPRESS_EXTS and 'gzip' in accept_enc and os.path.isfile(fs_path):\n"
    "                with open(fs_path, 'rb') as fh:\n"
    "                    gz = gzip.compress(fh.read(), compresslevel=6)\n"
    "                ctype = mimetypes.guess_type(fs_path)[0] or 'application/octet-stream'\n"
    "                self.send_response(200)\n"
    "                self.send_header('Content-Type', ctype)\n"
    "                self.send_header('Content-Encoding', 'gzip')\n"
    "                self.send_header('Vary', 'Accept-Encoding')\n"
    "                self.send_header('Content-Length', str(len(gz)))\n"
    "                self.end_headers()\n"
    "                self.wfile.write(gz)\n"
    "                return\n"
    "            super().do_GET()\n"
    "        except (BrokenPipeError, ConnectionResetError):\n"
    "            pass\n"
    "    def translate_path(self, path):\n"
    "        clean = path.split('?', 1)[0].split('#', 1)[0]\n"
    "        if clean.startswith('/ui/'):\n"
    "            rel = os.path.normpath(clean[4:]).lstrip('/')\n"
    "            return os.path.join(ui_dir, rel)\n"
    "        if clean.startswith('/data/'):\n"
    "            rel = os.path.normpath(clean[6:]).lstrip('/')\n"
    "            if rel == 'project.analysis.json' and not os.path.exists(os.path.join(data_dir, rel)):\n"
    "                return os.path.join(data_dir, json_name)\n"
    "            return os.path.join(data_dir, rel)\n"
    "        rel = os.path.normpath(clean).lstrip('/')\n"
    "        return os.path.join(ui_dir, rel)\n"
    "    def log_message(self, fmt, *args):\n"
    "        pass\n"
    "class ReusableThreadingHTTPServer(http.server.ThreadingHTTPServer):\n"
    "    allow_reuse_address = True\n"
    "with ReusableThreadingHTTPServer((bind_host, port), DualRootHandler) as httpd:\n"
    "    if should_open:\n"
    "        threading.Timer(0.35, lambda: webbrowser.open(open_url)).start()\n"
    "    try:\n"
    "        httpd.serve_forever()\n"
    "    except KeyboardInterrupt:\n"
    "        pass\n";

  char port_str[16];
  snprintf(port_str, sizeof(port_str), "%d", configuration->port);

  pid_t pid = fork();
  if (pid < 0) {
    fprintf(stderr, "Error: failed to start visualization server: %s\n", strerror(errno));
    return 1;
  }
  if (pid == 0) {
    execlp(
      "python3",
      "python3",
      "-c",
      kPyServerScript,
      bind_host,
      port_str,
      ui_dir,
      data_dir,
      json_name,
      url,
      configuration->no_open ? "0" : "1",
      (char *)NULL
    );
    fprintf(stderr, "Error: failed to launch python3 HTTP server: %s\n", strerror(errno));
    _exit(127);
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno == EINTR) continue;
    return 1;
  }
  if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
    return 1;
  }
  return 0;
#endif /* CLI_DRY_RUN */
}

void print_global_help(void) {
  printf("IMUS v%s — Codebase Analysis & Visualization Engine\n\n", IMUS_VERSION_STRING);
  printf("Usage: imus <command> [OPTIONS]\n\n");
  printf("Commands:\n");
  printf("  analyse (analysis)   Run the full analysis pipeline and export graphs\n");
  printf("  visualize            Serve and open the interactive graph explorer\n");
  printf("  version              Display IMUS version\n\n");
  printf("Quick start:\n");
  printf("  imus analyse         Analyse current directory into .imus/\n");
  printf("  imus visualize       Open the interactive graph explorer for .imus/\n\n");
  printf("Run 'imus <command> --help' for more information on a command.\n");
}

void print_analysis_help(void) {
  printf("Usage: imus analyse [OPTIONS]  (alias: imus analysis [OPTIONS])\n\n");

  printf("Repository\n");
  printf(" -d, --directory <DIR>             Repo Directory (Default: .)\n");
  printf(" -o, --output <DIR>                Where to save the results (Default: <DIR>/.imus)\n\n");

  printf("Frontend\n");
  printf(" -f, --frontend <NAME>             Frontend used for ingestion (clang or treesitter)\n");
  printf("     --compile-commands <FILE>     Path to compile_commands.json\n\n");

  printf("File selection\n");
  printf("     --include <PATTERN>           Explicitly include files\n");
  printf("     --exclude <PATTERN>           Exclude directory names (comma-separated)\n");
  printf("     --include-tests               Include test sources\n\n");

  printf("Analysis\n");
  printf(" -a, --analysis-level <LEVEL>      Select Analysis depth (L0, L1, L2, or L3; Default: L3)\n");
  printf("     --no-reconcile                Disable Cross File reconciliation\n");
  printf("     --no-call-graph               Disable Call Graph Resolution\n");
  printf("     --allow-partial-reconcile     Run best-effort reconciliation & call resolution on partial ingestion\n\n");

  printf("Diagnosis\n");
  printf(" -v, --verbose                     Detailed Output\n");
  printf(" -q, --quiet                       Suppress Informational Output\n");
  printf(" -h, --help                        Show help message\n");
}

void print_visualize_help(void) {
  printf("Usage: imus visualize [OPTIONS]\n\n");
  printf("Options\n");
  printf(" -i, --input <PATH>                Export directory or JSON file (Default: .imus)\n");
  printf(" -d, --directory <DIR>             Alias for --input\n");
  printf(" -H, --host <ADDR>                 Bind address (Default: 127.0.0.1; use 0.0.0.0 in VMs)\n");
  printf(" -p, --port <PORT>                 HTTP server port (Default: 8080)\n");
  printf("     --no-open                     Do not automatically open the browser\n");
  printf(" -q, --quiet                       Suppress informational output\n");
  printf(" -h, --help                        Show help message\n");
}

enum {
  OPT_COMPILE_COMMANDS = 2000,
  OPT_INCLUDE,
  OPT_EXCLUDE,
  OPT_INCLUDE_TESTS,
  OPT_NO_RECONCILE,
  OPT_NO_CALL_GRAPH,
  OPT_ALLOW_PARTIAL_RECONCILE,
  OPT_NO_OPEN
};

int handle_analysis_cmd(int argc, char **argv) {
  if (argc <= 0 || argv == NULL) {
    return 1;
  }
  for (int i = 0; i < argc; i++) {
    if (argv[i] == NULL) {
      return 1;
    }
  }

  CLIConfig config;
  init_default_config(&config);

  static const struct option long_options[] = {
    {"directory", required_argument, NULL, 'd'},
    {"output", required_argument, NULL, 'o'},
    {"frontend", required_argument, NULL, 'f'},
    {"compile-commands", required_argument, NULL, OPT_COMPILE_COMMANDS},
    {"verbose", no_argument, NULL, 'v'},
    {"quiet", no_argument, NULL, 'q'},
    {"help", no_argument, NULL, 'h'},
    {"analysis-level", required_argument, NULL, 'a'},
    {"include", required_argument, NULL, OPT_INCLUDE},
    {"exclude", required_argument, NULL, OPT_EXCLUDE},
    {"include-tests", no_argument, NULL, OPT_INCLUDE_TESTS},
    {"no-reconcile", no_argument, NULL, OPT_NO_RECONCILE},
    {"no-call-graph", no_argument, NULL, OPT_NO_CALL_GRAPH},
    {"allow-partial-reconcile", no_argument, NULL, OPT_ALLOW_PARTIAL_RECONCILE},
    {NULL, 0, NULL, 0}
  };

#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
  optreset = 1;
#endif
  optind = 1;

  int opt;
  while ((opt = getopt_long(argc, argv, "d:o:f:a:vqh", long_options, NULL)) != -1) {
    switch (opt) {
      case 'd':
        config.directory = optarg;
        break;
      case 'o':
        config.output_directory = optarg;
        break;
      case 'f':
        config.frontend = optarg;
        break;
      case 'a':
        config.analysis_level = optarg;
        break;
      case 'v':
        config.verbose = true;
        break;
      case 'q':
        config.quiet = true;
        break;
      case 'h':
        print_analysis_help();
        return 0;
      case OPT_INCLUDE:
        config.include_patterns = optarg;
        break;
      case OPT_EXCLUDE:
        config.exclude_patterns = optarg;
        break;
      case OPT_INCLUDE_TESTS:
        config.include_tests = true;
        break;
      case OPT_COMPILE_COMMANDS:
        config.compile_commands = optarg;
        break;
      case OPT_NO_RECONCILE:
        config.no_reconcile = true;
        break;
      case OPT_NO_CALL_GRAPH:
        config.no_call_graph = true;
        break;
      case OPT_ALLOW_PARTIAL_RECONCILE:
        config.allow_partial_reconcile = true;
        break;
      case '?':
        return 1;
      default:
        abort();
    }
  }

  if (optind < argc) {
    fprintf(stderr, "Error: unexpected positional argument '%s'\n", argv[optind]);
    return 1;
  }

  return run_analysis_pipeline(&config);
}

int handle_visualize_cmd(int argc, char **argv) {
  if (argc <= 0 || argv == NULL) {
    return 1;
  }
  for (int i = 0; i < argc; i++) {
    if (argv[i] == NULL) {
      return 1;
    }
  }

  VisualizeConfig config;
  init_default_visualize_config(&config);

  static const struct option long_options[] = {
    {"input", required_argument, NULL, 'i'},
    {"directory", required_argument, NULL, 'd'},
    {"host", required_argument, NULL, 'H'},
    {"port", required_argument, NULL, 'p'},
    {"no-open", no_argument, NULL, OPT_NO_OPEN},
    {"quiet", no_argument, NULL, 'q'},
    {"help", no_argument, NULL, 'h'},
    {NULL, 0, NULL, 0}
  };

#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
  optreset = 1;
#endif
  optind = 1;

  int opt;
  while ((opt = getopt_long(argc, argv, "i:d:H:p:qh", long_options, NULL)) != -1) {
    switch (opt) {
      case 'i':
      case 'd':
        config.input_path = optarg;
        break;
      case 'H':
        config.host = optarg;
        break;
      case 'p': {
        char *endp = NULL;
        long val = strtol(optarg, &endp, 10);
        if (endp == optarg || *endp != '\0' || val < 1 || val > 65535) {
          fprintf(stderr, "Error: invalid port '%s' (expected 1..65535)\n", optarg);
          return 1;
        }
        config.port = (int)val;
        break;
      }
      case OPT_NO_OPEN:
        config.no_open = true;
        break;
      case 'q':
        config.quiet = true;
        break;
      case 'h':
        print_visualize_help();
        return 0;
      case '?':
        return 1;
      default:
        abort();
    }
  }

  if (optind < argc) {
    if (optind + 1 == argc && strcmp(config.input_path, ".imus") == 0) {
      config.input_path = argv[optind];
    } else {
      fprintf(stderr, "Error: unexpected positional argument '%s'\n", argv[optind]);
      return 1;
    }
  }

  return run_visualize_command(&config);
}

int imus_cli_main(int argc, char **argv) {
  if (argc < 2 || argv == NULL || argv[1] == NULL) {
    print_global_help();
    return 1;
  }

  const char *cmd = argv[1];
  if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "help") == 0) {
    print_global_help();
    return 0;
  }
  if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
    printf("IMUS v%s\n", IMUS_VERSION_STRING);
    return 0;
  }
  if (strcmp(cmd, "analyse") == 0 || strcmp(cmd, "analysis") == 0) {
    return handle_analysis_cmd(argc - 1, argv + 1);
  }
  if (strcmp(cmd, "visualize") == 0) {
    return handle_visualize_cmd(argc - 1, argv + 1);
  }

  fprintf(stderr, "Error: unknown command '%s'\n\n", cmd);
  print_global_help();
  return 1;
}

#ifndef CLI_NO_MAIN
int main(int argc, char **argv) {
  return imus_cli_main(argc, argv);
}
#endif
