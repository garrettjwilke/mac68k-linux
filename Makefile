# mac68k-linux top-level build system
#
# Common targets:
#   make              Build unified HD00_nugget_linux.hda + HD20_apps.hda (68000 + 68020)
#   make 68000        Build 68000-only HD00 + HD20_apps
#   make 68020        Build 68020/Radius-only HD00 + HD20_apps
#   make debug        Build unified HD00_nugget_linux_debug.hda (with printk + SCC serial)
#   make sdk          Build shared SDK headers & libnug.a
#   make apps         Build enabled apps in src/apps/*/ (ARCH=all|68000|68020)
#   make app APP=foo  Build a single app quickly (e.g. make app APP=calculator)
#   make tools        Build enabled tools in src/tools/*/ (ARCH=all|68000|68020)
#   make tool TOOL=x  Build a single tool (e.g. make tool TOOL=nugcc)
#   make check-config Validate build.config.json
#   make images       Pack HD00 + HD20_apps from current build/
#   make clean        Remove build/
#   make toolchain    Build Docker image and crosstool-ng toolchain

REPO       := $(CURDIR)
DOCKER_IMG ?= macplus-build
ARCH       ?= all
DEBUG      ?=
PROF       ?=
NUGDESK_CFLAGS ?=

PY := $(shell \
  if [ -x "$(REPO)/.venv/bin/python" ]; then echo "$(REPO)/.venv/bin/python"; \
  elif [ -x "$(REPO)/../nugget-linux/.venv/bin/python" ]; then echo "$(REPO)/../nugget-linux/.venv/bin/python"; \
  else echo python3; fi)

DOCKER_RUN := docker run --rm \
  -v macplus-xtools:/home/build/x-tools \
  -v macplus-work:/home/build/work \
  -v "$(REPO)":/repo \
  -e REPO=/repo \
  -e DEBUG=$(DEBUG) \
  -e PROF=$(PROF) \
  -e NUGDESK_CFLAGS="$(NUGDESK_CFLAGS)" \
  $(DOCKER_IMG)

.PHONY: all unified 68000 68020 debug wallpapers sdk apps app submodule-apps \
        tools tool check-config home mount-home \
        kernel-68000 kernel-68020 userland-68000 userland-68020 boot-68000 boot-68020 \
        images clean toolchain help

all: unified

check-config:
	@python3 scripts/config.py validate

help:
	@echo "mac68k-linux build targets:"
	@echo "  make [unified]        Unified HD00_nugget_linux.hda + HD20_apps.hda (68000 + 68020)"
	@echo "  make 68000            68000-only HD00 + HD20_apps"
	@echo "  make 68020            68020/Radius-only HD00 + HD20_apps"
	@echo "  make debug            Unified debug build (printk + SCC serial console)"
	@echo "  make sdk              Build shared SDK headers + libnug.a"
	@echo "  make apps             Build enabled apps (per build.config.json) into build/apps/"
	@echo "  make app APP=<name>   Build a single app (e.g. make app APP=calculator)"
	@echo "  make tools            Build enabled tools (per build.config.json) into build/tools/"
	@echo "  make tool TOOL=<name> Build a single tool (e.g. make tool TOOL=nugcc)"
	@echo "  make check-config     Validate build.config.json"
	@echo "  make home             Create a fresh build/images/HD10_home_directory.hda"
	@echo "  make mount-home       Mount HD10_home_directory.hda and wait to safely eject"
	@echo "  make images           Pack build/images/HD00 + HD20 from current build/"
	@echo "  make clean            Delete build/"
	@echo "  make toolchain        Build Docker image + crosstool-ng m68k toolchain"

