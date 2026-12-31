# Master Makefile for ACU Full Test Project
# Docker-based builds: the default (and only) build path is Docker.

.DEFAULT_GOAL := help

.PHONY: all build clean test format cppcheck doc help
.PHONY: docker-build docker-configure docker-clean docker-shell docker-install docker-image docker-test
.PHONY: docker-image-server docker-build-server docker-test-server docker-clean-server docker-shell-server
.PHONY: deploy deploy-a deploy-b run-a run-b list setup-completion

# Build directories (separate to avoid CMake cache conflicts)
CROSS_BUILD_DIR  := build/cross

# Parallel jobs (override with make JOBS=N)
JOBS := $(shell nproc)
# QEMU ARM64 emulation can't sustain as many parallel GCC processes as the
# host; cap Docker cross-builds to avoid cc1plus segfaults under heavy load.
DOCKER_JOBS := $(shell echo $$(( $(shell nproc) < 4 ? $(shell nproc) : 4 )))
DOCKER_IMAGE := acadia

# Mount the *parent* Acadia/ directory so both Acadia-Client, Acadia-Server, and
# Acadia-HAL are visible inside the container (../Acadia-HAL/protos is needed
# for proto generation).
ACADIA_ROOT := $(shell dirname $(realpath $(CURDIR)))
DOCKER_SRC_DIR         := /workspace/Acadia-Server
DOCKER_CROSS_BUILD_DIR := $(DOCKER_SRC_DIR)/build/cross

# Server (x86 Ubuntu) Docker settings — must match the tag docker/Makefile's
# build-server target actually produces: $(IMAGE_NAME)-server, IMAGE_NAME=acadia.
DOCKER_SERVER_IMAGE     := acadia-server
DOCKER_SERVER_SRC_DIR   := /workspace/Acadia-Server
DOCKER_SERVER_BUILD_DIR := $(DOCKER_SERVER_SRC_DIR)/build/docker

# Host architecture as shown by file(1) (e.g. x86-64, aarch64)
HOST_ARCH := $(shell uname -m | sed 's/x86_64/x86-64/')

# IP addresses for bench target devices.
# Single source of truth: loop/tools/targets.yaml. Do not duplicate a second
# copy here; provide the address at call time (make deploy-a IP_A=... or
# ACADIA_TARGET_ADDRESS=...). Empty default so a stale/wrong target can never
# be silently deployed to.
IP_A ?= $(ACADIA_TARGET_ADDRESS)
IP_B ?=

# SSH credentials are NEVER committed. Injected from the environment / secret
# manager at run time. Key-based auth is preferred (ACADIA_TARGET_SSH_KEY); a
# password may be supplied via ACADIA_TARGET_PASS. Deploy targets fail if
# neither is configured.
USER := $(or $(ACADIA_TARGET_USER),$(ACADIA_SSH_USER))
PASS := $(ACADIA_TARGET_PASS)
SSHPASS := $(if $(PASS),sshpass -p $(PASS))
SSH := $(SSHPASS) ssh -o StrictHostKeyChecking=no
SCP := $(SSHPASS) scp -o StrictHostKeyChecking=no

# Default target
all: docker-build-server ## Default target: x86 production build (Docker)

_require_deploy_env = $(if $(strip $(1)),,$(error deploy requires an IP (set IP_A/IP_B or ACADIA_TARGET_ADDRESS)))
# Deploy to remote target: $(1)=IP address
define deploy_remote
	$(call _require_deploy_env,$(1))
	$(if $(and $(PASS),$(SSHPASS)),,$(if $(ACADIA_TARGET_SSH_KEY),,$(error deploy: no SSH credentials configured; set ACADIA_TARGET_SSH_KEY or ACADIA_TARGET_USER/ACADIA_TARGET_PASS)))
	@echo "Deploying to $(1)..."
	$(SSH) $(USER)@$(1) "rm -rf /tmp/acu-test && mkdir -p /tmp/acu-test"
	$(SCP) -r $(CROSS_BUILD_DIR)/lib $(USER)@$(1):/tmp/acu-test/
	$(SCP) -r $(CROSS_BUILD_DIR)/bin $(USER)@$(1):/tmp/acu-test/
endef

