CXX ?= c++
CXXFLAGS := -std=c++23 -Isrc -Wall -Wextra -Wpedantic -Wconversion -Wno-sign-conversion -O2
DEPFLAGS := -MMD -MP
SANFLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -g -O1

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj
SAN_DIR := $(BUILD_DIR)/san

CORE_SRCS := \
	src/util/utf8.cpp \
	src/util/base64.cpp \
	src/util/clipboard.cpp \
	src/config/config.cpp \
	src/model/gap_buffer.cpp \
	src/model/document.cpp \
	src/model/undo.cpp \
	src/model/safety.cpp \
	src/terminal/ansi_decoder.cpp \
	src/terminal/ansi_encoder.cpp \
	src/terminal/raw_terminal.cpp \
	src/view/cell_grid.cpp \
	src/view/nesting.cpp \
	src/view/view.cpp \
	src/controller/search.cpp \
	src/controller/prompt.cpp \
	src/controller/keymap.cpp \
	src/controller/editor_motion.cpp \
	src/controller/editor_edit.cpp \
	src/controller/editor_text.cpp \
	src/controller/editor_io.cpp \
	src/controller/editor.cpp

MAIN_SRC := src/main.cpp

TEST_SRCS := \
	tests/test_framework.cpp \
	tests/test_main.cpp \
	tests/test_model.cpp \
	tests/test_ansi.cpp \
	tests/test_config.cpp \
	tests/test_safety.cpp \
	tests/test_mvc.cpp

FUZZ_SRCS := \
	tests/fuzz/fuzz_harness.cpp \
	tests/fuzz/fuzz_main.cpp \
	tests/fuzz/fuzz_model.cpp \
	tests/fuzz/fuzz_ansi.cpp \
	tests/fuzz/fuzz_nesting.cpp \
	tests/fuzz/fuzz_parsers.cpp \
	tests/fuzz/fuzz_editor.cpp

CORE_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(CORE_SRCS))
MAIN_OBJ  := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(MAIN_SRC))
TEST_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(TEST_SRCS))
FUZZ_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(FUZZ_SRCS))

SAN_CORE_OBJS := $(patsubst %.cpp,$(SAN_DIR)/%.o,$(CORE_SRCS))
SAN_TEST_OBJS := $(patsubst %.cpp,$(SAN_DIR)/%.o,$(TEST_SRCS))
SAN_FUZZ_OBJS := $(patsubst %.cpp,$(SAN_DIR)/%.o,$(FUZZ_SRCS))

ALL_DEPS := $(CORE_OBJS:.o=.d) $(MAIN_OBJ:.o=.d) $(TEST_OBJS:.o=.d) $(FUZZ_OBJS:.o=.d) \
            $(SAN_CORE_OBJS:.o=.d) $(SAN_TEST_OBJS:.o=.d) $(SAN_FUZZ_OBJS:.o=.d)

TARGET := mod
TEST_TARGET := mod_test
SAN_TARGET := $(BUILD_DIR)/mod_test_san
FUZZ_TARGET := $(BUILD_DIR)/mod_fuzz
FUZZ_SAN_TARGET := $(BUILD_DIR)/mod_fuzz_san
FUZZ_ARGS ?=
PREFIX ?= /usr/local
MANDIR ?= $(PREFIX)/share/man/man1

.PHONY: all test sanitize fuzz fuzz-san clean install doc

all: $(TARGET)

$(TARGET): $(CORE_OBJS) $(MAIN_OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $^

$(TEST_TARGET): $(CORE_OBJS) $(TEST_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^

$(SAN_TARGET): $(SAN_CORE_OBJS) $(SAN_TEST_OBJS)
	$(CXX) $(CXXFLAGS) $(SANFLAGS) -o $@ $^

$(FUZZ_TARGET): $(CORE_OBJS) $(FUZZ_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^

$(FUZZ_SAN_TARGET): $(SAN_CORE_OBJS) $(SAN_FUZZ_OBJS)
	$(CXX) $(CXXFLAGS) $(SANFLAGS) -o $@ $^

$(OBJ_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

$(SAN_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(SANFLAGS) $(DEPFLAGS) -c $< -o $@

test: $(TEST_TARGET)
	./$(TEST_TARGET)

sanitize: $(SAN_TARGET)
	./$(SAN_TARGET)

fuzz: $(FUZZ_TARGET)
	./$(FUZZ_TARGET) $(FUZZ_ARGS)

fuzz-san: $(FUZZ_SAN_TARGET)
	./$(FUZZ_SAN_TARGET) $(FUZZ_ARGS)

install: $(TARGET)
	install -d $(PREFIX)/bin
	install -m 755 $(TARGET) $(PREFIX)/bin/$(TARGET)

doc: mod.1
	install -d $(MANDIR)
	install -m 644 mod.1 $(MANDIR)/mod.1

clean:
	rm -rf $(BUILD_DIR) $(TARGET) $(TEST_TARGET)

-include $(ALL_DEPS)
