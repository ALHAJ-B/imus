CC ?= clang
CFLAGS ?= -Wall -Wextra -Wpedantic -std=c11 -D_POSIX_C_SOURCE=200809L -O2 -g -Iinclude
AR ?= ar
ARFLAGS ?= rcs

BUILD_DIR ?= build
SRC_DIR ?= src
INC_DIR ?= include

# Detect OS (macOS vs Linux/Alpine)
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
    LLVM_PREFIX ?= $(shell brew --prefix llvm 2>/dev/null || echo /opt/homebrew/opt/llvm)
    CLANG_CFLAGS ?= -I$(LLVM_PREFIX)/include
    CLANG_LDFLAGS ?= -L$(LLVM_PREFIX)/lib -lclang
    TS_CFLAGS ?=
    TS_LDFLAGS ?= -ltree-sitter -ltree-sitter-c
else
    # Linux (Alpine / musl / Debian)
    LLVM_CONFIG ?= llvm-config
    LLVM_INCLUDEDIR := $(shell $(LLVM_CONFIG) --includedir 2>/dev/null)
    LLVM_LIBDIR := $(shell $(LLVM_CONFIG) --libdir 2>/dev/null)
    CLANG_CFLAGS ?= $(if $(LLVM_INCLUDEDIR),-I$(LLVM_INCLUDEDIR),)
    CLANG_LDFLAGS ?= $(if $(LLVM_LIBDIR),-L$(LLVM_LIBDIR) )-lclang
    TS_CFLAGS ?=
    TS_LDFLAGS ?= -ltree-sitter -ltree-sitter-c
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

TARGET_LIB = $(BUILD_DIR)/libir.a
TU_LIB = $(BUILD_DIR)/libtu.a
CFG_LIB = $(BUILD_DIR)/libcfg.a
DFG_LIB = $(BUILD_DIR)/libdfg.a

.PHONY: all clean test test_clang test_treesitter test_all test_os_programs

all: $(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB)

