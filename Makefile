# UART ACT Framework / M-Mode Validation Tool
#
# Common targets:
#   make               Build uart_demo and uart_echo_server
#   make test          Build and run unit tests
#   make software-test Run full software integration test using socat
#   make clean         Remove build files
#   make install       Install uart_demo to /usr/local/bin
#
# Cross-compile example:
#   make CC=riscv64-unknown-linux-gnu-gcc

CC ?= gcc

# CPPFLAGS is used for include paths and feature macros.
CPPFLAGS := -Iinclude \
            -D_POSIX_C_SOURCE=200809L \
            -D_DEFAULT_SOURCE

# Warning flags are kept strict enough to catch common mistakes.
CFLAGS := -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 \
          -Wno-unused-parameter \
          -g -O2

LDFLAGS :=

# openpty() in the unit tests needs libutil on Linux.
LDLIBS_TEST := -lutil

SRC_DIR := src
TEST_DIR := tests
BUILD_DIR := build

DRIVER_SRC := $(SRC_DIR)/uart_driver.c
MAIN_SRC   := $(SRC_DIR)/main.c
ECHO_SRC   := $(SRC_DIR)/uart_echo_server.c
TEST_SRC   := $(TEST_DIR)/test_uart_driver.c

DEMO_BIN := $(BUILD_DIR)/uart_demo
ECHO_BIN := $(BUILD_DIR)/uart_echo_server
TEST_BIN := $(BUILD_DIR)/test_uart_driver

.PHONY: all test software-test clean install help

all: $(BUILD_DIR) $(DEMO_BIN) $(ECHO_BIN)
	@echo ""
	@echo "Build complete:"
	@echo "  $(DEMO_BIN)  - main UART validation tool"
	@echo "  $(ECHO_BIN)  - virtual echo server"
	@echo ""
	@echo "Run 'make test' for unit tests."
	@echo "Run 'make software-test' for virtual UART integration test."

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Main demo binary. This links the UART driver with the CLI program.
$(DEMO_BIN): $(DRIVER_SRC) $(MAIN_SRC) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@ $(LDFLAGS)

# Echo server used for no-hardware testing with socat pseudo-terminals.
$(ECHO_BIN): $(ECHO_SRC) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@ $(LDFLAGS)

# Unit tests use openpty(), so they link with -lutil.
$(TEST_BIN): $(DRIVER_SRC) $(TEST_SRC) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@ $(LDFLAGS) $(LDLIBS_TEST)

test: $(TEST_BIN)
	@echo "----------------------------------------"
	@echo "Running unit tests..."
	@echo "----------------------------------------"
	$(TEST_BIN)
	@echo "----------------------------------------"

# Full software-only integration test.
# Requires socat and both binaries from the normal build.
software-test: all
	./scripts/run_software_test.sh

install: $(DEMO_BIN)
	install -m 755 $(DEMO_BIN) /usr/local/bin/uart_demo
	@echo "Installed: /usr/local/bin/uart_demo"

clean:
	rm -rf $(BUILD_DIR)

help:
	@echo "Targets:"
	@echo "  make               Build uart_demo and uart_echo_server"
	@echo "  make test          Build and run unit tests"
	@echo "  make software-test Run software integration test using socat"
	@echo "  make clean         Remove build directory"
	@echo "  make install       Install uart_demo to /usr/local/bin"
	@echo ""
	@echo "Cross-compile:"
	@echo "  make CC=riscv64-unknown-linux-gnu-gcc"