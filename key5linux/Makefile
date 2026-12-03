PYTHON ?= python3
CC ?= gcc
REPO_ROOT := $(abspath ..)
GPU_LIB_OUT ?= $(REPO_ROOT)/build/libkey5gpu64.so
SCREENSHOT_OUT ?= $(REPO_ROOT)/build/key5linux-desktop-preview.png
SCREENSHOT64_OUT ?= $(REPO_ROOT)/build/key5linux-desktop-64bit.png

.PHONY: all gpu-lib test screenshot screenshot64 preview iso qemu-test spirv clean

all: gpu-lib test screenshot screenshot64

gpu-lib:
	@mkdir -p $(dir $(GPU_LIB_OUT))
	$(CC) -std=c11 -O3 -msse4.1 -ftree-vectorize -fPIC -shared -pthread -Wall -Wextra -Werror \
		-Igpu gpu/key5gpu64.c -o "$(GPU_LIB_OUT)" -ldl -lm

# Regenerate gpu/key5gpu64_spirv.h from gpu/shaders/*.vert|frag (needs glslangValidator,
# provided by glslang-tools). The committed header is used when the tool is absent.
spirv:
	@if command -v glslangValidator >/dev/null 2>&1; then \
		bash tools/gen_spirv.sh; \
	else \
		echo "[spirv] glslangValidator not found; keeping committed key5gpu64_spirv.h"; \
	fi

test: gpu-lib
	KEY5_GPU_LIB="$(GPU_LIB_OUT)" PYTHONPATH="$(REPO_ROOT)" \
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy KEY5_HEADLESS_TEST=1 \
		$(PYTHON) -m unittest discover -s tests -p "test_*.py" -v

screenshot: gpu-lib
	@mkdir -p $(dir $(SCREENSHOT_OUT))
	KEY5_GPU_LIB="$(GPU_LIB_OUT)" PYTHONPATH="$(REPO_ROOT)" \
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy KEY5_HEADLESS_TEST=1 \
		$(PYTHON) -m key5linux.desktop.shell --screenshot "$(SCREENSHOT_OUT)" --open-apps "settings,snake"

screenshot64: gpu-lib
	@mkdir -p $(dir $(SCREENSHOT64_OUT))
	KEY5_GPU_LIB="$(GPU_LIB_OUT)" PYTHONPATH="$(REPO_ROOT)" \
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy KEY5_HEADLESS_TEST=1 \
		$(PYTHON) -m key5linux.desktop.shell --screenshot64 "$(SCREENSHOT64_OUT)" --open-apps "settings,snake"

preview: gpu-lib
	KEY5_GPU_LIB="$(GPU_LIB_OUT)" PYTHONPATH="$(REPO_ROOT)" \
		$(PYTHON) -m key5linux.desktop.shell --web-preview 8080

iso:
	bash tools/build_archiso.sh

qemu-test:
	bash tools/qemu_boot_smoke.sh "$(REPO_ROOT)/key5linux.iso"

clean:
	rm -rf "$(GPU_LIB_OUT)" "$(SCREENSHOT_OUT)" "$(SCREENSHOT64_OUT)" \
	       "$(REPO_ROOT)/key5linux.iso" "$(REPO_ROOT)/key5linux.img"
