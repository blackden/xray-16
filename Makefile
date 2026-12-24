# OpenXRay macOS developer automation
# Thin wrapper over CMakePresets.json, xr-dev, scripts/mac/*, and scripts/soak/*.

SHELL := /bin/bash

HOST_ARCH      ?= $(shell if [ "$$(uname -s)" = "Darwin" ] && [ "$$(sysctl -n hw.optional.arm64 2>/dev/null || echo 0)" = "1" ]; then echo arm64; else uname -m; fi)
PARALLEL       ?= 4
GAME_DIR       ?= $(HOME)/Games/STALKER-CoP
GAMEDATA_SRC   ?= $(GAME_DIR)
FSGAME_LTX     ?= $(GAME_DIR)/fsgame.ltx
EXTRA_ARGS     ?= -nointro
STEAM_LOGIN    ?=
APPID          ?= 41700
LANGUAGE       ?=

BUILD_TYPE     ?= Release
DEBUG_PRESET   ?= macos-arm64-debug
RELEASE_PRESET ?= macos-arm64-release
TRACY_PRESET   ?= macos-arm64-tracy
PRESET         ?= $(if $(filter Debug,$(BUILD_TYPE)),$(DEBUG_PRESET),$(if $(filter Tracy,$(BUILD_TYPE)),$(TRACY_PRESET),$(RELEASE_PRESET)))

BIN_SUBDIR     ?= $(if $(filter Debug Tracy,$(BUILD_TYPE)),Debug,$(if $(filter %-debug %-tracy,$(PRESET)),Debug,$(BUILD_TYPE)))
BIN_DIR        ?= bin/$(HOST_ARCH)/$(BIN_SUBDIR)
DEBUG_BIN      := bin/$(HOST_ARCH)/Debug/xr_3da
RELEASE_BIN    := $(BIN_DIR)/xr_3da
DIST_APP       := dist/OpenXRay.app

.DEFAULT_GOAL := help
.PHONY: help setup build build-release profile bundle package all-in-one \
        link-gamedata run test install-game sample-hang soak check clean

help: ## Show targets and current settings
	@echo "OpenXRay macOS automation"
	@echo
	@echo "Targets:"
	@awk 'BEGIN {FS = ":.*## "} /^[a-zA-Z][a-zA-Z0-9_-]*:.*## / {printf "  %-14s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@echo
	@echo "Variables (override with VAR=value):"
	@echo "  HOST_ARCH    = $(HOST_ARCH)"
	@echo "  PARALLEL     = $(PARALLEL)"
	@echo "  BUILD_TYPE   = $(BUILD_TYPE)"
	@echo "  PRESET       = $(PRESET)"
	@echo "  GAME_DIR     = $(GAME_DIR)"
	@echo "  GAMEDATA_SRC = $(GAMEDATA_SRC)"
	@echo "  FSGAME_LTX   = $(FSGAME_LTX)"
	@echo "  EXTRA_ARGS   = $(EXTRA_ARGS)"
	@echo "  APPID        = $(APPID)  (41700 = Call of Pripyat, 20510 = Clear Sky)"
	@echo "  LANGUAGE     = $(LANGUAGE)"

setup: ## Install Homebrew deps, init submodules, and verify macOS toolchain
	@echo "==> Host architecture: $(HOST_ARCH)"
	@if [ "$(HOST_ARCH)" != "arm64" ] && [ "$(HOST_ARCH)" != "x86_64" ]; then \
		echo "ERROR: unsupported host arch '$(HOST_ARCH)'" >&2; exit 1; \
	fi
	@command -v brew >/dev/null || { echo "ERROR: Homebrew not installed" >&2; exit 1; }
	brew bundle install --file=Brewfile
	git submodule update --init --recursive
	@for tool in clang cmake ninja; do \
		p=$$(command -v $$tool || true); \
		if [ -z "$$p" ]; then echo "ERROR: $$tool not found in PATH" >&2; exit 1; fi; \
		echo "  $$tool -> $$p"; \
	done

build: ## Build Debug preset and verify Mach-O architecture
	@if [ ! -f "build/$(DEBUG_PRESET)/CMakeCache.txt" ]; then \
		cmake --preset $(DEBUG_PRESET); \
	fi
	cmake --build --preset $(DEBUG_PRESET) --parallel $(PARALLEL)
	@if [ ! -f "$(DEBUG_BIN)" ]; then echo "ERROR: $(DEBUG_BIN) not found" >&2; exit 1; fi
	@file "$(DEBUG_BIN)" | grep -q "Mach-O 64-bit executable $(HOST_ARCH)" || { \
		echo "ERROR: $(DEBUG_BIN) is not Mach-O 64-bit $(HOST_ARCH)" >&2; exit 1; \
	}

build-release: ## Build Release preset (-O3) or selected BUILD_TYPE/PRESET
	@if [ ! -f "build/$(PRESET)/CMakeCache.txt" ]; then \
		cmake --preset $(PRESET); \
	fi
	cmake --build --preset $(PRESET) --parallel $(PARALLEL)
	@if [ ! -f "$(RELEASE_BIN)" ]; then echo "ERROR: $(RELEASE_BIN) not found" >&2; exit 1; fi
	@file "$(RELEASE_BIN)" | grep -q "Mach-O 64-bit executable $(HOST_ARCH)" || { \
		echo "ERROR: $(RELEASE_BIN) is not Mach-O 64-bit $(HOST_ARCH)" >&2; exit 1; \
	}

