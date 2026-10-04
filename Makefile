# INE5418 - Distributed Computing - 2026/2
# Assignment 1: Distributed File Transfer

CC       := gcc
CSTD     := -std=c11
WARN     := -Wall -Wextra -Werror
INCLUDES := -Isrc
DEFINES  := -D_GNU_SOURCE

# make DEBUG=1 swaps optimisation for sanitizers.
ifdef DEBUG
  OPT      := -O0 -g
  SANITIZE := -fsanitize=address,undefined
else
  OPT      := -O2
  SANITIZE :=
endif

# -MMD -MP makes gcc emit a .d file per object listing the headers it read,
# so editing protocol.h rebuilds everything that includes it.
CFLAGS  := $(CSTD) $(WARN) $(OPT) $(SANITIZE) $(INCLUDES) $(DEFINES) -MMD -MP
LDFLAGS := $(SANITIZE)

BUILD  := build
OBJDIR := $(BUILD)/obj

COMMON_SRCS   := $(wildcard src/common/*.c)
SENDER_SRCS   := $(wildcard src/sender/*.c)
RECEIVER_SRCS := $(wildcard src/receiver/*.c)

COMMON_OBJS   := $(patsubst src/%.c,$(OBJDIR)/%.o,$(COMMON_SRCS))
SENDER_OBJS   := $(patsubst src/%.c,$(OBJDIR)/%.o,$(SENDER_SRCS))
RECEIVER_OBJS := $(patsubst src/%.c,$(OBJDIR)/%.o,$(RECEIVER_SRCS))
ALL_OBJS      := $(COMMON_OBJS) $(SENDER_OBJS) $(RECEIVER_OBJS)
DEPS          := $(ALL_OBJS:.o=.d)

SENDER     := $(BUILD)/sender
RECEIVER   := $(BUILD)/receiver
FILESERVER := $(BUILD)/fileserver

# C unit tests: one binary each, linked against the objects they test.
UNIT_TESTS := $(BUILD)/test_crc32 $(BUILD)/test_protocol $(BUILD)/test_meta

.PHONY: all web clean test unit
all: $(SENDER) $(RECEIVER)

$(SENDER): $(SENDER_OBJS) $(COMMON_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) -o $@ $^

$(RECEIVER): $(RECEIVER_OBJS) $(COMMON_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) -o $@ $^

$(OBJDIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

web: $(FILESERVER)
$(FILESERVER): web/main.go web/go.mod
	@mkdir -p $(dir $@)
	cd web && go build -o ../$(FILESERVER) .

clean:
	rm -rf $(BUILD)

$(BUILD)/test_crc32: tests/test_crc32.c $(COMMON_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

$(BUILD)/test_protocol: tests/test_protocol.c $(COMMON_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

$(BUILD)/test_meta: tests/test_meta.c $(OBJDIR)/receiver/meta.o $(COMMON_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

# Runs every unit test; stops at the first one that fails.
unit: $(UNIT_TESTS)
	@for t in $(UNIT_TESTS); do echo "== $$t"; $$t || exit 1; done

test: all unit
	@echo "TODO(#15): wire up tests/run.sh for the end-to-end suites"

-include $(DEPS)
