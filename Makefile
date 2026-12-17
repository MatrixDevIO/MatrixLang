# MatrixLang —— Unix / GNU Make 构建
CC      ?= cc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Iinclude
BUILD   := build

CORE_SRC := src/value.c src/lexer.c src/parser.c src/interp.c src/builtins.c src/module.c
MX_SRC   := $(CORE_SRC) src/main.c
TEST_SRC := $(CORE_SRC) tests/test_mx.c
HEADERS  := include/mx.h

.PHONY: all run test clean install

all: $(BUILD)/mx $(BUILD)/mx-tests

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/mx: $(MX_SRC) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) $(MX_SRC) -o $@

$(BUILD)/mx-tests: $(TEST_SRC) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) $(TEST_SRC) -o $@

run: $(BUILD)/mx
	$(BUILD)/mx run programs/hello.mx

test: $(BUILD)/mx-tests
	$(BUILD)/mx-tests .

clean:
	rm -rf $(BUILD)