# Object files for core IR
$(BUILD_DIR)/ir/%.o: $(SRC_DIR)/ir/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Object files for Translation Unit subsystem
$(BUILD_DIR)/tu/%.o: $(SRC_DIR)/tu/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Object files for CFG subsystem
$(BUILD_DIR)/cfg/%.o: $(SRC_DIR)/cfg/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Object files for DFG subsystem
$(BUILD_DIR)/dfg/%.o: $(SRC_DIR)/dfg/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Static library for core IR
$(TARGET_LIB): $(IR_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(IR_OBJS)" ]; then \
		$(AR) $(ARFLAGS) $@ $(IR_OBJS); \
		echo "Built $@"; \
	else \
		echo "No source files compiled yet."; \
	fi

# Static library for Translation Unit subsystem
$(TU_LIB): $(TU_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(TU_OBJS)" ]; then \
		$(AR) $(ARFLAGS) $@ $(TU_OBJS); \
		echo "Built $@"; \
	else \
		echo "No TU source files compiled yet."; \
	fi

# Static library for CFG subsystem
$(CFG_LIB): $(CFG_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(CFG_OBJS)" ]; then \
		$(AR) $(ARFLAGS) $@ $(CFG_OBJS); \
		echo "Built $@"; \
	else \
		echo "No CFG source files compiled yet."; \
	fi

# Static library for DFG subsystem
$(DFG_LIB): $(DFG_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(DFG_OBJS)" ]; then \
		$(AR) $(ARFLAGS) $@ $(DFG_OBJS); \
		echo "Built $@"; \
	else \
		echo "No DFG source files compiled yet."; \
	fi

# Core IR, Translation Unit, CFG & DFG Unit Tests (no external dependencies)
test: $(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB)
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) tests/test_ir.c -L$(BUILD_DIR) -lir -ltu -o $(BUILD_DIR)/tests/test_ir
	$(CC) $(CFLAGS) tests/test_type_node.c -L$(BUILD_DIR) -lir -o $(BUILD_DIR)/tests/test_type_node
	$(CC) $(CFLAGS) tests/test_translation_unit.c $(SRC_DIR)/reconciliation/registry.c -L$(BUILD_DIR) -lir -ltu -o $(BUILD_DIR)/tests/test_translation_unit
	$(CC) $(CFLAGS) tests/test_cfg.c -L$(BUILD_DIR) -lcfg -lir -o $(BUILD_DIR)/tests/test_cfg
	$(CC) $(CFLAGS) tests/test_dfg.c -L$(BUILD_DIR) -ldfg -lcfg -lir -o $(BUILD_DIR)/tests/test_dfg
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

# Clang Frontend Object
$(BUILD_DIR)/analysis/frontend_clang.o: $(SRC_DIR)/analysis/frontend_clang.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CLANG_CFLAGS) -c $< -o $@

# Clang Extraction Test (requires libclang)
test_clang: $(TARGET_LIB) $(CFG_LIB) $(DFG_LIB) $(BUILD_DIR)/analysis/frontend_clang.o
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(CLANG_CFLAGS) tests/test_clang_extraction.c $(BUILD_DIR)/analysis/frontend_clang.o \
		-L$(BUILD_DIR) -ldfg -lcfg -lir $(CLANG_LDFLAGS) -o $(BUILD_DIR)/tests/test_clang_extraction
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
	$(CC) $(CFLAGS) $(TS_CFLAGS) -c $< -o $@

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
	$(CC) $(CFLAGS) $(CLANG_CFLAGS) $(TS_CFLAGS) -c $< -o $@

# Multi-file Ingestion & Reconciliation Integration Test
test_ingestion: $(TARGET_LIB) $(TU_LIB) $(BUILD_DIR)/analysis/frontend_clang.o $(BUILD_DIR)/analysis/frontend_treesitter.o $(BUILD_DIR)/analysis/ingestion.o
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(CLANG_CFLAGS) $(TS_CFLAGS) tests/test_ingestion_reconciliation.c \
		$(BUILD_DIR)/analysis/ingestion.o \
		$(BUILD_DIR)/analysis/frontend_clang.o \
		$(BUILD_DIR)/analysis/frontend_treesitter.o \
		-L$(BUILD_DIR) -lir -ltu $(CLANG_LDFLAGS) $(TS_LDFLAGS) -o $(BUILD_DIR)/tests/test_ingestion_reconciliation
	@echo "Running Multi-file Ingestion & Reconciliation integration test..."
	@$(BUILD_DIR)/tests/test_ingestion_reconciliation

test_all: test test_clang test_treesitter test_ingestion

# C-only project integration run against the sibling os_programs repository.
OS_PROGRAMS_ROOT ?= ../../os_programs
$(BUILD_DIR)/tests/test_os_programs_project: tests/test_os_programs_project.c \
		experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c \
		$(BUILD_DIR)/analysis/frontend_clang.o \
		$(BUILD_DIR)/analysis/frontend_treesitter.o \
		$(BUILD_DIR)/analysis/ingestion.o \
		$(TARGET_LIB) $(TU_LIB) $(CFG_LIB) $(DFG_LIB)
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(CLANG_CFLAGS) -Iexperiments/pdg_proto \
		tests/test_os_programs_project.c \
		experiments/pdg_proto/pdg.c experiments/pdg_proto/pdg_json.c \
		$(BUILD_DIR)/analysis/frontend_clang.o \
		$(BUILD_DIR)/analysis/frontend_treesitter.o \
		$(BUILD_DIR)/analysis/ingestion.o \
		-L$(BUILD_DIR) -ldfg -lcfg -ltu -lir \
		$(CLANG_LDFLAGS) $(TS_LDFLAGS) -o $@

test_os_programs: $(BUILD_DIR)/tests/test_os_programs_project
	@mkdir -p $(BUILD_DIR)/os_programs_graphs
	$(BUILD_DIR)/tests/test_os_programs_project \
		"$(OS_PROGRAMS_ROOT)" "$(BUILD_DIR)/os_programs_graphs"



clean:
	rm -rf $(BUILD_DIR)