profile: ## Build Tracy preset with profiler enabled
	@command -v tracy >/dev/null || command -v Tracy >/dev/null || { \
		echo "NOTE: 'tracy' GUI not found on PATH (brew install tracy); engine still broadcasts on TCP 8086."; \
	}
	@if [ ! -f "build/$(TRACY_PRESET)/CMakeCache.txt" ]; then \
		cmake --preset $(TRACY_PRESET); \
	fi
	cmake --build --preset $(TRACY_PRESET) --parallel $(PARALLEL)

bundle: ## Assemble dist/OpenXRay.app from an existing built binary
	@if [ ! -f "$(RELEASE_BIN)" ]; then \
		echo "ERROR: $(RELEASE_BIN) not found. Run 'make build-release BUILD_TYPE=$(BUILD_TYPE)' first." >&2; exit 1; \
	fi
	@BUILD_TYPE=$(BIN_SUBDIR) \
		HOST_ARCH=$(HOST_ARCH) \
		$(if $(filter-out file default,$(origin GAME_DIR) $(origin FSGAME_LTX)),DEFAULT_FSGAME_LTX="$(FSGAME_LTX)",) \
		APP_VERSION="$$(git describe --always --dirty 2>/dev/null || echo dev)" \
		./scripts/mac/package_app.sh

package: build-release bundle ## Build Release (or BUILD_TYPE) and assemble dist/OpenXRay.app

all-in-one: build-release ## Build Release and package dist/OpenXRay-AllInOne.dmg
	@if [ ! -f "$(GAMEDATA_SRC)/fsgame.ltx" ]; then \
		echo "ERROR: $(GAMEDATA_SRC)/fsgame.ltx not found. Set GAMEDATA_SRC=... or run 'make install-game'." >&2; \
		exit 1; \
	fi
	@GAMEDATA_SRC="$(GAMEDATA_SRC)" \
		HOST_ARCH=$(HOST_ARCH) \
		BUILD_TYPE=$(BIN_SUBDIR) \
		APP_VERSION="$$(git describe --always --dirty 2>/dev/null || echo dev)" \
		./scripts/mac/package_all_in_one.sh

link-gamedata: ## Symlink res/gamedata into GAME_DIR/gamedata
	@target="$(GAME_DIR)/gamedata"; \
	source="$(CURDIR)/res/gamedata"; \
	if [ ! -d "$$source" ]; then echo "ERROR: $$source does not exist" >&2; exit 1; fi; \
	if [ ! -d "$(GAME_DIR)" ]; then echo "ERROR: GAME_DIR=$(GAME_DIR) does not exist" >&2; exit 1; fi; \
	if [ -L "$$target" ]; then \
		rm "$$target"; \
	elif [ -e "$$target" ]; then \
		echo "ERROR: $$target exists and is not a symlink — refusing to overwrite" >&2; exit 1; \
	fi; \
	ln -s "$$source" "$$target"; \
	echo "==> Linked $$target -> $$source"

run: build ## Launch Debug xr_3da with OPENXRAY_FSGAME_LTX=FSGAME_LTX
	@if [ ! -f "$(FSGAME_LTX)" ]; then \
		echo "ERROR: FSGAME_LTX=$(FSGAME_LTX) does not exist" >&2; exit 1; \
	fi
	@OPENXRAY_FSGAME_LTX="$(FSGAME_LTX)" "./$(DEBUG_BIN)" $(EXTRA_ARGS)

test: build ## Run CTest suite for Debug preset
	ctest --test-dir "build/$(DEBUG_PRESET)" --output-on-failure --no-tests=error

install-game: ## Install CoP/CS via steamcmd into GAME_DIR (requires STEAM_LOGIN)
	@if [ -z "$(STEAM_LOGIN)" ]; then \
		echo "ERROR: STEAM_LOGIN is required (e.g. make install-game STEAM_LOGIN=yourname)" >&2; \
		exit 1; \
	fi
	STEAM_LOGIN="$(STEAM_LOGIN)" INSTALL_DIR="$(GAME_DIR)" APPID="$(APPID)" LANGUAGE="$(LANGUAGE)" \
		./scripts/mac/install-cop-steamcmd.sh

sample-hang: ## Sample a hung xr_3da process to ~/Downloads/sample-TIMESTAMP.txt
	@./scripts/mac/sample-hang.sh

soak: ## Run 30-cycle quicksave/quickload soak test against running OpenXRay
	@./scripts/soak/save_load.sh

check: ## Run xr-dev check (4-metric ratchet, clang-format, doc budget)
	@if command -v xr-dev >/dev/null 2>&1; then \
		xr-dev check; \
	elif [ -x "./tools-rs/target/release/xr-dev" ]; then \
		./tools-rs/target/release/xr-dev check; \
	else \
		cargo run --manifest-path tools-rs/Cargo.toml -- check; \
	fi

clean: ## Remove build, bin, and dist directories
	rm -rf build bin dist
