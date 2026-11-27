# --- Configuration ----------------------------------
BUILD_DIR  := build
SRC_DIR    := .
TEST_DIR   := test

CC       ?= gcc
CPPFLAGS := -Isrc
CFLAGS   := -std=gnu99 -pedantic -D_GNU_SOURCE
CFLAGS   += -Wall -Wextra -Wuninitialized -Wmaybe-uninitialized
LDFLAGS  := -ldl -lm

ifdef DEBUG
CFLAGS  += -g -Og -fsanitize=undefined -fno-omit-frame-pointer
LDFLAGS += -fsanitize=undefined
else
CFLAGS  += -O2 -DRELEASE
endif

ifdef ASAN
CFLAGS  += -fsanitize=address
LDFLAGS += -fsanitize=address
endif

ifdef TSAN
CFLAGS  += -fsanitize=thread
LDFLAGS += -fsanitize=thread
endif

# --- Source discovery --------------------------------
SRCS        := $(wildcard $(SRC_DIR)/*.c)
TEST_SRCS   := $(wildcard $(TEST_DIR)/*.c)

OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SRCS))
TEST_OBJS   := $(patsubst %.c,$(BUILD_DIR)/%.o,$(TEST_SRCS))

DEPS     := $(OBJS:.o=.d)

.PHONY: all debug sanitized clean compdb test
.SECONDARY: $(ALL_OBJS)

# --- Top-level targets --------------------------------
all: ttable

debug:
	$(MAKE) DEBUG=1 all

asan:
	$(MAKE) DEBUG=1 ASAN=1 all

tsan:
	$(MAKE) DEBUG=1 TSAN=1 all

# --- Link rules ----------------------------------------
ttable: $(OBJS)
	$(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)

test/main: $(TEST_OBJS) $(OBJS)
	$(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)

test: test/main
	./test/main
	rm -f test/main

# --- Compile rule (single pattern rule for every dir) --
$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

# --- Housekeeping ----------------------------------------
clean:
	rm -rf $(BUILD_DIR) ttable test/main

compdb:
	bear -- $(MAKE)

-include $(DEPS)
