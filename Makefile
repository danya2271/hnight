VERSION := 0
SUBVERSION := 3
PATCHLEVEL := 0
APP_VERSION := $(VERSION).$(SUBVERSION).$(PATCHLEVEL)

CXX ?= g++
BUILD_DIR ?= build
FTXUI_DIR ?= .cache/ftxui
FTXUI_BUILD := $(BUILD_DIR)/ftxui
CPPFLAGS += -Iinclude -I$(FTXUI_DIR)/include -DHNIGHT_VERSION=\"$(APP_VERSION)\"
CXXFLAGS ?= -O2 -g0
CXXFLAGS += -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -MMD -MP -pthread
LDFLAGS += -static -pthread
FTXUI_LIBS := $(FTXUI_BUILD)/libftxui-component.a $(FTXUI_BUILD)/libftxui-dom.a $(FTXUI_BUILD)/libftxui-screen.a
CORE := $(BUILD_DIR)/core.o $(BUILD_DIR)/catalog.o $(BUILD_DIR)/catalog_extra.o $(BUILD_DIR)/catalog_more.o $(BUILD_DIR)/cleaner.o $(BUILD_DIR)/actions.o $(BUILD_DIR)/irqbalance.o $(BUILD_DIR)/tweaks.o $(BUILD_DIR)/profiles.o $(BUILD_DIR)/persistence.o $(BUILD_DIR)/batch.o
OBJECTS := $(CORE) $(BUILD_DIR)/main.o $(BUILD_DIR)/tui.o

.PHONY: all deps test check-static clean version install help release
all: $(BUILD_DIR)/hnight check-static

deps:
	@./scripts/fetch-ftxui.sh "$(FTXUI_DIR)"

$(FTXUI_BUILD)/.built: $(FTXUI_DIR)/CMakeLists.txt
	@mkdir -p "$(FTXUI_BUILD)"
	cmake -S "$(FTXUI_DIR)" -B "$(FTXUI_BUILD)" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DFTXUI_BUILD_DOCS=OFF -DFTXUI_BUILD_EXAMPLES=OFF -DFTXUI_BUILD_TESTS=OFF -DFTXUI_ENABLE_INSTALL=OFF -DFTXUI_ENABLE_CCACHE=OFF
	+cmake --build "$(FTXUI_BUILD)" --parallel $${HNIGHT_JOBS:-4}
	@touch "$@"

$(FTXUI_DIR)/CMakeLists.txt:
	@./scripts/fetch-ftxui.sh "$(FTXUI_DIR)"

$(BUILD_DIR)/%.o: src/%.cpp Makefile | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c "$<" -o "$@"

$(BUILD_DIR)/tui.o: $(FTXUI_DIR)/CMakeLists.txt

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/hnight: $(OBJECTS) $(FTXUI_BUILD)/.built
	$(CXX) $(OBJECTS) $(LDFLAGS) $(FTXUI_LIBS) -o "$@"

$(BUILD_DIR)/core-tests: tests/core_tests.cpp $(CORE)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) "$<" $(CORE) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/tui-driver: tests/tui_driver.cpp $(CORE) $(BUILD_DIR)/tui.o $(FTXUI_BUILD)/.built
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) "$<" $(CORE) $(BUILD_DIR)/tui.o $(LDFLAGS) $(FTXUI_LIBS) -o "$@"

check-static: $(BUILD_DIR)/hnight
	@./scripts/check-static.sh "$(BUILD_DIR)/hnight"

test: $(BUILD_DIR)/core-tests $(BUILD_DIR)/tui-driver $(BUILD_DIR)/hnight check-static
	"$(BUILD_DIR)/core-tests"
	python3 tests/cli_tests.py "$(BUILD_DIR)/hnight"
	python3 tests/tui_smoke.py "$(BUILD_DIR)/tui-driver"
	bash -n build.sh install.sh scripts/*.sh
	@if command -v shellcheck >/dev/null; then shellcheck build.sh install.sh scripts/*.sh; fi

version:
	@echo "$(APP_VERSION)"

install:
	./install.sh

release:
	./scripts/release.sh

clean:
	rm -rf -- "$(BUILD_DIR)"

help:
	@echo 'make / ./build.sh     Build fully static binary in build/hnight'
	@echo 'make test            Test cleanup, configuration, rollback and CLI'
	@echo './install.sh         Build and install into /usr/bin/hnight'
	@echo 'make version         Print VERSION.SUBVERSION.PATCHLEVEL'

-include $(OBJECTS:.o=.d)
