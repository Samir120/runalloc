CC    := gcc
BUILD := build
SAN   :=
SEED  := 1
OPS   := 1000000

WARN := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wvla \
        -Wstrict-prototypes -Wmissing-prototypes -Wcast-align -Wnull-dereference \
        -Wdouble-promotion -Werror

COMMA    := ,
SANITIZE := undefined$(if $(SAN),$(COMMA)$(SAN))

CPPFLAGS  := -D_GNU_SOURCE -Iinclude -Isrc -MMD -MP
CFLAGS    := -std=c23 $(WARN)
OPTFLAGS  := -O2
TESTFLAGS := -O0 -g -fsanitize=$(SANITIZE) -fno-sanitize-recover=all -fno-omit-frame-pointer

# Sanitizer variants get their own directory so their objects never mix.
TDIR := $(BUILD)/test$(if $(SAN),-$(SAN))

FORMATTED := $(wildcard include/*.h src/*.[ch] shim/*.c tests/*.[ch] bench/*.c)
SRC       := $(wildcard src/*.c)
TESTS     := $(wildcard tests/test_*.c)
STRESS    := $(wildcard tests/stress.c)

BUILD_OBJ  := $(SRC:%.c=$(BUILD)/release/%.o)
LINT_OBJ   := $(SRC:%.c=$(BUILD)/lint/%.o)
TEST_OBJ   := $(SRC:%.c=$(TDIR)/%.o)
TEST_BIN   := $(TESTS:tests/%.c=$(TDIR)/bin/%)
STRESS_BIN := $(STRESS:tests/%.c=$(TDIR)/bin/%)

.DELETE_ON_ERROR:
.PHONY: check fmt build lint test stress clean

check: fmt build lint test stress
	@echo "check: OK"

fmt:
	clang-format --dry-run --Werror $(FORMATTED)

build: $(BUILD_OBJ)

lint: $(LINT_OBJ)

test: $(TEST_BIN)
	@set -e; for t in $^; do echo "test: $$t"; ./$$t; done

stress: $(STRESS_BIN)
	@set -e; for t in $^; do echo "stress: seed=$(SEED) ops=$(OPS)"; ./$$t $(SEED) $(OPS); done

clean:
	rm -rf $(BUILD)

$(BUILD)/release/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(OPTFLAGS) -c $< -o $@

$(BUILD)/lint/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(OPTFLAGS) -fanalyzer -c $< -o $@

$(TDIR)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(TESTFLAGS) -c $< -o $@

$(TDIR)/bin/%: $(TDIR)/tests/%.o $(TEST_OBJ)
	@mkdir -p $(@D)
	$(CC) $(TESTFLAGS) $^ -o $@

.SECONDARY:

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
