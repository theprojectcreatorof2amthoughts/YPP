CC ?= cc
CXX ?= c++
AR ?= ar
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS ?= -Iinclude -Isrc
PREFIX ?= /usr
BINDIR ?= $(PREFIX)/bin
LIBDIR ?= $(PREFIX)/ylib/runtime
INCLUDEDIR ?= $(PREFIX)/include
LDFLAGS ?=
ifeq ($(OS),Windows_NT)
DL_LIBS ?=
else
DL_LIBS ?= -ldl
endif
.PHONY: test-bare-function-call
 test-bare-function-call: all
	@sh tests/test_bare_function_call.sh

.PHONY: all clean libraries help test-runtime-install test-diagnostics test-ypp-identity test-funemp test-braces test-entry-validation test-undefined-names test-extlib test-target-triple test-math-entry test-defer test-numeric-types test-unused-variable-warnings FORCE install install-runtime
.DEFAULT_GOAL := all
HLYPP_FILES := $(shell find std -type f -name '*.hlypp' -not -path '*/.git/*' -not -path '*/build/*' 2>/dev/null | LC_ALL=C sort)
BUILD_DIR := build
EMBEDDER := $(BUILD_DIR)/embed_hlypp
EMBEDDED_SOURCE := $(BUILD_DIR)/embedded_libraries.c
C_OBJECTS := $(BUILD_DIR)/runtime.o $(BUILD_DIR)/memory.o $(BUILD_DIR)/file_io.o $(BUILD_DIR)/embedded_libraries.o
CPP_OBJECTS := $(BUILD_DIR)/main.o $(BUILD_DIR)/lexer.o $(BUILD_DIR)/parser.o
RUNTIME_INSTALL_DIR ?= $(LIBDIR)
all: ylang++ gy++
help:
	@echo "YLANG++ build targets:"
	@echo "  make              Build YLANG++ and the gy++ native compiler"
	@echo "  make gy++         Build the integrated Y++ LLVM native compiler"
	@echo "  make libraries    Generate the embedded .hlypp library table"
	@echo "  make clean        Remove generated files and executable"
$(BUILD_DIR):
	mkdir -p $@
$(EMBEDDER): tools/embed_hlypp.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $<
FORCE:
$(EMBEDDED_SOURCE): FORCE $(EMBEDDER) $(HLYPP_FILES) src/embedded_libraries.h
	$(EMBEDDER) $@.tmp $(HLYPP_FILES)
	@if test -f $@ && cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi
libraries: $(EMBEDDED_SOURCE)
$(BUILD_DIR)/runtime.o: src/runtime.c src/runtime.h include/ypp/bridge.h src/memory.h src/file_io.h src/embedded_libraries.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -Iinclude -Isrc -c $< -o $@
$(BUILD_DIR)/memory.o: src/memory.c src/memory.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -Isrc -c $< -o $@
$(BUILD_DIR)/file_io.o: src/file_io.c src/file_io.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -Isrc -c $< -o $@
$(BUILD_DIR)/embedded_libraries.o: $(EMBEDDED_SOURCE) src/embedded_libraries.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -Isrc -c $(EMBEDDED_SOURCE) -o $@
$(BUILD_DIR)/main.o: src/main.cpp src/runtime.h include/ypp/bridge.h include/y_module.h src/embedded_libraries.h | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c $< -o $@
$(BUILD_DIR)/lexer.o: src/lexer.cpp include/ypp/lexer.hpp include/ypp/token.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c $< -o $@
$(BUILD_DIR)/parser.o: src/parser.cpp include/ypp/parser.hpp include/ypp/ast.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c $< -o $@
ylang++: $(C_OBJECTS) $(CPP_OBJECTS)
	$(CXX) -o $@ $(C_OBJECTS) $(CPP_OBJECTS) -lm $(DL_LIBS) $(LDFLAGS)
clean:
	rm -rf $(BUILD_DIR) ylang++ gy++ ypp

# Integrated Y++ native compiler: LLVM fast path plus runtime compatibility lowering.
$(BUILD_DIR)/libypp_runtime.a: $(C_OBJECTS)
	$(AR) rcs $@ $(C_OBJECTS)

