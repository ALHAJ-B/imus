ifeq ($(origin CC),default)
CC = clang
endif
CC ?= clang
CFLAGS ?= -Wall -Wextra -Wpedantic -std=c11 -D_POSIX_C_SOURCE=200809L -O2 -g -Iinclude
DEPFLAGS ?= -MMD -MP
AR ?= ar
ARFLAGS ?= rcs

SRC_DIR ?= src
INC_DIR ?= include
PREFIX ?= /usr/local
USER_PREFIX ?= $(HOME)/.local
LOCAL_PREFIX ?= $(CURDIR)/.local

# Detect OS (macOS vs Linux/Alpine) and separate default BUILD_DIR to prevent
# Mach-O / ELF archive collisions when sharing the workspace with a Linux VM.
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
    BUILD_DIR ?= build
    LLVM_PREFIX ?= $(shell brew --prefix llvm 2>/dev/null || echo /opt/homebrew/opt/llvm)
    BREW_PREFIX ?= $(shell brew --prefix 2>/dev/null || echo /opt/homebrew)
    CLANG_DRIVER ?= $(if $(wildcard $(LLVM_PREFIX)/bin/clang),$(LLVM_PREFIX)/bin/clang,$(CC))
    CLANG_RESOURCE_DIR ?= $(shell $(CLANG_DRIVER) -print-resource-dir 2>/dev/null)
    MACOS_SDK_PATH ?= $(shell xcrun --show-sdk-path 2>/dev/null)
    CLANG_CFLAGS ?= -I$(LLVM_PREFIX)/include
    CLANG_LDFLAGS ?= -L$(LLVM_PREFIX)/lib -lclang -pthread
    ifneq ($(and $(wildcard $(BREW_PREFIX)/include/tree_sitter/api.h),$(wildcard $(BREW_PREFIX)/lib/libtree-sitter-c.*)),)
        HAS_TREESITTER ?= 1
        TS_CFLAGS ?= -I$(BREW_PREFIX)/include
        TS_LDFLAGS ?= -L$(BREW_PREFIX)/lib -ltree-sitter -ltree-sitter-c
    else
        HAS_TREESITTER ?= 0
        TS_CFLAGS ?=
        TS_LDFLAGS ?=
    endif
    CLANG_BUILTIN_DEFS = $(if $(CLANG_RESOURCE_DIR),-DIMUS_CLANG_RESOURCE_DIR=\"$(CLANG_RESOURCE_DIR)\",) \
                         $(if $(MACOS_SDK_PATH),-DIMUS_CLANG_SYSROOT=\"$(MACOS_SDK_PATH)\",)
    HOST_EXTRA_INCLUDES = $(CLANG_CFLAGS) $(TS_CFLAGS) $(if $(wildcard $(BREW_PREFIX)/include),-I$(BREW_PREFIX)/include,)
else
    # Linux (Alpine / musl / Debian)
    BUILD_DIR ?= build-lima
    HAS_TREESITTER ?= 1
    LLVM_CONFIG ?= llvm-config
    LLVM_INCLUDEDIR := $(shell $(LLVM_CONFIG) --includedir 2>/dev/null)
    LLVM_LIBDIR := $(shell $(LLVM_CONFIG) --libdir 2>/dev/null)
    CLANG_DRIVER ?= $(CC)
    CLANG_RESOURCE_DIR ?= $(shell $(CLANG_DRIVER) -print-resource-dir 2>/dev/null)
    CLANG_CFLAGS ?= $(if $(LLVM_INCLUDEDIR),-I$(LLVM_INCLUDEDIR),)
    CLANG_LDFLAGS ?= $(if $(LLVM_LIBDIR),-L$(LLVM_LIBDIR) )-lclang -pthread
    TS_CFLAGS ?=
    TS_LDFLAGS ?= -ltree-sitter -ltree-sitter-c
    CLANG_BUILTIN_DEFS = $(if $(CLANG_RESOURCE_DIR),-DIMUS_CLANG_RESOURCE_DIR=\"$(CLANG_RESOURCE_DIR)\",)
    HOST_EXTRA_INCLUDES = $(CLANG_CFLAGS) $(TS_CFLAGS)
endif

ifeq ($(HAS_TREESITTER),1)
    INGESTION_FRONTEND_OBJS = $(BUILD_DIR)/analysis/frontend_clang.o $(BUILD_DIR)/analysis/frontend_treesitter.o
    INGESTION_FRONTEND_CFLAGS = $(CLANG_CFLAGS) $(TS_CFLAGS)
    INGESTION_FRONTEND_LDFLAGS = $(CLANG_LDFLAGS) $(TS_LDFLAGS)
else
    INGESTION_FRONTEND_OBJS = $(BUILD_DIR)/analysis/frontend_clang.o
    INGESTION_FRONTEND_CFLAGS = $(CLANG_CFLAGS) -DIMUS_NO_TREESITTER
    INGESTION_FRONTEND_LDFLAGS = $(CLANG_LDFLAGS)
endif

# Core IR Sources
IR_SRCS = $(wildcard $(SRC_DIR)/ir/*.c)
IR_OBJS = $(patsubst $(SRC_DIR)/ir/%.c,$(BUILD_DIR)/ir/%.o,$(IR_SRCS))

# Translation Unit Subsystem Sources
TU_SRCS = $(wildcard $(SRC_DIR)/tu/*.c)
TU_OBJS = $(patsubst $(SRC_DIR)/tu/%.c,$(BUILD_DIR)/tu/%.o,$(TU_SRCS))

# Control Flow Graph Subsystem Sources
CFG_SRCS = $(wildcard $(SRC_DIR)/cfg/*.c)
CFG_OBJS = $(patsubst $(SRC_DIR)/cfg/%.c,$(BUILD_DIR)/cfg/%.o,$(CFG_SRCS))

# Data Flow Graph Subsystem Sources
DFG_SRCS = $(wildcard $(SRC_DIR)/dfg/*.c)
DFG_OBJS = $(patsubst $(SRC_DIR)/dfg/%.c,$(BUILD_DIR)/dfg/%.o,$(DFG_SRCS))

# JSON Export Subsystem Sources
EXPORT_SRCS = $(wildcard $(SRC_DIR)/export/*.c)
EXPORT_OBJS = $(patsubst $(SRC_DIR)/export/%.c,$(BUILD_DIR)/export/%.o,$(EXPORT_SRCS))

TARGET_LIB = $(BUILD_DIR)/libir.a
TU_LIB = $(BUILD_DIR)/libtu.a
CFG_LIB = $(BUILD_DIR)/libcfg.a
DFG_LIB = $(BUILD_DIR)/libdfg.a
EXPORT_LIB = $(BUILD_DIR)/libexport.a

.PHONY: all clean rebuild imus doctor bootstrap bootstrap-check install install-user install-local uninstall test test_pdg test_cli test_clang test_treesitter test_ingestion test_all test_install test_os_programs test_custom test_benchmark

all: $(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB) $(EXPORT_LIB)

# Object files for core IR
$(BUILD_DIR)/ir/%.o: $(SRC_DIR)/ir/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

# Object files for Translation Unit subsystem
$(BUILD_DIR)/tu/%.o: $(SRC_DIR)/tu/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

# Object files for CFG subsystem
$(BUILD_DIR)/cfg/%.o: $(SRC_DIR)/cfg/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

# Object files for DFG subsystem
$(BUILD_DIR)/dfg/%.o: $(SRC_DIR)/dfg/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

# Object files for JSON Export subsystem
$(BUILD_DIR)/export/%.o: $(SRC_DIR)/export/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

# Static library for core IR
$(TARGET_LIB): $(IR_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(IR_OBJS)" ]; then \
		rm -f $@; \
		$(AR) $(ARFLAGS) $@ $(IR_OBJS); \
		echo "Built $@"; \
	else \
		echo "No source files compiled yet."; \
	fi

# Static library for Translation Unit subsystem
$(TU_LIB): $(TU_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(TU_OBJS)" ]; then \
		rm -f $@; \
		$(AR) $(ARFLAGS) $@ $(TU_OBJS); \
		echo "Built $@"; \
	else \
		echo "No TU source files compiled yet."; \
	fi

# Static library for CFG subsystem
$(CFG_LIB): $(CFG_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(CFG_OBJS)" ]; then \
		rm -f $@; \
		$(AR) $(ARFLAGS) $@ $(CFG_OBJS); \
		echo "Built $@"; \
	else \
		echo "No CFG source files compiled yet."; \
	fi

# Static library for DFG subsystem
$(DFG_LIB): $(DFG_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(DFG_OBJS)" ]; then \
		rm -f $@; \
		$(AR) $(ARFLAGS) $@ $(DFG_OBJS); \
		echo "Built $@"; \
	else \
		echo "No DFG source files compiled yet."; \
	fi

# Static library for JSON Export subsystem
$(EXPORT_LIB): $(EXPORT_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(EXPORT_OBJS)" ]; then \
		rm -f $@; \
		$(AR) $(ARFLAGS) $@ $(EXPORT_OBJS); \
		echo "Built $@"; \
	else \
		echo "No Export source files compiled yet."; \
	fi

# Core IR, Translation Unit, CFG, DFG, PDG Prototype, Export & CLI Unit Tests (no external dependencies)
test: $(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB) $(EXPORT_LIB)
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) tests/test_ir.c -L$(BUILD_DIR) -lir -ltu -o $(BUILD_DIR)/tests/test_ir
	$(CC) $(CFLAGS) tests/test_type_node.c -L$(BUILD_DIR) -lir -o $(BUILD_DIR)/tests/test_type_node
	$(CC) $(CFLAGS) tests/test_translation_unit.c $(SRC_DIR)/reconciliation/registry.c -L$(BUILD_DIR) -lir -ltu -o $(BUILD_DIR)/tests/test_translation_unit
	$(CC) $(CFLAGS) tests/test_cfg.c -L$(BUILD_DIR) -lcfg -lir -o $(BUILD_DIR)/tests/test_cfg
	$(CC) $(CFLAGS) tests/test_dfg.c -L$(BUILD_DIR) -ldfg -lcfg -lir -o $(BUILD_DIR)/tests/test_dfg
	$(CC) $(CFLAGS) -Iexperiments/pdg_proto experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c experiments/pdg_proto/test_pdg.c -L$(BUILD_DIR) -ldfg -lcfg -lir -o $(BUILD_DIR)/tests/test_pdg
	$(CC) $(CFLAGS) -Iexperiments/pdg_proto experiments/pdg_proto/pdg.c tests/test_export_json.c -L$(BUILD_DIR) -lexport -ldfg -lcfg -lir -ltu -o $(BUILD_DIR)/tests/test_export_json
	$(CC) $(CFLAGS) -ICLI -DCLI_NO_MAIN -DCLI_DRY_RUN -DIMUS_GRAPH_UI_DIR=\"$(CURDIR)/graph-ui\" tests/test_cli.c CLI/cli.c -o $(BUILD_DIR)/tests/test_cli
	@echo "Running core IR unit tests..."
	@$(BUILD_DIR)/tests/test_ir
	@echo ""
	@$(BUILD_DIR)/tests/test_type_node
	@echo ""
	@$(BUILD_DIR)/tests/test_translation_unit
	@echo ""
	@$(BUILD_DIR)/tests/test_cfg
	@echo ""
	@$(BUILD_DIR)/tests/test_dfg
	@echo ""
	@$(BUILD_DIR)/tests/test_pdg
	@echo ""
	@$(BUILD_DIR)/tests/test_export_json
	@echo ""
	@$(BUILD_DIR)/tests/test_cli

test_pdg: $(TARGET_LIB) $(CFG_LIB) $(DFG_LIB)
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) -Iexperiments/pdg_proto experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c experiments/pdg_proto/test_pdg.c -L$(BUILD_DIR) -ldfg -lcfg -lir -o $(BUILD_DIR)/tests/test_pdg
	@$(BUILD_DIR)/tests/test_pdg

test_cli:
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) -ICLI -DCLI_NO_MAIN -DCLI_DRY_RUN -DIMUS_GRAPH_UI_DIR=\"$(CURDIR)/graph-ui\" tests/test_cli.c CLI/cli.c -o $(BUILD_DIR)/tests/test_cli
	@$(BUILD_DIR)/tests/test_cli

# Standalone IMUS CLI Executable (analyse / analysis / visualize / version)
IMUS_BIN = $(BUILD_DIR)/imus
$(IMUS_BIN): CLI/cli.c CLI/cli.h \
		experiments/pdg_proto/pdg.c \
		$(INGESTION_FRONTEND_OBJS) \
		$(BUILD_DIR)/analysis/ingestion.o \
		$(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB) $(EXPORT_LIB)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(INGESTION_FRONTEND_CFLAGS) -ICLI -Iexperiments/pdg_proto \
		-DIMUS_GRAPH_UI_DIR=\"$(CURDIR)/graph-ui\" \
		-DIMUS_CLI_EXTRA_INCLUDE=\"$(firstword $(CLANG_CFLAGS))\" \
		CLI/cli.c experiments/pdg_proto/pdg.c \
		$(INGESTION_FRONTEND_OBJS) \
		$(BUILD_DIR)/analysis/ingestion.o \
		-L$(BUILD_DIR) -lexport -ldfg -lcfg -lir -ltu \
		$(INGESTION_FRONTEND_LDFLAGS) -o $@
	@echo "Built $@"

imus: $(IMUS_BIN)

# Clang Frontend Object
$(BUILD_DIR)/analysis/frontend_clang.o: $(SRC_DIR)/analysis/frontend_clang.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(CLANG_CFLAGS) $(CLANG_BUILTIN_DEFS) -c $< -o $@

# Clang Extraction Test (requires libclang)
test_clang: $(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB) $(BUILD_DIR)/analysis/frontend_clang.o
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(CLANG_CFLAGS) tests/test_clang_extraction.c $(BUILD_DIR)/analysis/frontend_clang.o \
		-L$(BUILD_DIR) -ldfg -lcfg -lir -ltu $(CLANG_LDFLAGS) -o $(BUILD_DIR)/tests/test_clang_extraction
	@echo "Running Clang extraction test..."
	@$(BUILD_DIR)/tests/test_clang_extraction tests/fixtures/basic.c
	@echo ""
	@$(BUILD_DIR)/tests/test_clang_extraction tests/fixtures/structures.c
	@echo ""
	@$(BUILD_DIR)/tests/test_clang_extraction tests/fixtures/control_flow.c
	@echo ""
	@$(BUILD_DIR)/tests/test_clang_extraction tests/fixtures/jumps_and_loops.c
	@echo ""

# Tree-sitter Frontend Object
$(BUILD_DIR)/analysis/frontend_treesitter.o: $(SRC_DIR)/analysis/frontend_treesitter.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(TS_CFLAGS) -c $< -o $@

# Tree-sitter Extraction Test (requires tree-sitter & tree-sitter-c)
test_treesitter: $(TARGET_LIB) $(CFG_LIB) $(DFG_LIB) $(BUILD_DIR)/analysis/frontend_treesitter.o
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(TS_CFLAGS) tests/test_treesitter_extraction.c $(BUILD_DIR)/analysis/frontend_treesitter.o \
		-L$(BUILD_DIR) -ldfg -lcfg -lir $(TS_LDFLAGS) -o $(BUILD_DIR)/tests/test_treesitter_extraction
	@echo "Running Tree-sitter extraction test..."
	@$(BUILD_DIR)/tests/test_treesitter_extraction tests/fixtures/basic.c
	@echo ""
	@$(BUILD_DIR)/tests/test_treesitter_extraction tests/fixtures/structures.c
	@echo ""
	@$(BUILD_DIR)/tests/test_treesitter_extraction tests/fixtures/control_flow.c
	@echo ""
	@$(BUILD_DIR)/tests/test_treesitter_extraction tests/fixtures/jumps_and_loops.c
	@echo ""

# Ingestion Object
$(BUILD_DIR)/analysis/ingestion.o: $(SRC_DIR)/analysis/ingestion.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INGESTION_FRONTEND_CFLAGS) -c $< -o $@

# Multi-file Ingestion & Reconciliation Integration Test
test_ingestion: $(TARGET_LIB) $(TU_LIB) $(INGESTION_FRONTEND_OBJS) $(BUILD_DIR)/analysis/ingestion.o
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(INGESTION_FRONTEND_CFLAGS) tests/test_ingestion_reconciliation.c \
		$(BUILD_DIR)/analysis/ingestion.o \
		$(INGESTION_FRONTEND_OBJS) \
		-L$(BUILD_DIR) -lir -ltu $(INGESTION_FRONTEND_LDFLAGS) -o $(BUILD_DIR)/tests/test_ingestion_reconciliation
	@echo "Running Multi-file Ingestion & Reconciliation integration test..."
	@$(BUILD_DIR)/tests/test_ingestion_reconciliation

# Multi-Repository Symbol Resolution Regression Test
test_multi_repo: $(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB) $(EXPORT_LIB) $(INGESTION_FRONTEND_OBJS) $(BUILD_DIR)/analysis/ingestion.o
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(INGESTION_FRONTEND_CFLAGS) -Iexperiments/pdg_proto \
		tests/test_multi_repo_resolution.c \
		experiments/pdg_proto/pdg.c \
		$(BUILD_DIR)/analysis/ingestion.o \
		$(INGESTION_FRONTEND_OBJS) \
		-L$(BUILD_DIR) -lexport -ldfg -lcfg -lir -ltu $(INGESTION_FRONTEND_LDFLAGS) \
		-o $(BUILD_DIR)/tests/test_multi_repo_resolution
	@echo "Running Multi-Repository Symbol Resolution regression tests..."
	@$(BUILD_DIR)/tests/test_multi_repo_resolution

ifeq ($(HAS_TREESITTER),1)
test_all: test test_clang test_treesitter test_ingestion test_multi_repo
else
test_all: test test_clang test_ingestion test_multi_repo
endif

# C-only project integration run against the sibling os_programs repository.
#
OS_PROGRAMS_ROOT ?= ../../os_programs
$(BUILD_DIR)/tests/test_os_programs_project: tests/test_os_programs_project.c \
		experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c \
		$(INGESTION_FRONTEND_OBJS) \
		$(BUILD_DIR)/analysis/ingestion.o \
		$(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB) $(EXPORT_LIB)
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(INGESTION_FRONTEND_CFLAGS) -Iexperiments/pdg_proto \
		tests/test_os_programs_project.c \
		experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c \
		$(INGESTION_FRONTEND_OBJS) \
		$(BUILD_DIR)/analysis/ingestion.o \
		-L$(BUILD_DIR) -lexport -ldfg -lcfg -lir -ltu \
		$(INGESTION_FRONTEND_LDFLAGS) -o $@

test_os_programs: $(BUILD_DIR)/tests/test_os_programs_project
	@mkdir -p $(BUILD_DIR)/os_programs_graphs
	$(BUILD_DIR)/tests/test_os_programs_project \
		"$(OS_PROGRAMS_ROOT)" "$(BUILD_DIR)/os_programs_graphs"


$(BUILD_DIR)/tests/test_custom: tests/test_custom.c \
	experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c \
		$(INGESTION_FRONTEND_OBJS) \
		$(BUILD_DIR)/analysis/ingestion.o \
		$(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB) $(EXPORT_LIB)
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(INGESTION_FRONTEND_CFLAGS) -Iexperiments/pdg_proto \
		tests/test_custom.c \
		experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c \
		$(INGESTION_FRONTEND_OBJS) \
		$(BUILD_DIR)/analysis/ingestion.o \
		-L$(BUILD_DIR) -lexport -ldfg -lcfg -lir -ltu \
		$(INGESTION_FRONTEND_LDFLAGS) -o $@

DIR ?= .
OUT ?= $(BUILD_DIR)/custom_graphs
INCLUDES ?=
EXTRA_CFLAGS ?=
EXCLUDE_DIRS ?=
STRICT ?= 0

test_custom: $(BUILD_DIR)/tests/test_custom
	@set -e; \
	RAW_DIR="$(DIR)"; \
	OUT_DIR="$(OUT)"; \
	case "$$RAW_DIR" in \
		"~") TARGET_DIR="$$HOME" ;; \
		"~/"*) TARGET_DIR="$$HOME/$${RAW_DIR#\~/}" ;; \
		*) TARGET_DIR="$$RAW_DIR" ;; \
	esac; \
	case "$$OUT_DIR" in \
		"~") OUT_DIR="$$HOME" ;; \
		"~/"*) OUT_DIR="$$HOME/$${OUT_DIR#\~/}" ;; \
	esac; \
	if [ ! -d "$$TARGET_DIR" ]; then \
		MAC_HOME=$$(printf '%s\n' "$(CURDIR)" | awk -F/ '$$2 == "Users" && $$3 != "" { print "/Users/" $$3 }'); \
		case "$$RAW_DIR" in \
			"~/"*) \
				if [ -n "$$MAC_HOME" ] && [ -d "$$MAC_HOME/$${RAW_DIR#\~/}" ]; then \
					TARGET_DIR="$$MAC_HOME/$${RAW_DIR#\~/}"; \
					echo "Resolved Lima/VM host path: $$TARGET_DIR"; \
				fi ;; \
		esac; \
	fi; \
	if [ ! -d "$$TARGET_DIR" ]; then \
		echo "Error: target directory '$$TARGET_DIR' (from DIR='$$RAW_DIR') does not exist." >&2; \
		echo "  Current working directory: $$(pwd)" >&2; \
		echo "  Visible parent siblings (..):" >&2; \
		ls -1 .. 2>/dev/null | sed 's/^/    ..\//' >&2 || true; \
		echo "  Visible grandparent siblings (../..):" >&2; \
		ls -1 ../.. 2>/dev/null | sed 's/^/    ..\/..\//' >&2 || true; \
		exit 1; \
	fi; \
	if [ "$$TARGET_DIR" != "/" ]; then \
		TARGET_DIR="$${TARGET_DIR%/}"; \
	fi; \
	mkdir -p "$$OUT_DIR"; \
	set --; \
	if [ "$(STRICT)" = "1" ]; then \
		set -- "$$@" "--strict"; \
	fi; \
	for ex in $(EXCLUDE_DIRS); do \
		set -- "$$@" "--exclude-dir=$$ex"; \
	done; \
	for exf in $(EXCLUDE_FILES); do \
		set -- "$$@" "--exclude-file=$$exf"; \
	done; \
	if [ "$(HAS_TREESITTER)" = "0" ] && [ -f "$$TARGET_DIR/src/analysis/frontend_treesitter.c" ]; then \
		set -- "$$@" "--exclude-file=frontend_treesitter.c"; \
	fi; \
	if [ -n "$(INCLUDES)" ]; then \
		for inc in $(INCLUDES); do \
			set -- "$$@" "$$inc"; \
		done; \
	else \
		OLD_IFS="$$IFS"; \
		IFS="$$(printf '\nx')"; IFS="$${IFS%x}"; \
		for dir in $$(find "$$TARGET_DIR" \
			\( ! -path "$$TARGET_DIR" \( \
				-name '.*' -o -name 'build' -o -name 'build-*' -o -name 'CMakeFiles' \
				-o -name 'cmake-build-*' -o -name '*.dSYM' -o -name 'tests' \
				-o -name 'experiments' -o -name 'venv' -o -name 'node_modules' \
				-o -name 'third_party' -o -name 'vendor' \
			\) \) -prune -o -type d -print 2>/dev/null); do \
			set -- "$$@" "-I$$dir"; \
		done; \
		IFS="$$OLD_IFS"; \
	fi; \
	for extra in $(HOST_EXTRA_INCLUDES) $(EXTRA_CFLAGS); do \
		set -- "$$@" "$$extra"; \
	done; \
	echo "Analysing project at: $$TARGET_DIR"; \
	echo "Output directory:     $$OUT_DIR"; \
	$(BUILD_DIR)/tests/test_custom "$$TARGET_DIR" "$$OUT_DIR" "$$@"

# Dynamic Multi-Machine Performance & Scalability Benchmark Suite
$(BUILD_DIR)/tests/test_benchmark: tests/test_benchmark.c \
		experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c \
		$(INGESTION_FRONTEND_OBJS) \
		$(BUILD_DIR)/analysis/ingestion.o \
		$(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB) $(EXPORT_LIB)
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(INGESTION_FRONTEND_CFLAGS) -Iexperiments/pdg_proto \
		tests/test_benchmark.c \
		experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c \
		$(INGESTION_FRONTEND_OBJS) \
		$(BUILD_DIR)/analysis/ingestion.o \
		-L$(BUILD_DIR) -lexport -ldfg -lcfg -lir -ltu \
		$(INGESTION_FRONTEND_LDFLAGS) -o $@

ifeq ($(UNAME_S),Darwin)
BENCH_WEBKIT_BIN = $(BUILD_DIR)/tests/bench_webkit_macos
$(BENCH_WEBKIT_BIN): tests/bench_webkit_macos.m
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) -Wall -Wextra -fobjc-arc -O2 \
		-framework Foundation -framework AppKit -framework WebKit -framework IOKit \
		$< -o $@
else
BENCH_WEBKIT_BIN =
endif

EXCLUDE_FILES ?=
BENCH_OUT ?= $(BUILD_DIR)/benchmarks
BENCH_WARMUP ?= 1
BENCH_RUNS ?= 3
BENCH_FRONTEND ?= both
BENCH_LEGACY ?= 0
BENCH_VIZ ?= 1
BENCH_BROWSER ?= 1
BENCH_MAX_PDG_NODES ?= 800
BENCH_MAX_PDG_EDGES ?= 3200

test_benchmark: $(BUILD_DIR)/tests/test_benchmark $(BENCH_WEBKIT_BIN)
	@set -e; \
	RAW_DIR="$(DIR)"; \
	OUT_DIR="$(BENCH_OUT)"; \
	case "$$RAW_DIR" in \
		"~") TARGET_DIR="$$HOME" ;; \
		"~/"*) TARGET_DIR="$$HOME/$${RAW_DIR#\~/}" ;; \
		*) TARGET_DIR="$$RAW_DIR" ;; \
	esac; \
	case "$$OUT_DIR" in \
		"~") OUT_DIR="$$HOME" ;; \
		"~/"*) OUT_DIR="$$HOME/$${OUT_DIR#\~/}" ;; \
	esac; \
	if [ ! -d "$$TARGET_DIR" ]; then \
		MAC_HOME=$$(printf '%s\n' "$(CURDIR)" | awk -F/ '$$2 == "Users" && $$3 != "" { print "/Users/" $$3 }'); \
		case "$$RAW_DIR" in \
			"~/"*) \
				if [ -n "$$MAC_HOME" ] && [ -d "$$MAC_HOME/$${RAW_DIR#\~/}" ]; then \
					TARGET_DIR="$$MAC_HOME/$${RAW_DIR#\~/}"; \
					echo "Resolved Lima/VM host path: $$TARGET_DIR"; \
				fi ;; \
		esac; \
	fi; \
	if [ ! -d "$$TARGET_DIR" ]; then \
		echo "Error: target directory '$$TARGET_DIR' (from DIR='$$RAW_DIR') does not exist." >&2; \
		echo "  Current working directory: $$(pwd)" >&2; \
		ls -1 .. 2>/dev/null | sed 's/^/    ..\//' >&2 || true; \
		ls -1 ../.. 2>/dev/null | sed 's/^/    ..\/..\//' >&2 || true; \
		exit 1; \
	fi; \
	if [ "$$TARGET_DIR" != "/" ]; then \
		TARGET_DIR="$${TARGET_DIR%/}"; \
	fi; \
	mkdir -p "$$OUT_DIR"; \
	set -- "--warmup=$(BENCH_WARMUP)" "--runs=$(BENCH_RUNS)" "--frontend=$(BENCH_FRONTEND)"; \
	if [ "$(STRICT)" = "1" ]; then \
		set -- "$$@" "--strict"; \
	fi; \
	if [ "$(BENCH_LEGACY)" = "1" ]; then \
		set -- "$$@" "--include-legacy"; \
	fi; \
	for ex in $(EXCLUDE_DIRS); do \
		set -- "$$@" "--exclude-dir=$$ex"; \
	done; \
	for exf in $(EXCLUDE_FILES); do \
		set -- "$$@" "--exclude-file=$$exf"; \
	done; \
	if [ "$(HAS_TREESITTER)" = "0" ] && [ -f "$$TARGET_DIR/src/analysis/frontend_treesitter.c" ]; then \
		set -- "$$@" "--exclude-file=frontend_treesitter.c"; \
	fi; \
	if [ -n "$(INCLUDES)" ]; then \
		for inc in $(INCLUDES); do \
			set -- "$$@" "$$inc"; \
		done; \
	else \
		OLD_IFS="$$IFS"; \
		IFS="$$(printf '\nx')"; IFS="$${IFS%x}"; \
		for dir in $$(find "$$TARGET_DIR" \
			\( ! -path "$$TARGET_DIR" \( \
				-name '.*' -o -name 'build' -o -name 'build-*' -o -name 'CMakeFiles' \
				-o -name 'cmake-build-*' -o -name '*.dSYM' -o -name 'tests' \
				-o -name 'experiments' -o -name 'venv' -o -name 'node_modules' \
				-o -name 'third_party' -o -name 'vendor' \
			\) \) -prune -o -type d -print 2>/dev/null); do \
			set -- "$$@" "-I$$dir"; \
		done; \
		IFS="$$OLD_IFS"; \
	fi; \
	for extra in $(HOST_EXTRA_INCLUDES) $(EXTRA_CFLAGS); do \
		set -- "$$@" "$$extra"; \
	done; \
	$(BUILD_DIR)/tests/test_benchmark "$$TARGET_DIR" "$$OUT_DIR" "$$@"; \
	if [ "$(BENCH_VIZ)" = "1" ]; then \
		if command -v node >/dev/null 2>&1; then \
			node tests/bench_visualization.js "$$OUT_DIR" "--max-pdg-nodes=$(BENCH_MAX_PDG_NODES)" "--max-pdg-edges=$(BENCH_MAX_PDG_EDGES)"; \
		else \
			echo "[skip] node not found; skipping ELK visualization layout benchmark."; \
		fi; \
	fi; \
	if [ -n "$(BENCH_WEBKIT_BIN)" ] && [ "$(BENCH_BROWSER)" = "1" ]; then \
		WEB_EXP="$$OUT_DIR/clang"; \
		if [ ! -f "$$WEB_EXP/project.analysis.json" ] && [ -f "$$OUT_DIR/treesitter/project.analysis.json" ]; then \
			WEB_EXP="$$OUT_DIR/treesitter"; \
		fi; \
		ELK_JS="$(BUILD_DIR)/elk.bundled.js"; \
		if [ ! -f "$$ELK_JS" ] && command -v curl >/dev/null 2>&1; then \
			curl -fsSL https://cdn.jsdelivr.net/npm/elkjs@0.9.3/lib/elk.bundled.js -o "$$ELK_JS" 2>/dev/null || true; \
		fi; \
		$(BENCH_WEBKIT_BIN) "$(CURDIR)" "$$WEB_EXP" "$$ELK_JS" "$$OUT_DIR/webkit_browser_benchmark.json"; \
	fi

ALL_DEPS := $(IR_OBJS:.o=.d) $(TU_OBJS:.o=.d) $(CFG_OBJS:.o=.d) $(DFG_OBJS:.o=.d) $(EXPORT_OBJS:.o=.d) \
	$(BUILD_DIR)/analysis/frontend_clang.d \
	$(BUILD_DIR)/analysis/frontend_treesitter.d \
	$(BUILD_DIR)/analysis/ingestion.d
-include $(ALL_DEPS)

clean:
	rm -rf $(BUILD_DIR)

rebuild:
	$(MAKE) clean
	$(MAKE) all imus

doctor:
	@bash scripts/doctor.sh

bootstrap-check:
	@bash scripts/bootstrap.sh --check

bootstrap:
	@bash scripts/bootstrap.sh

install: all imus
	@set -e; \
	DEST="$(DESTDIR)$(PREFIX)"; \
	MANIFEST="$$DEST/share/imus/install-manifest.txt"; \
	install -d "$$DEST/bin" "$$DEST/lib" "$$DEST/include/imus" "$$DEST/share/imus/graph-ui"; \
	: > "$$MANIFEST.tmp"; \
	install -m 0755 "$(IMUS_BIN)" "$$DEST/bin/imus"; \
	echo "bin/imus" >> "$$MANIFEST.tmp"; \
	for lib in $(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB) $(EXPORT_LIB); do \
		bname=$$(basename "$$lib"); \
		install -m 0644 "$$lib" "$$DEST/lib/$$bname"; \
		echo "lib/$$bname" >> "$$MANIFEST.tmp"; \
	done; \
	for hdr in $$(cd "$(INC_DIR)" && find . -type f -name '*.h' | sort); do \
		rel="$${hdr#./}"; \
		install -d "$$DEST/include/imus/$$(dirname "$$rel")"; \
		install -m 0644 "$(INC_DIR)/$$rel" "$$DEST/include/imus/$$rel"; \
		echo "include/imus/$$rel" >> "$$MANIFEST.tmp"; \
	done; \
	for ui in analysis.html analysis.js index.html graph.js schema.json; do \
		if [ -f "graph-ui/$$ui" ]; then \
			install -m 0644 "graph-ui/$$ui" "$$DEST/share/imus/graph-ui/$$ui"; \
			echo "share/imus/graph-ui/$$ui" >> "$$MANIFEST.tmp"; \
		fi; \
	done; \
	echo "share/imus/install-manifest.txt" >> "$$MANIFEST.tmp"; \
	mv "$$MANIFEST.tmp" "$$MANIFEST"; \
	echo "Installed IMUS to $$DEST (manifest: $$MANIFEST)"

install-user:
	$(MAKE) install PREFIX="$(USER_PREFIX)"

install-local:
	$(MAKE) install PREFIX="$(LOCAL_PREFIX)"

uninstall:
	@bash uninstall.sh --prefix "$(DESTDIR)$(PREFIX)"

test_install:
	@bash tests/test_install.sh
