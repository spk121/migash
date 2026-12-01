# GNU Makefile for migash (Linux + GCC only)
# Supports: POSIX and ISO_C API modes
# Features: Debug/Release, sanitizers, coverage, shared libs in Debug for
# strict linking, tests via 'make check'

CC := gcc
AR := ar
RM := rm -f
RMDIR := rm -rf
MKDIR := mkdir -p

# Default target
.PHONY: all
all: migash

# --------------------------------------------------------------------------
# Configuration variables (override on command line if needed)
# --------------------------------------------------------------------------

# API_TYPE: POSIX, UCRT or ISO_C
API_TYPE ?= ISO_C

# BUILD_TYPE: Debug or Release
BUILD_TYPE ?= Debug

# Optional features
ENABLE_SANITIZERS ?= 0
ENABLE_COVERAGE ?= 0
ENABLE_ARENA_STATS ?= 0

# Derived flags
ifeq ($(BUILD_TYPE),Debug)
  CFLAGS_BASE := -O0 -g3
else
  CFLAGS_BASE := -O2
endif

CFLAGS_COMMON := -std=c2x -Wall

CFLAGS_EXTRA := -Wextra -Wpedantic -Wshadow -Wformat=2 \
	-Wformat-signedness -Wformat-security -Wconversion \
	-Wsign-conversion -Wnull-dereference -Wdouble-promotion \
	-Wstrict-prototypes -Wmissing-prototypes -Wold-style-definition \
	-Wmissing-declarations -Wcast-align -Wcast-qual -Wunused \
	-Wvla -Wswitch-default -Wswitch-enum -Wfloat-equal -Wundef \
	-fanalyzer -Wlogical-op -Warith-conversion -Wduplicated-cond \
	-Wduplicated-branches

# For EMACS
# CFLAGS_COMMON += -fno-diagnostics-color -fdiagnostics-urls=never

# Flags based on API type and C library
# The sources select the platform API with MIGA_POSIX_API / MIGA_UCRT_API /
# MIGA_ISO_C_API, defined both on the command line and in the generated
# include/miga/migaconf.h (see CMakeLists.txt and configure.ac).
ifeq ($(API_TYPE),ISO_C)
  VISIBILITY :=
  API_MACRO := MIGA_ISO_C_API
  API_DEFINE := -D$(API_MACRO)=1
endif
ifeq ($(API_TYPE),UCRT)
  VISIBILITY :=
  API_MACRO := MIGA_UCRT_API
  API_DEFINE := -D$(API_MACRO)=1
endif
ifeq ($(API_TYPE),POSIX)
  # FIXME: do proper visibility and declspec for share objects
  # VISIBILITY := -fvisibility=hidden
  VISIBILITY :=
  API_MACRO := MIGA_POSIX_API
  API_DEFINE := -D$(API_MACRO)=1 -D_POSIX_C_SOURCE=202405L -D_XOPEN_SOURCE=700
endif

# Debug/Release macro
ifeq ($(BUILD_TYPE),Debug)
  BUILD_DEFINE := -DMIGA_DEBUG_BUILD
else
  BUILD_DEFINE := -DMIGA_RELEASE_BUILD
endif

# Sanitizers / Coverage
ifeq ($(ENABLE_SANITIZERS),1)
  SAN_FLAGS := -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS_SAN := -fsanitize=address,undefined
endif

ifeq ($(ENABLE_COVERAGE),1)
  COV_FLAGS := -O0 --coverage
  LDFLAGS_COV := --coverage
endif

# Library type: shared in Debug (for --no-undefined checking), static in Release
# ifeq ($(BUILD_TYPE),Debug)
ifeq ($(BUILD_TYPE),XXX)
  LIB_TYPE := shared
  LIB_EXT := so
  LIB_FLAGS := -shared -Wl,--no-undefined
  PIC_FLAGS := -fPIC
else
  LIB_TYPE := static
  LIB_EXT := a
  LIB_FLAGS :=
  PIC_FLAGS :=
endif

# Final compiler flags
CFLAGS := $(CFLAGS_BASE) $(CFLAGS_COMMON) $(VISIBILITY) $(SAN_FLAGS) \
	$(COV_FLAGS) $(API_DEFINE) $(BUILD_DEFINE) -I src -I include

LDFLAGS := $(LDFLAGS_SAN) $(LDFLAGS_COV)

# --------------------------------------------------------------------------
# Directories
# --------------------------------------------------------------------------

