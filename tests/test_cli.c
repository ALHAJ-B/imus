#include "cli.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ARGV_COUNT(arr) ((int)(sizeof(arr) / sizeof((arr)[0]) - 1))

static int run_dispatch_captured(
    int (*fn)(int, char**),
    int argc,
    char* argv[],
    char* out_buf,
    size_t out_cap,
    char* err_buf,
    size_t err_cap
) {
    FILE* out_tmp = tmpfile();
    FILE* err_tmp = tmpfile();
    assert(out_tmp != NULL && err_tmp != NULL);

    fflush(stdout);
    fflush(stderr);
    int saved_out = dup(STDOUT_FILENO);
    int saved_err = dup(STDERR_FILENO);
    assert(saved_out >= 0 && saved_err >= 0);

    assert(dup2(fileno(out_tmp), STDOUT_FILENO) >= 0);
    assert(dup2(fileno(err_tmp), STDERR_FILENO) >= 0);

    int rc = fn(argc, argv);

    fflush(stdout);
    fflush(stderr);
    assert(dup2(saved_out, STDOUT_FILENO) >= 0);
    assert(dup2(saved_err, STDERR_FILENO) >= 0);
    close(saved_out);
    close(saved_err);

    if (out_buf != NULL && out_cap > 0) {
        rewind(out_tmp);
        size_t n = fread(out_buf, 1, out_cap - 1, out_tmp);
        out_buf[n] = '\0';
    }
    if (err_buf != NULL && err_cap > 0) {
        rewind(err_tmp);
        size_t n = fread(err_buf, 1, err_cap - 1, err_tmp);
        err_buf[n] = '\0';
    }

    fclose(out_tmp);
    fclose(err_tmp);
    return rc;
}

static int run_cmd_captured(
    int argc,
    char* argv[],
    char* out_buf,
    size_t out_cap,
    char* err_buf,
    size_t err_cap
) {
    return run_dispatch_captured(handle_analysis_cmd, argc, argv, out_buf, out_cap, err_buf, err_cap);
}

static void test_defaults_and_null_safety(void) {
    init_default_config(NULL);
    assert(run_analysis_pipeline(NULL) == 1);
    assert(handle_analysis_cmd(0, NULL) == 1);

    CLIConfig cfg;
    init_default_config(&cfg);
    assert(strcmp(cfg.directory, ".") == 0);
    assert(cfg.output_directory == NULL);
    assert(strcmp(cfg.frontend, "clang") == 0);
    assert(strcmp(cfg.analysis_level, "L3") == 0);
    assert(cfg.include_tests == false);
    assert(cfg.no_reconcile == false);
    assert(cfg.no_call_graph == false);
    assert(cfg.verbose == false);
    assert(cfg.quiet == false);
}

static void test_valid_flags_and_quiet_suppression(void) {
    char out_buf[2048];
    char err_buf[2048];

    /* 1. Quiet mode must suppress all stdout output even when -d/-o/-f/-a are passed */
    char* quiet_argv[] = {
        "analysis", "-d", "tests", "-o", "build", "-f", "treesitter", "-a", "L2", "-q", NULL
    };
    int rc = run_cmd_captured(ARGV_COUNT(quiet_argv), quiet_argv, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf));
    assert(rc == 0);
    assert(out_buf[0] == '\0');
    assert(err_buf[0] == '\0');

    /* 2. Verbose mode with --no-reconcile, --no-call-graph, --include-tests, --compile-commands */
    char* verbose_argv[] = {
        "analysis",
        "--directory", "tests",
        "--frontend", "Clang",
        "--analysis-level", "L3",
        "--compile-commands", "Makefile",
        "--include", "src/*.c",
        "--exclude", "tests/*.c",
        "--include-tests",
        "--no-reconcile",
        "--no-call-graph",
        "--verbose",
        NULL
    };
    rc = run_cmd_captured(ARGV_COUNT(verbose_argv), verbose_argv, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf));
    assert(rc == 0);
    assert(strstr(out_buf, "Cross File reconciliation: DISABLED") != NULL);
    assert(strstr(out_buf, "Call Graph resolution: DISABLED") != NULL);
    assert(strstr(out_buf, "Include tests: YES") != NULL);

    /* 3. --help prints usage and exits 0 across repeated getopt_long calls */
    char* help_argv[] = { "analysis", "--help", NULL };
    rc = run_cmd_captured(2, help_argv, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf));
    assert(rc == 0);
    assert(strstr(out_buf, "Usage: imus analyse [OPTIONS]") != NULL);
    assert(strstr(out_buf, "--no-call-graph") != NULL);
}

