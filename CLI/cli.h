#ifndef CLI_H
#define CLI_H

#include <stdbool.h>

typedef struct{
  const char* directory;
  const char* output_directory;
  const char* frontend; // what about using the frontendKind enum from ingestion.h ?
  const char* include_patterns;
  const char* exclude_patterns;
  const char* compile_commands;

  bool include_tests;
  const char* analysis_level;
  bool no_call_graph;
  bool no_reconcile;
  bool verbose;
  bool quiet;

} CLIConfig;

void init_default_config(CLIConfig* configuration);

int run_analysis_pipeline(CLIConfig* configuration);

void print_global_help(void);

void print_analysis_help(void);

int handle_analysis_cmd(int argc, char* argv[]);


#endif