# Run apps on remote target: $(1)=IP address
define run_remote
	$(call _require_deploy_env,$(1))
	@APP="$(word 2, $(MAKECMDGOALS))"; \
	ARGS="$(wordlist 3, $(words $(MAKECMDGOALS)), $(MAKECMDGOALS))"; \
	if [ -z "$$APP" ]; then \
		echo "Running all test applications on $(1)..."; \
		for name in $$($(SSH) $(USER)@$(1) "ls /tmp/acu-test/bin/"); do \
			echo "--- Running $$name ---"; \
			$(SSH) $(USER)@$(1) "cd /tmp/acu-test && ./bin/$$name" || true; \
		done; \
	else \
		echo "Running $$APP on $(1) with args: $$ARGS"; \
		$(SSH) $(USER)@$(1) "cd /tmp/acu-test && ./bin/$$APP $$ARGS"; \
	fi
endef

# =============================================================================
# Build & test (Docker)
# =============================================================================

build: docker-build-server ## Build the Server (x86) in Docker
test: docker-test-server ## Run server unit tests in Docker (x86)

# =============================================================================
# Common for native and Cross
# =============================================================================

clean: ## Remove build directory
	@echo "Cleaning build directory..."
	rm -rf build

list: ## List available test applications
	@echo "Cross ($(CROSS_BUILD_DIR)):"
	@if [ -d $(CROSS_BUILD_DIR)/bin ]; then \
		ls -1 $(CROSS_BUILD_DIR)/bin/ | sed 's/^/    /'; \
	else \
		echo "    (none - run 'make docker-build' first)"; \
	fi

# =============================================================================
# Cross builds (Docker)
# =============================================================================

# -t: allocate a pseudo-TTY so Ctrl-C (SIGINT) is forwarded to the container
# --init: use tini as PID 1 to properly propagate signals to child processes (e.g. ninja)
# ccache volume: persist compilation cache across docker runs
# ACADIA_ROOT is mounted so ../Acadia-HAL/protos and ../Acadia-HAL/src resolve inside the container.
# Image is the unified Dockerfile built for linux/arm64 (works natively on a Pi
# or via QEMU on x86_64); ccache path matches the image's 'builder' user.
# Only ask for a TTY when there is one, so CI/basecamp runs work unattended.
DOCKER_TTY := $(shell [ -t 0 ] && echo -t)
DOCKER_RUN := docker run --rm $(DOCKER_TTY) --init --platform linux/arm64 -v $(ACADIA_ROOT):/workspace -v ccache-acadia-server:/home/builder/.ccache $(DOCKER_IMAGE):arm64 bash -c

# Run command for the server x86 container
DOCKER_SERVER_RUN := docker run --rm $(DOCKER_TTY) --init --platform linux/amd64 -v $(ACADIA_ROOT):/workspace -v ccache-acadia-server:/home/acadia/.ccache $(DOCKER_SERVER_IMAGE) bash -c

