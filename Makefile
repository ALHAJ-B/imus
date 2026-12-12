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
    CLANG_CFLAGS ?=
    CLANG_LDFLAGS ?= -lclang
    TS_CFLAGS ?=
    TS_LDFLAGS ?= -ltree-sitter -ltree-sitter-c
endif

# Core IR Sources
IR_SRCS = $(wildcard $(SRC_DIR)/ir/*.c)
IR_OBJS = $(patsubst $(SRC_DIR)/ir/%.c,$(BUILD_DIR)/ir/%.o,$(IR_SRCS))

# Translation Unit Subsystem Sources
TU_SRCS = $(wildcard $(SRC_DIR)/tu/*.c)
TU_OBJS = $(patsubst $(SRC_DIR)/tu/%.c,$(BUILD_DIR)/tu/%.o,$(TU_SRCS))

TARGET_LIB = $(BUILD_DIR)/libir.a
TU_LIB = $(BUILD_DIR)/libtu.a

.PHONY: all clean test test_clang test_treesitter test_all

all: $(TARGET_LIB) $(TU_LIB)

# Object files for core IR
$(BUILD_DIR)/ir/%.o: $(SRC_DIR)/ir/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Object files for Translation Unit subsystem
$(BUILD_DIR)/tu/%.o: $(SRC_DIR)/tu/%.c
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

# Core IR & Translation Unit Tests (no external dependencies)
test: $(TARGET_LIB) $(TU_LIB)
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) tests/test_ir.c -L$(BUILD_DIR) -lir -ltu -o $(BUILD_DIR)/tests/test_ir
	$(CC) $(CFLAGS) tests/test_type_node.c -L$(BUILD_DIR) -lir -o $(BUILD_DIR)/tests/test_type_node
	$(CC) $(CFLAGS) tests/test_translation_unit.c $(SRC_DIR)/reconciliation/registry.c -L$(BUILD_DIR) -lir -ltu -o $(BUILD_DIR)/tests/test_translation_unit
	@echo "Running core IR unit tests..."
	@$(BUILD_DIR)/tests/test_ir
	@echo ""
	@$(BUILD_DIR)/tests/test_type_node
	@echo ""
	@$(BUILD_DIR)/tests/test_translation_unit

# Clang Frontend Object
$(BUILD_DIR)/analysis/frontend_clang.o: $(SRC_DIR)/analysis/frontend_clang.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CLANG_CFLAGS) -c $< -o $@

# Clang Extraction Test (requires libclang)
test_clang: $(TARGET_LIB) $(BUILD_DIR)/analysis/frontend_clang.o
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(CLANG_CFLAGS) tests/test_clang_extraction.c $(BUILD_DIR)/analysis/frontend_clang.o \
		-L$(BUILD_DIR) -lir $(CLANG_LDFLAGS) -o $(BUILD_DIR)/tests/test_clang_extraction
	@echo "Running Clang extraction test..."
	@$(BUILD_DIR)/tests/test_clang_extraction tests/fixtures/basic.c
	@echo ""
	@$(BUILD_DIR)/tests/test_clang_extraction tests/fixtures/structures.c
	@echo ""

# Tree-sitter Frontend Object
$(BUILD_DIR)/analysis/frontend_treesitter.o: $(SRC_DIR)/analysis/frontend_treesitter.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(TS_CFLAGS) -c $< -o $@

# Tree-sitter Extraction Test (requires tree-sitter & tree-sitter-c)
test_treesitter: $(TARGET_LIB) $(BUILD_DIR)/analysis/frontend_treesitter.o
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) $(TS_CFLAGS) tests/test_treesitter_extraction.c $(BUILD_DIR)/analysis/frontend_treesitter.o \
		-L$(BUILD_DIR) -lir $(TS_LDFLAGS) -o $(BUILD_DIR)/tests/test_treesitter_extraction
	@echo "Running Tree-sitter extraction test..."
	@$(BUILD_DIR)/tests/test_treesitter_extraction tests/fixtures/basic.c
	@echo ""
	@$(BUILD_DIR)/tests/test_treesitter_extraction tests/fixtures/structures.c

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



clean:
	rm -rf $(BUILD_DIR)
