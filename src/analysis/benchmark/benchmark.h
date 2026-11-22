#ifndef BENCHMARK_H
#define BENCHMARK_H

#include <cstddef>
#include <cstdint>
#include <stddef.h>
#include <stdint.h>

/*
 * The PerformanceMetrics struct represents a generic metrics structure for measuring general metrics
 *
 * elapsed_ns-> wall-clock duration
 * CPU time(ns)-> time spent executing on the CPU
 * Peak rss-> maximum resident memory usage
 *
 * consider a parser took 100ms from start to finish, but consumed 55ms of the cpu time, the remaining
 * time involved could involve waiting, scheduling delays, I/O or other interruptions, so 
 * elapsed time and cpu time are used to answer two different questions.
 *
 * for peak rss, measuring it for the whole benching marking process tells us the process's maximummemory footprint
 * while measuring peak rss for each iteration is a separate problem.
 *
 * As for node count, it depends on the parser, different parsers may produce different AST representations, so a parser
 * may not necessarily be better just cause it's faster, the same applies to error code, one parser maybe first, but recovered less 
 * nodes than a slower parser that recovered more AST nodes.
 *
 *
 */

typedef struct {
  uint64_t elapsed_ns; 
  uint64_t cpu_ns;
  uint64_t peak_rss_bytes; 
} PerformanceMetrics;

typedef struct{
  size_t function_count;
  size_t parameter_count;
  size_t variable_count;
  size_t function_call_count;
  size_t express_count;
} structuralMetrics;

// where something exits in the source
typedef struct {
  size_t start_offset;
  size_t end_offset;
  uint32_t start_line;
  uint32_t end_line;
  uint32_t end_column;
} SourceRange;


typedef enum{
  FUNCTION_DECLARATION,
  FUNCTION_DEFINITION
} FunctionKind;

typedef struct{
  const char* name;
  const char* return_type;
  SourceRange location;
  FunctionKind kind;

  size_t parameter_count;
  size_t* paramter_ids;
} FunctionRecord;


// generic function pointer for extraction
typedef PerformanceMetrics (*ExtractorFn)(const char* source, size_t* len);

/*
 * The BenchmarkConfig struct controls the execution process, helping establish a more representative baseline
 *
 * Warmup-> executions that happen  before the actual  measurements, help in reducing the influence of cold caches
 *          and initialization overhead and other startup effects
 *Iterations->  the number of measured executions 
 */

typedef struct{
  int warmup_runs; // warmup CPU cache /  page tables
  int iterations; // measurement iterations
} BenchmarkConfig;


// core runner function
void benchmark_run(const char* name, ExtractorFn Fn, const char* source, size_t len, BenchmarkConfig config);


#endif 