static void test_invalid_options_and_paths(void) {
    char out_buf[1024];
    char err_buf[1024];

    /* Unknown option */
    char* bad_opt[] = { "analysis", "--does-not-exist", NULL };
    assert(run_cmd_captured(2, bad_opt, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);

    /* Legacy underscore option --no_call_graph rejected in favor of --no-call-graph */
    char* underscore_opt[] = { "analysis", "--no_call_graph", NULL };
    assert(run_cmd_captured(2, underscore_opt, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);

    /* Missing required argument for -d */
    char* missing_val[] = { "analysis", "-d", NULL };
    assert(run_cmd_captured(2, missing_val, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);

    /* Unexpected trailing positional argument */
    char* extra_pos[] = { "analysis", "-q", "unexpected_arg", NULL };
    assert(run_cmd_captured(3, extra_pos, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);
    assert(strstr(err_buf, "unexpected positional argument") != NULL);

    /* Invalid frontend */
    char* bad_fe[] = { "analysis", "-f", "gcc", NULL };
    assert(run_cmd_captured(3, bad_fe, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);
    assert(strstr(err_buf, "unsupported frontend") != NULL);

    /* Invalid analysis level */
    char* bad_lvl[] = { "analysis", "-a", "L9", NULL };
    assert(run_cmd_captured(3, bad_lvl, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);
    assert(strstr(err_buf, "invalid analysis level") != NULL);

    /* Nonexistent directory */
    char* missing_dir[] = { "analysis", "-d", "nonexistent_dir_xyz_999", NULL };
    assert(run_cmd_captured(3, missing_dir, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);
    assert(strstr(err_buf, "cannot access target directory") != NULL);

    /* Regular file passed to --directory */
    char* file_as_dir[] = { "analysis", "-d", "Makefile", NULL };
    assert(run_cmd_captured(3, file_as_dir, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);
    assert(strstr(err_buf, "is not a directory") != NULL);

    /* Directory passed to --compile-commands */
    char* dir_as_cc[] = { "analysis", "--compile-commands", "tests", NULL };
    assert(run_cmd_captured(3, dir_as_cc, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);
    assert(strstr(err_buf, "is not a regular file") != NULL);
}

static void test_top_level_dispatch_and_visualize(void) {
    char out_buf[2048];
    char err_buf[2048];

    /* 1. Both 'analyse' and 'analysis' aliases dispatch cleanly */
    char* analyse_argv[] = { "imus", "analyse", "-d", "tests", "--allow-partial-reconcile", "-q", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(analyse_argv), analyse_argv, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 0);
    assert(out_buf[0] == '\0');

    char* analysis_argv[] = { "imus", "analysis", "-d", "tests", "-q", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(analysis_argv), analysis_argv, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 0);
    assert(out_buf[0] == '\0');

    /* 2. Global help & version */
    char* help_argv[] = { "imus", "--help", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(help_argv), help_argv, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 0);
    assert(strstr(out_buf, "analyse (analysis)") != NULL);
    assert(strstr(out_buf, "visualize") != NULL);

    char* ver_argv[] = { "imus", "version", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(ver_argv), ver_argv, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 0);
    assert(strstr(out_buf, "IMUS v") != NULL);

    /* 3. Unknown subcommand rejected */
    char* bad_cmd[] = { "imus", "unknown_cmd", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(bad_cmd), bad_cmd, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);
    assert(strstr(err_buf, "unknown command") != NULL);

    /* 4. Visualize --help, valid JSON target, and error cases */
    char* viz_help[] = { "imus", "visualize", "--help", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(viz_help), viz_help, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 0);
    assert(strstr(out_buf, "Usage: imus visualize [OPTIONS]") != NULL);

    char* viz_ok[] = { "imus", "visualize", "-i", "graph-ui/sample_ir.json", "-p", "8099", "--no-open", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(viz_ok), viz_ok, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 0);
    assert(strstr(out_buf, "Bind:       127.0.0.1:8099") != NULL);
    assert(strstr(out_buf, "http://127.0.0.1:8099/ui/analysis.html?project=/data/sample_ir.json") != NULL);

    char* viz_host[] = { "imus", "visualize", "-i", "graph-ui/sample_ir.json", "-H", "0.0.0.0", "-p", "8099", "--no-open", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(viz_host), viz_host, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 0);
    assert(strstr(out_buf, "Bind:       0.0.0.0:8099") != NULL);
    assert(strstr(out_buf, "http://127.0.0.1:8099/ui/analysis.html?project=/data/sample_ir.json") != NULL);

    char* viz_bad_port[] = { "imus", "visualize", "-i", "graph-ui/sample_ir.json", "-p", "99999", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(viz_bad_port), viz_bad_port, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);
    assert(strstr(err_buf, "invalid port") != NULL);

    char* viz_missing[] = { "imus", "visualize", "-i", "nonexistent_imus_export_dir", NULL };
    assert(run_dispatch_captured(imus_cli_main, ARGV_COUNT(viz_missing), viz_missing, out_buf, sizeof(out_buf), err_buf, sizeof(err_buf)) == 1);
    assert(strstr(err_buf, "cannot access") != NULL);
}

int main(void) {
    printf("=== Running CLI Option & Validation Unit Tests ===\n");
    test_defaults_and_null_safety();
    test_valid_flags_and_quiet_suppression();
    test_invalid_options_and_paths();
    test_top_level_dispatch_and_visualize();
    printf("All CLI unit tests PASSED!\n");
    return 0;
}
