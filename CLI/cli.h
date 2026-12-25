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
  bool allow_partial_reconcile;
  bool verbose;
  bool quiet;

} CLIConfig;

typedef struct {
  const char* input_path;
  const char* host;
  int port;
  bool no_open;
  bool quiet;
} VisualizeConfig;

void init_default_config(CLIConfig* configuration);

void init_default_visualize_config(VisualizeConfig* configuration);

int run_analysis_pipeline(CLIConfig* configuration);

int run_visualize_command(const VisualizeConfig* configuration);

void print_global_help(void);

void print_analysis_help(void);

void print_visualize_help(void);

int handle_analysis_cmd(int argc, char* argv[]);

int handle_visualize_cmd(int argc, char* argv[]);

int imus_cli_main(int argc, char* argv[]);

#endif
