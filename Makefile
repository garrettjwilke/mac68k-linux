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
FLOPPY     ?=
CONSOLE    ?=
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
  -e FLOPPY=$(FLOPPY) \
  -e CONSOLE=$(CONSOLE) \
  -e NUGDESK_CFLAGS="$(NUGDESK_CFLAGS)" \
  $(DOCKER_IMG)

.DEFAULT_GOAL := help

.PHONY: help all unified 68000 68020 debug wallpapers sdk apps app submodule-apps \
        tools tool check-config home mount-home \
        kernel-68000 kernel-68020 userland-68000 userland-68020 boot-68000 boot-68020 \
        images clean toolchain

help:
	@echo "=================================================================="
	@echo " mac68k-linux build system"
	@echo "=================================================================="
	@echo ""
	@echo "Nothing was built because 'make' was run without a target."
	@echo "Pick a target below:"
	@echo ""
	@echo "Full disk image builds (kernel + userland + boot + apps + tools):"
	@echo "  make unified          Build unified 68000+68020 HD00_nugget_linux.hda + HD20_apps.hda"
	@echo "  make 68000            Build 68000-only HD00 + HD20_apps"
	@echo "  make 68020            Build 68020/Radius-only HD00 + HD20_apps"
	@echo "  make debug            Build unified debug image (printk + SCC serial + text console)"
	@echo "  make all              Alias for 'make unified'"
	@echo ""
	@echo "Optional kernel/boot build flags (off by default for lean nugdesk-only Mac SE):"
	@echo "  FLOPPY=1              Include IWM 800K floppy driver (/dev/fd0, /dev/fd1)"
	@echo "  CONSOLE=1             Include framebuffer text console (tty0/fbcon) + shell fallback"
	@echo "  DEBUG=1               Enable printk + SCC serial console (implies CONSOLE=1)"
	@echo "  Example: make unified FLOPPY=1 CONSOLE=1"
	@echo ""
	@echo "Component builds (controlled by build.config.json):"
	@echo "  make sdk              Build shared SDK headers + libnug.a"
	@echo "  make apps             Build enabled apps into build/apps/ (ARCH=all|68000|68020)"
	@echo "  make app APP=<name>   Build a single app (e.g. make app APP=calculator)"
	@echo "  make tools            Build enabled tools into build/tools/ (ARCH=all|68000|68020)"
	@echo "  make tool TOOL=<name> Build a single tool (e.g. make tool TOOL=nugcc)"
	@echo "  make images           Repack HD00 + HD20_apps into disk_images/ from current build/"
	@echo ""
	@echo "Home disk & utilities:"
	@echo "  make home             Create a fresh disk_images/HD10_home_directory.hda"
	@echo "  make mount-home       Mount disk_images/HD10_home_directory.hda and wait to safely eject"
	@echo "  make check-config     Validate build.config.json"
	@echo "  make clean            Delete build/ (keeps disk_images/ intact)"
	@echo "  make toolchain        Build Docker image + crosstool-ng m68k toolchain"
	@echo ""
	@echo "Config: edit build.config.json (true/false) to enable or disable apps & tools."

all: unified

check-config:
	@python3 scripts/config.py validate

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

tools: check-config sdk
	@./scripts/build-tools.sh $(ARCH)

tool: check-config sdk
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
	@$(MAKE) unified DEBUG=1 CONSOLE=1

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
