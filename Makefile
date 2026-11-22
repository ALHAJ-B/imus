CC ?= clang
CFLAGS ?= -Wall -Wextra -Wpedantic -std=c11 -O2 -g -Iinclude
AR ?= ar
ARFLAGS ?= rcs

BUILD_DIR ?= build
SRC_DIR ?= src
INC_DIR ?= include

IR_SRCS = $(wildcard $(SRC_DIR)/ir/*.c)
IR_OBJS = $(patsubst $(SRC_DIR)/ir/%.c,$(BUILD_DIR)/ir/%.o,$(IR_SRCS))

TARGET_LIB = $(BUILD_DIR)/libir.a

.PHONY: all clean test

all: $(TARGET_LIB)

test: $(TARGET_LIB)
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CFLAGS) tests/test_ir.c -L$(BUILD_DIR) -lir -o $(BUILD_DIR)/tests/test_ir
	@echo "Running tests..."
	@$(BUILD_DIR)/tests/test_ir

$(BUILD_DIR)/ir/%.o: $(SRC_DIR)/ir/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET_LIB): $(IR_OBJS)
	@mkdir -p $(BUILD_DIR)
	@if [ -n "$(IR_OBJS)" ]; then \
		$(AR) $(ARFLAGS) $@ $(IR_OBJS); \
		echo "Built $@"; \
	else \
		echo "No source files compiled yet."; \
	fi

clean:
	rm -rf $(BUILD_DIR)
