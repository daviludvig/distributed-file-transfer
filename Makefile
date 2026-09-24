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

.PHONY: all web clean test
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

test: all
	@echo "TODO(#15): wire up tests/run.sh"

-include $(DEPS)