wallpapers:
	@if ls assets/wallpapers/*.png >/dev/null 2>&1; then \
	  mkdir -p build/wallpapers; \
	  $(PY) -I boot/mkwallpapers.py assets/wallpapers build/wallpapers; \
	fi

sdk:
	$(DOCKER_RUN) /repo/scripts/build-sdk.sh $(ARCH)

kernel-68000:
	$(DOCKER_RUN) /repo/scripts/build-kernel.sh 68000

kernel-68020:
	$(DOCKER_RUN) /repo/scripts/build-kernel.sh 68020

userland-68000: wallpapers
	$(DOCKER_RUN) /repo/scripts/build-userland.sh 68000

userland-68020: wallpapers
	$(DOCKER_RUN) /repo/scripts/build-userland.sh 68020

boot-68000: kernel-68000
	$(DOCKER_RUN) /repo/scripts/build-boot.sh 68000

boot-68020: kernel-68020
	$(DOCKER_RUN) /repo/scripts/build-boot.sh 68020

apps: check-config sdk
	$(DOCKER_RUN) /repo/scripts/build-apps.sh $(ARCH)
	@$(MAKE) submodule-apps ARCH=$(ARCH)

submodule-apps: check-config
	@for a in $$(python3 scripts/config.py list apps --enabled); do \
	  if [ ! -f "src/apps/$$a/app.mk" ] && [ -f "src/apps/$$a/Makefile" ]; then \
	    case "$(ARCH)" in \
	      68000) $(MAKE) -C "src/apps/$$a" MAC68K_DIR="$(REPO)" 68000 ;; \
	      68020) $(MAKE) -C "src/apps/$$a" MAC68K_DIR="$(REPO)" 68020 ;; \
	      *)     $(MAKE) -C "src/apps/$$a" MAC68K_DIR="$(REPO)" both  ;; \
	    esac; \
	  fi; \
	done

tools: check-config
	@./scripts/build-tools.sh $(ARCH)

tool: check-config
	@if [ -z "$(TOOL)" ]; then echo "Usage: make tool TOOL=<name> [ARCH=all|68000|68020]"; exit 1; fi
	@./scripts/build-tools.sh $(ARCH) "$(TOOL)"

app:
	@if [ -z "$(APP)" ]; then echo "Usage: make app APP=<name> [ARCH=all|68000|68020]"; exit 1; fi
	@if [ -f "src/apps/$(APP)/app.mk" ]; then \
	  $(DOCKER_RUN) /repo/scripts/build-apps.sh $(ARCH) "$(APP)"; \
	elif [ -f "src/apps/$(APP)/Makefile" ]; then \
	  case "$(ARCH)" in \
	    68000) $(MAKE) -C "src/apps/$(APP)" MAC68K_DIR="$(REPO)" 68000 ;; \
	    68020) $(MAKE) -C "src/apps/$(APP)" MAC68K_DIR="$(REPO)" 68020 ;; \
	    *)     $(MAKE) -C "src/apps/$(APP)" MAC68K_DIR="$(REPO)" both  ;; \
	  esac; \
	else \
	  echo "Error: src/apps/$(APP) has no app.mk or Makefile" >&2; exit 1; \
	fi

unified: check-config wallpapers
	$(DOCKER_RUN) bash -c ' \
	  set -e; \
	  /repo/scripts/build-sdk.sh all; \
	  /repo/scripts/build-kernel.sh 68000; \
	  /repo/scripts/build-userland.sh 68000; \
	  /repo/scripts/build-boot.sh 68000; \
	  /repo/scripts/build-kernel.sh 68020; \
	  /repo/scripts/build-userland.sh 68020; \
	  /repo/scripts/build-boot.sh 68020; \
	  /repo/scripts/build-apps.sh all'
	@$(MAKE) submodule-apps ARCH=all
	@./scripts/build-tools.sh all
	DEBUG=$(DEBUG) PY="$(PY)" ./scripts/build-images.sh unified

68000: check-config wallpapers
	$(DOCKER_RUN) bash -c ' \
	  set -e; \
	  /repo/scripts/build-sdk.sh 68000; \
	  /repo/scripts/build-kernel.sh 68000; \
	  /repo/scripts/build-userland.sh 68000; \
	  /repo/scripts/build-boot.sh 68000; \
	  /repo/scripts/build-apps.sh 68000'
	@$(MAKE) submodule-apps ARCH=68000
	@./scripts/build-tools.sh 68000
	DEBUG=$(DEBUG) PY="$(PY)" ./scripts/build-images.sh 68000

68020: check-config wallpapers
	$(DOCKER_RUN) bash -c ' \
	  set -e; \
	  /repo/scripts/build-sdk.sh 68020; \
	  /repo/scripts/build-kernel.sh 68020; \
	  /repo/scripts/build-userland.sh 68020; \
	  /repo/scripts/build-boot.sh 68020; \
	  /repo/scripts/build-apps.sh 68020'
	@$(MAKE) submodule-apps ARCH=68020
	@./scripts/build-tools.sh 68020
	DEBUG=$(DEBUG) PY="$(PY)" ./scripts/build-images.sh 68020

debug:
	@$(MAKE) unified DEBUG=1

images: check-config
	DEBUG=$(DEBUG) PY="$(PY)" ./scripts/build-images.sh $(if $(filter 68000 68020,$(ARCH)),$(ARCH),unified)

home:
	@./scripts/mkhome-hda.sh

mount-home:
	@./scripts/home-dir-mount.sh

clean:
	rm -rf build

toolchain:
	docker build -t $(DOCKER_IMG) docker
	docker run --rm -v macplus-xtools:/home/build/x-tools -v macplus-work:/home/build/work \
	  -v "$(REPO)/docker":/scripts $(DOCKER_IMG) /scripts/build-toolchain.sh