BUILD_DIR := build/$(BUILD_TYPE)_$(API_TYPE)
BIN_DIR := $(BUILD_DIR)/bin
LIB_DIR := $(BUILD_DIR)/lib
OBJ_DIR := $(BUILD_DIR)/obj
TEST_DIR := $(BUILD_DIR)/test

$(shell $(MKDIR) $(BIN_DIR) $(LIB_DIR) $(OBJ_DIR) $(TEST_DIR) $(BUILD_DIR)/include/miga)

# The generated configuration header lives in the build directory
CFLAGS += -I $(BUILD_DIR)/include

# Generated configuration header, as produced by configure / CMake
CONFIG_HEADER := $(BUILD_DIR)/include/miga/migaconf.h
ifeq ($(ENABLE_ARENA_STATS),1)
  ARENA_STATS_DEFINE := \#define MIGA_ARENA_STATS 1
else
  ARENA_STATS_DEFINE := /* \#undef MIGA_ARENA_STATS */
endif
# The version, from the project() line of CMakeLists.txt
VERSION := $(shell sed -n 's/^project.migash VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
$(CONFIG_HEADER): include/miga/migaconf.h.in CMakeLists.txt
	sed -e 's|@CONFIG_DEFINE@|#define $(API_MACRO) 1|' \
	    -e 's|@ARENA_STATS_DEFINE@|$(ARENA_STATS_DEFINE)|' \
	    -e 's|@VERSION@|$(VERSION)|' $< > $@

# --------------------------------------------------------------------------
# Source lists (mirroring the CMake structure)
# --------------------------------------------------------------------------

MIGABASE_SOURCES := \
src/getopt.c \
src/glob_util.c \
src/lib.c \
src/logging.c \
src/pattern_removal.c \
src/string_t.c \
src/strlist.c \
src/xalloc.c

MIGASTORE_SOURCES := \
src/alias.c \
src/alias_array.c \
src/alias_store.c \
src/ast.c \
src/fd_table.c \
src/func_map.c \
src/func_store.c \
src/gnode.c \
src/gprint.c \
src/job_store.c \
src/sig_act.c \
src/token.c \
src/token_array.c \
src/trap_store.c \
src/variable_map.c \
src/variable_store.c

MIGALOGIC_SOURCES := \
src/arithmetic.c \
src/builtins.c \
src/builtin_store.c \
src/exec.c \
src/exec_command.c \
src/exec_frame_expander.c \
src/exec_frame.c \
src/exec_redirect.c \
src/frame.c \
src/lower.c \
src/lexer.c \
src/lexer_arith_exp.c \
src/lexer_cmd_subst.c \
src/lexer_heredoc.c \
src/lexer_normal.c \
src/lexer_squote.c \
src/lexer_dquote.c \
src/lexer_param_exp.c \
src/tokenizer.c \
src/parse_session.c \
src/parser.c \
src/positional_params.c \
src/shell.c \
src/shell_main.c \
src/trap_controller.c

# The program is a call of exec_shell_main(), which is in the library
MAIN_SOURCE := src/main.c

CTEST_OBJ_SOURCE := test/ctest/ctest.c

# Test sources
BASE_TESTS := \
test/unit/test_xalloc_ctest.c \
test/unit/test_getopt_ctest.c \
test/unit/test_string_ctest.c

STORE_TESTS := \
test/unit/test_alist_ctest.c \
test/unit/test_ast_ctest.c \
test/unit/test_sig_act_ctest.c

LOGIC_TESTS := \
	test/unit/test_alias_ctest.c \
	test/unit/test_arithmetic_ctest.c \
	test/unit/test_ast_heredoc_ctest.c \
	test/unit/test_exec_ctest.c \
	test/unit/test_fd_table_ctest.c \
	test/unit/test_func_store_ctest.c \
	test/unit/test_job_store_ctest.c \
	test/unit/test_lexer_arith_exp_ctest.c \
	test/unit/test_lexer_cmd_subst_ctest.c \
	test/unit/test_lexer_heredoc_ctest.c \
	test/unit/test_lexer_param_exp_ctest.c \
	test/unit/test_lexer_quotes_ctest.c \
	test/unit/test_parser_ctest.c \
	test/unit/test_parser_gnode_ctest.c \
	test/unit/test_pattern_removal_ctest.c \
	test/unit/test_positional_params_ctest.c \
	test/unit/test_string_list_ctest.c \
	test/unit/test_token_array_ctest.c \
	test/unit/test_token_ctest.c \
	test/unit/test_tokenizer_ctest.c \
	test/unit/test_variable_store_ctest.c

ALL_TEST_SOURCES := $(BASE_TESTS) $(STORE_TESTS) $(LOGIC_TESTS)

# --------------------------------------------------------------------------
# Object files
# --------------------------------------------------------------------------

BASE_OBJS := $(addprefix $(OBJ_DIR)/,$(MIGABASE_SOURCES:.c=.o))
STORE_OBJS := $(addprefix $(OBJ_DIR)/,$(MIGASTORE_SOURCES:.c=.o))
LOGIC_OBJS := $(addprefix $(OBJ_DIR)/,$(MIGALOGIC_SOURCES:.c=.o))
MAIN_OBJS := $(addprefix $(OBJ_DIR)/,$(MAIN_SOURCE:.c=.o))
CTEST_OBJ := $(OBJ_DIR)/test/ctest/ctest.o

# --------------------------------------------------------------------------
# Library targets
# --------------------------------------------------------------------------

BASE_LIB := $(LIB_DIR)/libmigabase.$(LIB_EXT)
STORE_LIB := $(LIB_DIR)/libmigastore.$(LIB_EXT)
LOGIC_LIB := $(LIB_DIR)/libmigalogic.$(LIB_EXT)

ifeq ($(LIB_TYPE),shared)
$(BASE_LIB): $(BASE_OBJS)
	$(MKDIR) $(@D)
	$(CC) $(LIB_FLAGS) -o $@ $^ $(LDFLAGS)

$(STORE_LIB): $(STORE_OBJS) $(BASE_LIB)
	$(MKDIR) $(@D)
	$(CC) $(LIB_FLAGS) -o $@ $(STORE_OBJS) \
	  -L$(LIB_DIR) -lmigabase $(LDFLAGS)

$(LOGIC_LIB): $(LOGIC_OBJS) $(STORE_LIB) $(BASE_LIB)
	$(MKDIR) $(@D)
	$(CC) $(LIB_FLAGS) -o $@ $(LOGIC_OBJS) \
	  -L$(LIB_DIR) -lmigastore -lmigabase $(LDFLAGS)
else
$(BASE_LIB): $(BASE_OBJS)
	$(MKDIR) $(@D)
	$(AR) rcs $@ $^

$(STORE_LIB): $(STORE_OBJS) $(BASE_LIB)
	$(MKDIR) $(@D)
	$(AR) rcs $@ $(STORE_OBJS)

$(LOGIC_LIB): $(LOGIC_OBJS) $(STORE_LIB) $(BASE_LIB)
	$(MKDIR) $(@D)
	$(AR) rcs $@ $(LOGIC_OBJS)
endif

# --------------------------------------------------------------------------
# Executable
# --------------------------------------------------------------------------

$(BIN_DIR)/migash: $(MAIN_OBJS) $(LOGIC_LIB) $(STORE_LIB) $(BASE_LIB)
	$(MKDIR) $(@D)
	$(CC) -o $@ $(MAIN_OBJS) \
	  -L$(LIB_DIR) -Wl,--start-group -lmigalogic -lmigastore -lmigabase -Wl,--end-group -lm $(LDFLAGS)

.PHONY: migash
migash: $(BIN_DIR)/migash

# --------------------------------------------------------------------------
# Test executables
# --------------------------------------------------------------------------

# Base tests: only depend on migabase
define BUILD_BASE_TEST
$(TEST_DIR)/$(notdir $(basename $1)): $1 $(CTEST_OBJ) $(LOGIC_LIB) $(STORE_LIB) $(BASE_LIB)
	@test -n "$(@D)" && $(MKDIR) $(@D) || true
	$(CC) $(CFLAGS) $(PIC_FLAGS) -DIN_CTEST -I test/ctest -o $$@ $$< $(CTEST_OBJ) \
	  -L$(LIB_DIR) -Wl,--start-group -lmigalogic -lmigastore -lmigabase -Wl,--end-group -lm $(LDFLAGS)
endef

# Store tests: depend on migastore and migabase
define BUILD_STORE_TEST
$(TEST_DIR)/$(notdir $(basename $1)): $1 $(CTEST_OBJ) $(LOGIC_LIB) $(STORE_LIB) $(BASE_LIB)
	@test -n "$(@D)" && $(MKDIR) $(@D) || true
	$(CC) $(CFLAGS) $(PIC_FLAGS) -DIN_CTEST -I test/ctest -o $$@ $$< $(CTEST_OBJ) \
	  -L$(LIB_DIR) -Wl,--start-group -lmigalogic -lmigastore -lmigabase -Wl,--end-group -lm $(LDFLAGS)
endef

# Logic tests: depend on all libraries
define BUILD_LOGIC_TEST
$(TEST_DIR)/$(notdir $(basename $1)): $1 $(CTEST_OBJ) $(LOGIC_LIB) $(STORE_LIB) $(BASE_LIB)
	@test -n "$(@D)" && $(MKDIR) $(@D) || true
	$(CC) $(CFLAGS) $(PIC_FLAGS) -DIN_CTEST -I test/ctest -o $$@ $$< $(CTEST_OBJ) \
	  -L$(LIB_DIR) -Wl,--start-group -lmigalogic -lmigastore -lmigabase -Wl,--end-group -lm $(LDFLAGS)
endef

$(foreach test,$(BASE_TESTS),$(eval $(call BUILD_BASE_TEST,$(test))))
$(foreach test,$(STORE_TESTS),$(eval $(call BUILD_STORE_TEST,$(test))))
$(foreach test,$(LOGIC_TESTS),$(eval $(call BUILD_LOGIC_TEST,$(test))))

TEST_EXES := $(addprefix $(TEST_DIR)/,$(notdir $(basename $(ALL_TEST_SOURCES))))

# --------------------------------------------------------------------------
# Compilation rules
# --------------------------------------------------------------------------

# Header dependencies recorded by -MMD, so that a changed struct or prototype
# rebuilds every object that includes it (a stale object links but misbehaves).
-include $(shell find $(OBJ_DIR) -name '*.d' 2>/dev/null)

$(OBJ_DIR)/src/%.o: %.c $(CONFIG_HEADER)
	$(MKDIR) $(@D)
	$(CC) $(CFLAGS) $(PIC_FLAGS) -MMD -MP -c -o $@ $<

$(OBJ_DIR)/test/ctest/%.o: %.c $(CONFIG_HEADER)
	$(MKDIR) $(@D)
	$(CC) $(CFLAGS) $(PIC_FLAGS) -MMD -MP -c -o $@ $<

$(OBJ_DIR)/%.o: %.c $(CONFIG_HEADER)
	$(MKDIR) $(@D)
	$(CC) $(CFLAGS) $(PIC_FLAGS) -MMD -MP -c -o $@ $<

# --------------------------------------------------------------------------
# Phony targets
# --------------------------------------------------------------------------

.PHONY: clean
clean:
	$(RMDIR) $(BUILD_DIR)

.PHONY: check
check: $(TEST_EXES)
	@echo "Running tests..."
	@failed=0; \
	for test in $(TEST_EXES); do \
	  echo "=== Running $$test ==="; \
	  if ! $$test; then \
	    echo "$$test FAILED"; \
	    failed=$$((failed+1)); \
	  else \
	    echo "$$test PASSED"; \
	  fi; \
	done; \
	if [ $$failed -eq 0 ]; then \
	  echo "All tests PASSED"; \
	  exit 0; \
	else \
	  echo "$$failed test(s) FAILED"; \
	  exit 1; \
	fi

.PHONY: coverage
coverage: ENABLE_COVERAGE=1
coverage: BUILD_TYPE=Debug
coverage: all check
	@lcov --capture --directory $(BUILD_DIR) --output-file coverage.raw.info
	@lcov --remove coverage.raw.info '/usr/*' '*/test/*' '*/src/main.c' '*/src/getopt.c' \
	  --output-file coverage.info
	@lcov --extract coverage.info '*/src/*.c' --output-file coverage.filtered.info
	@genhtml coverage.filtered.info --output-directory coverage_report \
	  --title "migash Coverage" --branch-coverage --legend
	@echo "Coverage report generated in coverage_report/"

.PHONY: wtf
wtf:
	@echo ""
	@echo "   You've got this! Everything is going to be fine.  "
	@echo ""
	@echo "  Keep going - the code will bend to your will eventually"
	@echo "  Take a deep breath, grab a coffee, and come back stronger."
	@echo ""

# --------------------------------------------------------------------------
# Default usage hint
# --------------------------------------------------------------------------

help:
	@echo "Usage:"
	@echo "  make                    # Build migash (default: Release, POSIX)"
	@echo "  make BUILD_TYPE=Debug   # Debug build with shared libs"
	@echo "  make API_TYPE=ISO_C     # Strict ISO C mode"
	@echo "  make ENABLE_SANITIZERS=1# Build with ASan/UBSan"
	@echo "  make coverage           # Generate coverage report"
	@echo "  make check              # Build and run all tests"
	@echo "  make clean              # Remove build directory"
	@echo "  make wtf                # Motivational support :-)"
