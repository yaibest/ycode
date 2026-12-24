# ycode — convenience wrapper around CMake and the scripts in tools/ and tests/.
# `make help` lists the targets. Everything real lives in CMakeLists.txt and the scripts.

JOBS        ?= 8
BUILD       ?= build
RELEASE_DIR := build-release
CMAKE       ?= cmake
ASAN        ?= ON
FUZZ_SECS   ?= 60
# make dev DATA=/tmp/ycode-dev   runs with a separate data dir (default: the real one)
DATA        ?=
ARGS        ?=
# make demo: the demo environment (tools/site/demo-env.sh: its own HOME and data dir, mock agents) and its language
DEMO        ?= tmp/demo-env/try
DEMO_LANG   ?= zh
# make dmg-signed: the identity to sign with (default: this Mac's first "Developer ID Application" certificate);
# NOTARY=<notarytool keychain profile> also notarizes and staples (not needed for a DMG built and opened here)
SIGN_ID     ?= $(shell security find-identity -v -p codesigning 2>/dev/null | awk '/"Developer ID Application:/ { print $$2; exit }')
NOTARY      ?=

APP := $(RELEASE_DIR)/dist/YCode.app

.DEFAULT_GOAL := build
.PHONY: help configure build dev run demo demo-reset unit test check hooks fuzz fuzz-replay cross \
        release package dmg dmg-signed linux windows win open-release dist clean clean-release distclean

help: ## List the targets
	@grep -E '^[a-zA-Z_-]+:.*## ' $(MAKEFILE_LIST) | awk -F':.*## ' '{printf "  \033[36m%-14s\033[0m %s\n", $$1, $$2}'
	@echo ""
	@echo "  Variables: JOBS=$(JOBS) BUILD=$(BUILD) ASAN=$(ASAN) FUZZ_SECS=$(FUZZ_SECS) DATA=<dir> ARGS=<args>"

# ---- development (Debug, ASan/UBSan) ----

$(BUILD)/CMakeCache.txt:
	$(CMAKE) -S . -B $(BUILD) -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=$(ASAN)

configure: ## Configure the Debug build (re-run cmake)
	$(CMAKE) -S . -B $(BUILD) -DCMAKE_BUILD_TYPE=Debug -DYCODE_ASAN=$(ASAN)

build: $(BUILD)/CMakeCache.txt ## Build Debug + ASan (ycode, ycode_unit)
	$(CMAKE) --build $(BUILD) -j$(JOBS)

dev: build ## Build Debug and run it (DATA=<dir> for a separate data dir)
	$(if $(DATA),YCODE_DATA_DIR="$(DATA)") ./$(BUILD)/ycode $(ARGS)

run: dev ## Alias for dev

demo: $(DEMO)/run ## Build Release and run it in the demo environment: sample projects, mock agents, never ~/.ycode
	$(CMAKE) -S . -B build-rel -DCMAKE_BUILD_TYPE=Release -DYCODE_ASAN=OFF
	$(CMAKE) --build build-rel --target ycode -j$(JOBS)
	$(DEMO)/run $(CURDIR)/build-rel/ycode YCODE_NO_TRAY=1

$(DEMO)/run:
	mkdir -p $(dir $(DEMO))
	tools/site/demo-env.sh --lang $(DEMO_LANG) --root $(DEMO)

demo-reset: ## Make the demo environment anew (DEMO_LANG=zh|en); what was done in it is lost
	@! lsof -t $(DEMO)/home/.ycode/state.sqlite >/dev/null 2>&1 || { echo "the demo is running: close its window first" >&2; exit 1; }
	mkdir -p $(dir $(DEMO))
	tools/site/demo-env.sh --lang $(DEMO_LANG) --root $(DEMO)

# ---- tests ----

unit: build ## Run the unit tests only
	./$(BUILD)/ycode_unit

test: build ## Unit tests + every self-test scenario against the mock agent (tests/run.sh; JOBS groups at a time)
	tests/run.sh $(CURDIR)/$(BUILD)/ycode

check: $(BUILD)/CMakeCache.txt ## The quick check (about a minute): unit tests, layers, generated tables, fuzz seeds, cross compile
	BUILD=$(CURDIR)/$(BUILD) tools/check.sh

hooks: ## Run `make check` before each git push (tools/hooks/pre-push into .git/hooks)
	d=$$(git rev-parse --git-path hooks) && mkdir -p "$$d" && cp tools/hooks/pre-push "$$d/pre-push" && chmod +x "$$d/pre-push"   # (a worktree's are the main checkout's)

fuzz: ## Fuzz every target for FUZZ_SECS seconds (needs Homebrew LLVM)
	tools/fuzz.sh $(FUZZ_SECS)

fuzz-replay: ## Replay the fuzz seed corpus only
	tools/fuzz.sh replay

cross: ## Compile-check Windows and Linux sources with Zig
	tools/check-cross.sh

# ---- release ----

release: ## Build the Release YCode.app and sign it (tools/package-macos.sh)
	tools/package-macos.sh

package: release ## Alias for release

dmg: ## Release app and its disk image build-release/ycode-<version>-macos-<arch>.dmg
	tools/package-macos.sh --dmg

dmg-signed: ## Like dmg, signed with your Developer ID certificate (SIGN_ID=<name or SHA-1>, NOTARY=<profile> to notarize)
	@test -n "$(SIGN_ID)" || { echo "no Developer ID Application certificate in the keychain; pass SIGN_ID=..." >&2; exit 1; }
	YCODE_SIGN_ID="$(SIGN_ID)" $(if $(NOTARY),YCODE_NOTARY_PROFILE="$(NOTARY)") tools/package-macos.sh --dmg
	@codesign --verify --deep --strict "$(APP)" && codesign -dvv "$(APP)" 2>&1 | awk '/^Authority=Developer ID Application/ || /^TeamIdentifier=/'

linux: ## Linux .deb, .rpm, .tar.gz in build-linux-x64 (in Docker when not on Linux; ARCH=arm64 for ARM)
	tools/package-linux.sh $(if $(ARCH),--arch $(ARCH))

windows: ## Windows NSIS installer and .zip in build-release-win (MinGW-w64 + makensis, or MSVC on Windows)
	tools/package-windows.sh

win: windows ## Alias for windows

open-release: release ## Build the release app and open it
	open $(APP)

dist: release ## Release app zipped as build-release/ycode-<version>.zip
	@v=$$(sed -n 's/^project(ycode VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt); \
	rm -f $(RELEASE_DIR)/ycode-$$v.zip; \
	ditto -c -k --keepParent $(APP) $(RELEASE_DIR)/ycode-$$v.zip; \
	echo "$(RELEASE_DIR)/ycode-$$v.zip"

# ---- cleanup ----

clean: ## Clean the Debug build's outputs (keeps the CMake cache)
	-$(CMAKE) --build $(BUILD) --target clean

clean-release: ## Remove build-release
	rm -rf $(RELEASE_DIR)

distclean: ## Remove every build directory (build, build-release, build-release-win, build-fuzz)
	rm -rf $(BUILD) $(RELEASE_DIR) build-release-win build-fuzz