# Host prerequisites. Never uses sudo: Docker must already be installed and
# the current user must be in the docker group. Everything else (buildx,
# emulation, toolchains) is fetched through Docker into $$HOME.
.PHONY: setup docker-install
setup: docker-install ## Prepare host: Docker access, buildx, emulation (no sudo)
	@docker buildx version >/dev/null 2>&1 || { \
		echo "Installing docker buildx plugin into $$HOME/.docker/cli-plugins..."; \
		mkdir -p "$$HOME/.docker/cli-plugins" && \
		c=$$(docker create docker/buildx-bin /buildx) && \
		docker cp "$$c:/buildx" "$$HOME/.docker/cli-plugins/docker-buildx" && \
		docker rm "$$c" >/dev/null; }
	@[ -e /proc/sys/fs/binfmt_misc/qemu-aarch64 ] || docker run --privileged --rm tonistiigi/binfmt --install arm64
	@[ -d ../Acadia-HAL ] || { echo "Fetching soccentric-acadia/Acadia-HAL into ../Acadia-HAL..."; \
		if command -v git >/dev/null 2>&1; then git clone --depth 1 https://github.com/soccentric-acadia/Acadia-HAL.git ../Acadia-HAL; \
		else mkdir -p ../Acadia-HAL && { curl -fsSL https://github.com/soccentric-acadia/Acadia-HAL/archive/HEAD.tar.gz 2>/dev/null || \
		     wget -qO- https://github.com/soccentric-acadia/Acadia-HAL/archive/HEAD.tar.gz; } | tar xz --strip-components=1 -C ../Acadia-HAL; fi; }
	@echo "Host is ready."

docker-install: ## Verify Docker is installed and usable without sudo
	@command -v docker >/dev/null 2>&1 || { echo "ERROR: Docker is not installed. Ask an admin to install it and add $$(id -un) to the docker group."; exit 1; }
	@docker info >/dev/null 2>&1 || { echo "ERROR: cannot reach the Docker daemon as $$(id -un). Add this user to the docker group."; exit 1; }

docker-image: docker-install ## Build Docker image (ARM64) if not exists
	@if ! docker image inspect $(DOCKER_IMAGE):arm64 >/dev/null 2>&1; then \
		echo "Building Docker image $(DOCKER_IMAGE):arm64 (ARM64)..."; \
		$(MAKE) -C docker build-arm64; \
	else \
		echo "Docker image $(DOCKER_IMAGE):arm64 already exists."; \
	fi

docker-configure: docker-image ## Configure project with Docker/Ninja
	@echo "Configuring project with Docker/Ninja..."
	$(DOCKER_RUN) "mkdir -p $(DOCKER_CROSS_BUILD_DIR) && cd $(DOCKER_CROSS_BUILD_DIR) && cmake -GNinja -DBUILD_TESTS=ON $(DOCKER_SRC_DIR)"

docker-build: docker-image ## Build project with Docker/Ninja
	@echo "Building project with Docker/Ninja..."
	$(DOCKER_RUN) "if [ ! -f $(DOCKER_CROSS_BUILD_DIR)/build.ninja ]; then mkdir -p $(DOCKER_CROSS_BUILD_DIR) && cd $(DOCKER_CROSS_BUILD_DIR) && cmake -GNinja -DBUILD_TESTS=ON $(DOCKER_SRC_DIR); fi && cd $(DOCKER_CROSS_BUILD_DIR) && ninja -j$(DOCKER_JOBS)"

docker-test: docker-build
	@echo "Running tests in Docker (ARM64 via QEMU)..."
	$(DOCKER_RUN) "cd $(DOCKER_CROSS_BUILD_DIR) && ctest --output-on-failure"

docker-clean: docker-image ## Clean Docker build artifacts
	@echo "Cleaning Docker build directory..."
	$(DOCKER_RUN) "rm -rf $(DOCKER_CROSS_BUILD_DIR)"

docker-shell: docker-image ## Start Docker shell for development
	@echo "Starting Docker shell for development..."
	docker run -it --rm --platform linux/arm64 -v $(ACADIA_ROOT):/workspace -v ccache-acadia-server:/home/builder/.ccache $(DOCKER_IMAGE):arm64 bash

# =============================================================================
# Server builds (x86 Ubuntu 22.04 via Docker)
# =============================================================================

docker-image-server: ## Build server Docker image (x86) if not exists
	@if ! docker image inspect $(DOCKER_SERVER_IMAGE) >/dev/null 2>&1; then \
		echo "Building Docker image $(DOCKER_SERVER_IMAGE) for x86 Ubuntu..."; \
		$(MAKE) -C docker build-server; \
	else \
		echo "Docker image $(DOCKER_SERVER_IMAGE) already exists."; \
	fi

docker-build-server: docker-image-server ## Build Acadia Server (x86) with Docker/Ninja
	@echo "Building Acadia Server in Docker (x86 Ubuntu 22.04)..."
	$(DOCKER_SERVER_RUN) "if [ ! -f $(DOCKER_SERVER_BUILD_DIR)/build.ninja ]; then \
		mkdir -p $(DOCKER_SERVER_BUILD_DIR) && \
		cd $(DOCKER_SERVER_BUILD_DIR) && \
		cmake -GNinja -DBUILD_TESTS=ON $(DOCKER_SERVER_SRC_DIR); \
	fi && cd $(DOCKER_SERVER_BUILD_DIR) && ninja -j$(DOCKER_JOBS)"

docker-test-server: docker-build-server ## Run server unit tests in Docker (x86)
	@echo "Running Acadia Server unit tests in Docker (x86)..."
	$(DOCKER_SERVER_RUN) "cd $(DOCKER_SERVER_BUILD_DIR) && ctest --output-on-failure"

docker-clean-server: docker-image-server ## Clean server Docker build artifacts
	@echo "Cleaning Acadia Server Docker build directory..."
	$(DOCKER_SERVER_RUN) "rm -rf $(DOCKER_SERVER_BUILD_DIR)"

docker-shell-server: docker-image-server ## Start server Docker shell (x86)
	@echo "Starting Acadia Server Docker shell (x86 Ubuntu)..."
	docker run -it --rm --platform linux/amd64 -v $(ACADIA_ROOT):/workspace -v ccache-acadia-server:/home/acadia/.ccache $(DOCKER_SERVER_IMAGE) bash

# =============================================================================
# Deploy & Run (on target device)
# =============================================================================

deploy: deploy-a deploy-b ## Deploy to all devices (deploy-a + deploy-b)

deploy-a: docker-build ## Deploy lib and bin to $(IP_A)
	$(call deploy_remote,$(IP_A))

deploy-b: docker-build ## Deploy lib and bin to $(IP_B)
	$(call deploy_remote,$(IP_B))

run-a: deploy-a ## Run test app on $(IP_A) (usage: make run-a [name] [args...], no args = run all)
	$(call run_remote,$(IP_A))

run-b: deploy-b ## Run test app on $(IP_B) (usage: make run-b [name] [args...], no args = run all)
	$(call run_remote,$(IP_B))

# =============================================================================
# Code quality & Docs (run inside the Docker build container)
# =============================================================================

format: docker-build-server ## Format code with clang-format (in Docker)
	@echo "Running clang-format in Docker..."
	$(DOCKER_SERVER_RUN) "cd $(DOCKER_SERVER_BUILD_DIR) && ninja format"

cppcheck: docker-build-server ## Run static analysis with cppcheck (in Docker)
	@echo "Running cppcheck in Docker..."
	$(DOCKER_SERVER_RUN) "cd $(DOCKER_SERVER_BUILD_DIR) && ninja cppcheck"

doc: docker-build-server ## Generate Doxygen documentation (in Docker)
	@echo "Generating documentation in Docker..."
	$(DOCKER_SERVER_RUN) "cd $(DOCKER_SERVER_BUILD_DIR) && ninja doc_doxygen"

# =============================================================================
# Misc
# =============================================================================

setup-completion:
	@echo "Setting up bash completion for make..."
	@if ! grep -q "source $(CURDIR)/make_completion.bash" ~/.bashrc; then \
		echo "source $(CURDIR)/make_completion.bash" >> ~/.bashrc; \
		echo "Added completion to ~/.bashrc. Restart your shell or run 'source ~/.bashrc' to activate."; \
	else \
		echo "Completion already set up in ~/.bashrc."; \
	fi

# =============================================================================
# Help
# =============================================================================

# ── Fleet-standard aliases ────────────────────────────────────────────────────
# Same verbs mean the same thing in every repo; these forward to this
# repo's own targets rather than duplicating their recipes.
.PHONY: fmt lint
fmt: format ## Alias for format
lint: cppcheck ## Alias for cppcheck

# ── Help ──────────────────────────────────────────────────────────────────────
# Targets are self-documenting: text after `## ` on a target line is picked up
# by `make help` automatically, so the listing can never drift from the rules.
.PHONY: help
version: ## Print the project version (CONV-004)
	@echo "0.1.0"

help: ## Show this help
	@printf '\n  \033[1m%s\033[0m\n' 'Acadia-Server'
	@printf '  Usage: make <target> [VAR=value ...]\n'
	@printf '\n'
	@awk 'BEGIN {FS = ":.*?## "} /^[a-zA-Z0-9_.\/-]+:.*?## / { printf "    \033[36m%-24s\033[0m %s\n", $$1, $$2 }' $(MAKEFILE_LIST)
	@printf '\n'

# Standard fleet target: run the same stages as .basecamp.yml locally.
.PHONY: ci
ci: ## Run the Basecamp pipeline stages locally (setup, build, test, lint)
	@./bootstrap.sh
