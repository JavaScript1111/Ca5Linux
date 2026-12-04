PYTHON ?= python3
CC ?= gcc
REPO_ROOT := $(abspath ..)
GPU_LIB_OUT ?= $(REPO_ROOT)/build/libkey5gpu64.so
SHELL_LIB_OUT ?= $(REPO_ROOT)/build/libkey5shell.so
DESKTOP_OUT ?= $(REPO_ROOT)/build/key5linux-desktop
SHOT_OUT ?= $(REPO_ROOT)/build/key5-screenshot
SCREENSHOT_OUT ?= $(REPO_ROOT)/build/key5linux-desktop-preview.png
SCREENSHOT64_OUT ?= $(REPO_ROOT)/build/key5linux-desktop-64bit.png

.PHONY: all gpu-lib desktop-lib desktop test screenshot screenshot64 preview iso qemu-test spirv clean

all: gpu-lib desktop-lib test screenshot screenshot64

gpu-lib:
	@mkdir -p $(dir $(GPU_LIB_OUT))
	$(CC) -std=c11 -O3 -msse4.1 -ftree-vectorize -fPIC -shared -pthread -Wall -Wextra -Werror \
		-Igpu gpu/key5gpu64.c -o "$(GPU_LIB_OUT)" -ldl -lm

# Native C desktop shell (engine + shell in one shared lib; no python needed)
desktop-lib:
	@mkdir -p $(dir $(SHELL_LIB_OUT))
	$(CC) -std=c11 -O3 -msse4.1 -ftree-vectorize -fPIC -shared -pthread -Wall -Wextra -Werror -Wno-unused-function \
		-Igpu -Idesktop gpu/key5gpu64.c desktop/key5shell.c -o "$(SHELL_LIB_OUT)" -ldl -lm

desktop: desktop-lib
	@mkdir -p $(dir $(DESKTOP_OUT))
	$(CC) -std=c11 -O3 -msse4.1 -ftree-vectorize -pthread -Wall -Wextra -Werror -Wno-unused-function \
		-Igpu -Idesktop gpu/key5gpu64.c desktop/key5shell.c desktop/key5desktop_main.c \
		-o "$(DESKTOP_OUT)" -ldl -lm $(shell sdl2-config --cflags --libs 2>/dev/null || echo -lSDL2)

# Headless PNG screenshots straight from C (stb_image_write, no Pillow)
screenshot screenshot64: desktop-lib
	@mkdir -p $(dir $(SCREENSHOT_OUT)) $(dir $(SHOT_OUT))
	$(CC) -std=c11 -O3 -Igpu -Idesktop gpu/key5gpu64.c desktop/key5shell.c tools/screenshot.c \
		-o "$(SHOT_OUT)" -ldl -lm
	cd . && KEY5_FONT_DIR="$(REPO_ROOT)/key5linux/assets/fonts" "$(SHOT_OUT)" \
		-o "$(SCREENSHOT_OUT)" --hdr16 "$(SCREENSHOT64_OUT)" --apps "settings,snake"

# Regenerate gpu/key5gpu64_spirv.h from gpu/shaders/*.vert|frag (needs glslangValidator,
# provided by glslang-tools). The committed header is used when the tool is absent.
spirv:
	@if command -v glslangValidator >/dev/null 2>&1; then \
		bash tools/gen_spirv.sh; \
	else \
		echo "[spirv] glslangValidator not found; keeping committed key5gpu64_spirv.h"; \
	fi

test: gpu-lib desktop-lib
	KEY5_GPU_LIB="$(GPU_LIB_OUT)" KEY5_SHELL_LIB="$(SHELL_LIB_OUT)" \
		KEY5_FONT_DIR="$(REPO_ROOT)/key5linux/assets/fonts" PYTHONPATH="$(REPO_ROOT)" \
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy KEY5_HEADLESS_TEST=1 \
		$(PYTHON) -m unittest discover -s tests -p "test_*.py" -v

iso:
	bash tools/build_archiso.sh

qemu-test:
	bash tools/qemu_boot_smoke.sh "$(REPO_ROOT)/key5linux.iso"

clean:
	rm -rf "$(GPU_LIB_OUT)" "$(SHELL_LIB_OUT)" "$(DESKTOP_OUT)" "$(SHOT_OUT)" \
	       "$(SCREENSHOT_OUT)" "$(SCREENSHOT64_OUT)" \
	       "$(REPO_ROOT)/key5linux.iso" "$(REPO_ROOT)/key5linux.img"
