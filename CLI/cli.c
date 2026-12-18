#include "cli.h"

#include <ctype.h>
#include <errno.h>
#include <getopt.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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
  configuration->analysis_level = "L0";
  configuration->no_call_graph = false;
  configuration->no_reconcile = false;
  configuration->verbose = false;
  configuration->quiet = false;
}

int run_analysis_pipeline(CLIConfig *configuration) {
  if (cli_validate_config(configuration) != 0) {
    return 1;
  }

  if (!configuration->quiet) {
    printf("Starting IMUS...\n");
    printf("----------------------------------\n");
    printf("Target Directory: %s\n", configuration->directory);
    if (configuration->output_directory != NULL) {
      printf("Output Directory: %s\n", configuration->output_directory);
    }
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

  // TODO: DISCOVERY-> SELECTION->INGESTION->RECONCILIATION->GRAPHS
  if (!configuration->quiet) {
    printf("----------------------------------\n");
    printf("Analysis Completed.\n");
  }
  return 0;
}

void print_global_help(void) {
  printf("IMUS V1...\n\n");
  printf("---------------\n");
  printf("Commands:\n");
  printf(" analysis    Perform Repo analysis\n");
  printf(" version     Display IMUS version\n");
  printf("Run 'imus <command> --help' for more information on the command.\n");
}

void print_analysis_help(void) {
  printf("Usage: imus analysis [OPTIONS]\n\n");

  printf("Repository\n");
  printf(" -d, --directory <DIR>             Repo Directory (Default: .)\n");
  printf(" -o, --output <DIR>                Where to save the results\n\n");

  printf("Frontend\n");
  printf(" -f, --frontend <NAME>             Frontend used for ingestion (clang or treesitter)\n");
  printf("     --compile-commands <FILE>     Path to compile_commands.json\n\n");

  printf("File selection\n");
  printf("     --include <PATTERN>           Explicitly include files\n");
  printf("     --exclude <PATTERN>           Explicitly exclude files\n");
  printf("     --include-tests               Include test sources\n\n");

  printf("Analysis\n");
  printf(" -a, --analysis-level <LEVEL>      Select Analysis depth (L0, L1, L2, or L3)\n");
  printf("     --no-reconcile                Disable Cross File reconciliation\n");
  printf("     --no-call-graph               Disable Call Graph Resolution\n\n");

  printf("Diagnosis\n");
  printf(" -v, --verbose                     Detailed Output\n");
  printf(" -q, --quiet                       Suppress Informational Output\n");
  printf(" -h, --help                        Show help message\n");
}

enum {
  OPT_COMPILE_COMMANDS = 2000,
  OPT_INCLUDE,
  OPT_EXCLUDE,
  OPT_INCLUDE_TESTS,
  OPT_NO_RECONCILE,
  OPT_NO_CALL_GRAPH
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

#ifndef CLI_NO_MAIN
int main(void) {
  printf("Hello");
  return 0;
}
#endif
