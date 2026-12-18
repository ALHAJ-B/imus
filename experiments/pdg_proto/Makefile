ROOT := ../..
BUILD_DIR := $(ROOT)/build-pdg-proto
ROOT_BUILD_DIR := build-pdg-proto
CC ?= cc
CFLAGS ?= -Wall -Wextra -Wpedantic -std=c11 -D_POSIX_C_SOURCE=200809L -O2 -g
CPPFLAGS += -I$(ROOT)/include -I.

.PHONY: all core-libs test clean

all: test

core-libs:
	$(MAKE) -C $(ROOT) BUILD_DIR=$(ROOT_BUILD_DIR) all

$(BUILD_DIR)/tests/test_pdg: pdg.c pdg.h pdg_json.c pdg_json.h test_pdg.c | core-libs
	@mkdir -p $(BUILD_DIR)/tests
	$(CC) $(CPPFLAGS) $(CFLAGS) pdg.c pdg_json.c test_pdg.c -L$(BUILD_DIR) -ldfg -lcfg -lir -o $@

test: $(BUILD_DIR)/tests/test_pdg
	$(BUILD_DIR)/tests/test_pdg

clean:
	rm -f $(BUILD_DIR)/tests/test_pdg
