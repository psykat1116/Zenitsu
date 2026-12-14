BUILD_DIR   := build
BUILD_TYPE  ?= Release
PORT        ?= 6379
NPROC       := $(shell nproc 2>/dev/null || echo 4)

.PHONY: all configure server client run-server cli test clean

all: configure
	cmake --build $(BUILD_DIR) -j$(NPROC)

configure:
	cmake -B $(BUILD_DIR) -S . -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) -DCMAKE_EXPORT_COMPILE_COMMANDS=ON

server: configure
	cmake --build $(BUILD_DIR) --target zenitsu -j$(NPROC)

client: configure
	cmake --build $(BUILD_DIR) --target zenitsu-cli -j$(NPROC)

# ── Convenience targets ──────────────────────────────────────────────────────
run-server: server
	$(BUILD_DIR)/zenitsu --port $(PORT)

cli: client
	$(BUILD_DIR)/zenitsu-cli -p $(PORT)

# Starts a throwaway server on a spare port, runs the suite, then stops it.
test: all
	START_SERVER=1 bash test.sh 127.0.0.1 6399

clean:
	rm -rf $(BUILD_DIR)