$(BUILD_DIR)/gypp.o: tools/gypp.cpp include/ypp/lexer.hpp include/ypp/token.hpp src/runtime.h | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -DGYPP_RUNTIME_LIBRARY_PATH=\"$(abspath $(BUILD_DIR)/libypp_runtime.a)\" -c $< -o $@

gy++: $(BUILD_DIR)/gypp.o $(BUILD_DIR)/lexer.o $(C_OBJECTS) $(BUILD_DIR)/libypp_runtime.a
	$(CXX) -o '$@' $(BUILD_DIR)/gypp.o $(BUILD_DIR)/lexer.o $(C_OBJECTS) -lm $(DL_LIBS) $(LDFLAGS)

.PHONY: install install-runtime
install: all
	install -d $(DESTDIR)$(BINDIR) $(DESTDIR)$(LIBDIR) $(DESTDIR)$(INCLUDEDIR)/ypp
	install -m 755 ylang++ gy++ $(DESTDIR)$(BINDIR)/
	install -m 644 $(BUILD_DIR)/libypp_runtime.a $(DESTDIR)$(LIBDIR)/libypp_runtime.a
	install -m 644 include/ypp/bridge.h $(DESTDIR)$(INCLUDEDIR)/ypp/bridge.h
	install -m 644 include/y_module.h $(DESTDIR)$(INCLUDEDIR)/y_module.h

install-runtime: $(BUILD_DIR)/libypp_runtime.a
	install -d $(DESTDIR)$(RUNTIME_INSTALL_DIR)
	install -m 644 $(BUILD_DIR)/libypp_runtime.a $(DESTDIR)$(RUNTIME_INSTALL_DIR)/libypp_runtime.a

test-runtime-install: all
	@sh tests/test_runtime_install.sh

test-native: gy++ ylang++
	@mkdir -p $(BUILD_DIR)
	@./gy++ tests/native/hello.ysrpp -o $(BUILD_DIR)/native-hello
	@$(BUILD_DIR)/native-hello | grep -q 'native-ypp-ok'
	@$(BUILD_DIR)/native-hello | grep -q '^42$$'
	@./gy++ tests/native/helper.ysrpp -c -o $(BUILD_DIR)/helper.ysro
	@./gy++ tests/native/main.ysrpp -c -o $(BUILD_DIR)/main.ysro
	@./gy++ $(BUILD_DIR)/helper.ysro $(BUILD_DIR)/main.ysro -o $(BUILD_DIR)/native-multi
	@$(BUILD_DIR)/native-multi | grep -q '^42$'
	@sh tests/test_native_runtime_fallback.sh
	@sh tests/test_native_multifile_runtime.sh

test-diagnostics: gy++
	@sh tests/test_multi_error.sh
	@sh tests/test_native_diagnostics.sh

test-ypp-identity: ylang++
	@sh tests/test_ypp_identity.sh

test-funemp: ylang++ gy++
	@sh tests/test_funemp.sh

test-braces: ylang++ gy++
	@sh tests/test_braces.sh

test-classes: ylang++
	@sh tests/test_classes.sh

test-modern-headers: all
	@sh tests/test_modern_headers.sh

test-entry-validation: all
	@sh tests/test_entry_validation.sh

test-undefined-names: all
	@sh tests/test_undefined_names.sh

test-extlib: all
	@sh tests/test_timeo.sh

test-target-triple: gy++
	@sh tests/test_target_triple.sh

test-defer: all
	@sh tests/test_defer.sh

.PHONY: test-native test-diagnostics test-ypp-identity test-classes test-modern-headers test-funemp test-braces test-entry-validation test-undefined-names test-extlib test-target-triple test-unused-variable-warnings

.PHONY: test-math-entry
test-math-entry: all
	@sh tests/test_math_entry.sh

.PHONY: test-numeric-types
test-numeric-types: all
	@sh tests/test_numeric_types.sh

.PHONY: test-unused-variable-warnings
test-unused-variable-warnings: gy++
	@sh tests/test_unused_variable_warnings.sh
