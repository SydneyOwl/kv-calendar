ZIG ?= $(or $(shell command -v zig),$(wildcard $(HOME)/.local/share/zig/0.15.2/zig),zig)
ZIGFLAGS ?=
DIST_DIR ?= dist
DATA_DIR ?= $(HOME)/kv-app-preview
OTA ?= false
ifeq ($(OTA),true)
export OTA_PUBLIC_KEY
OTA_FLAGS = -Dota=true $${OTA_PUBLIC_KEY:+-Dota_public_key="$$OTA_PUBLIC_KEY"}
else
OTA_FLAGS = -Dota=false
endif

DESKTOP_DIR := $(DIST_DIR)/desktop
ARM_DIR := $(DIST_DIR)/arm

.DEFAULT_GOAL := desktop
.PHONY: desktop run arm

desktop:
	"$(ZIG)" build $(ZIGFLAGS) $(OTA_FLAGS) -Ddesktop=true --prefix "$(DESKTOP_DIR)"

run: desktop
	mkdir -p -- "$(DATA_DIR)"
	"$(DESKTOP_DIR)/bin/kv-app-desktop" "$(DATA_DIR)"

arm:
	"$(ZIG)" build $(ZIGFLAGS) $(OTA_FLAGS) -Ddesktop=false --prefix "$(ARM_DIR)"
