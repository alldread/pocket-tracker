# Pocket Tracker (working name) — openfpgaOS custom core
#
# The ONE place the app's name lives. Rename here and run `make dist-regen`.
PT_NAME    = Pocket Tracker
PT_AUTHOR  = Ryan
PT_VERSION = 0.1.0
# core id / short name / folder names (lowercase, no spaces)
APP        = tracker
# Pocket bitstream variant: os20 | os25 (full HW mixer) | os30 | ossynth2 (no GPU, link MIDI,
# hardware synth). The default stages runtime/pocket/os25.rbf_r with runtime/pocket/os.bin.
# A bitstream from another FPGA run comes with its own os.bin (they are a pair): point
# RUNTIME_SET at the folder holding both, e.g.
#   make PT_BITSTREAM=ossynth2 RUNTIME_SET=/path/to/your/fpga/build
PT_BITSTREAM ?= os25
RUNTIME_SET ?=
PT_CORE_ID = $(PT_AUTHOR).$(APP)
PT_PLATFORM = $(APP)
PT_YEAR    = 2026
PT_DATE    = 2026-10-20
#
# Targets:
#   make              Build the Pocket .elf (in the SDK container) and stage build/pocket/tracker/
#   make USE_SDK_CONTAINER=0   Same with the Homebrew riscv64-elf-gcc instead of Docker
#   make host         Build build/tracker-host (clang, Mac) — renders audio/frames offline
#   make test         Run the host render and check the WAV is non-silent and the right length
#   make package      Zip the staged core → ../../releases/pocket/tracker-v<ver>.zip
#   make copy         Copy to the SD card. REFUSES unless /Volumes/Pocket is mounted; always prints the file list
#   make dist-regen   Rebuild dist/tracker/ core configs from the SDK templates + instance.json
#   make debug        UART push + console (Pocket + DevKey only)
#   make clean        Remove build artifacts
#
# Sources: every .c under src/tracker/** is compiled (recursive wildcard), so
# trk/, ui/ and snd/ join automatically when they appear. hal/pt_hal_host.c is
# host only; hal/pt_hal_pocket.c is Pocket only. main.c's stand-in app
# (PT_PLACEHOLDER, weak symbols) is compiled by default so the build links
# even while trk/ snd/ ui/ are partial: any real pt_app_* definition wins.
# `make status` lists which pt_app_* calls the placeholder is still filling.
# `make PLACEHOLDER=0` drops the placeholder entirely (the app layer must then
# define all four pt_app_* functions).

TARGET   ?= pocket
MISTER_IP ?= mister.local
SDK_DIR   = ../sdk
ROOT      = $(realpath $(CURDIR)/../..)
OBJ_DIR   = $(ROOT)/.obj/$(APP)
BUILD_DIR = $(OBJ_DIR)
DIST      = $(ROOT)/dist/$(APP)
OUT       = $(ROOT)/build/$(TARGET)/$(APP)
RUNTIME   = $(ROOT)/runtime
TMPL      = $(SDK_DIR)/platforms/pocket/templates
HOST_DIR  = build
HOST_BIN  = $(HOST_DIR)/tracker-host
SD_PATH  ?= /Volumes/Pocket

# ── recursive source discovery (GNU make 3.81 safe) ───────────────────
rwildcard = $(wildcard $1$2) $(foreach d,$(wildcard $1*),$(call rwildcard,$d/,$2))
ALL_C    := $(sort $(patsubst ./%,%,$(call rwildcard,,*.c)))
ALL_C    := $(filter-out $(HOST_DIR)/% tests/%,$(ALL_C))
APP_SRCS := $(filter trk/% snd/% ui/%,$(ALL_C))
SRCS     := $(filter-out hal/pt_hal_host.c,$(ALL_C))
HOST_SRCS := $(filter-out hal/pt_hal_pocket.c,$(ALL_C))
SRCS_CXX  =

PLACEHOLDER ?= 1
ifeq ($(strip $(PLACEHOLDER)),0)
PT_PLACEHOLDER_FLAG =
else
PT_PLACEHOLDER_FLAG = -DPT_PLACEHOLDER
endif

PT_DEFS = -DPT_APP_NAME='"$(PT_NAME)"' -DPT_SAVE_BASENAME='"$(APP)"' $(PT_PLACEHOLDER_FLAG)
# -fschedule-insns -fsched-pressure: pre register allocation scheduling for the in order FPU
# (2026-10-21 CPU pass: the sample loops are bound by dependent float chains the source cannot
# reorder; the scheduler can overlap them where the register count allows)
CFLAGS  = -I$(CURDIR) $(PT_DEFS) -ffast-math -fno-math-errno -funroll-loops -fschedule-insns -fsched-pressure

.DEFAULT_GOAL := all

include $(SDK_DIR)/sdk.mk

# ── Pocket build ──────────────────────────────────────────────────────
all: $(OBJ_DIR)/app.elf release
	@$(SIZE) $< 2>/dev/null || ls -l $<
	@$(MAKE) --no-print-directory status

# Which pt_app_* functions does the placeholder still provide? (weak symbols
# that survived the link show as W/w in nm; strong app definitions show as T.)
status: $(OBJ_DIR)/app.elf
	@nm=$$(command -v $(CROSS)nm || command -v riscv64-elf-nm || command -v nm); \
	 fills=$$($$nm $(OBJ_DIR)/app.elf 2>/dev/null | awk '$$2 ~ /^[Ww]$$/ && $$3 ~ /^pt_app_/ {print $$3}' | tr '\n' ' '); \
	 apps="$(APP_SRCS)"; \
	 echo "  app sources : $${apps:-(none yet)}"; \
	 if [ -n "$$fills" ]; then echo "  placeholder : filling $$fills"; else echo "  placeholder : not used (all pt_app_* are real)"; fi

elf: $(OBJ_DIR)/app.elf

# Stage the APF SD tree under build/pocket/tracker/ (SDK image.sh: copies
# dist/tracker/, adds the bitstream, loader, os.bin, bank.ofsf and the .elf).
# VARIANT rewrites only the STAGED core.json, so dist/ keeps os25 and switching back needs nothing.
release: $(OBJ_DIR)/app.elf dist
	@VARIANT="$(PT_BITSTREAM)" RUNTIME_SET="$(if $(strip $(RUNTIME_SET)),$(abspath $(patsubst ~/%,$(HOME)/%,$(RUNTIME_SET))))" \
	    $(SDK_DIR)/platforms/$(TARGET)/image.sh "$(APP)" "$(OBJ_DIR)/app.elf" "$(ROOT)" "$(DIST)"

# ── dist/tracker: core configs from the SDK templates ─────────────────
# scripts/customize.sh breaks on macOS (sed with / delimiter), so we fill the
# templates ourselves with | as the delimiter. instance.json is ours (data
# slots 4..6 are the user's up to 3 data files, 10..19 the save slots).
DIST_CORE   = $(DIST)/Cores/$(PT_CORE_ID)
DIST_ASSETS = $(DIST)/Assets/$(PT_PLATFORM)/$(PT_CORE_ID)
DIST_PLAT   = $(DIST)/Platforms
DIST_STAMP  = $(DIST_CORE)/core.json
CORE_JSONS  = audio core data input interact variants video

define FILL_TMPL
sed -e 's|{{APP}}|$(APP)|g' -e 's|{{NAME}}|$(PT_NAME)|g' -e 's|{{SHORT}}|$(APP)|g' \
    -e 's|{{AUTHOR}}|$(PT_AUTHOR)|g' -e 's|{{PLATFORM}}|$(PT_PLATFORM)|g' \
    -e 's|{{VERSION}}|$(PT_VERSION)|g' -e 's|{{BITSTREAM}}|$(PT_BITSTREAM)|g' \
    -e 's|{{DATE}}|$(PT_DATE)|g' -e 's|{{YEAR}}|$(PT_YEAR)|g'
endef

dist: $(DIST_STAMP)

$(DIST_STAMP): Makefile instance.json $(wildcard $(TMPL)/*.json)
	@mkdir -p "$(DIST_CORE)" "$(DIST_ASSETS)" "$(DIST_PLAT)/_images"
	@for j in $(CORE_JSONS); do $(FILL_TMPL) "$(TMPL)/$$j.json" > "$(DIST_CORE)/$$j.json"; done
	@$(FILL_TMPL) "$(TMPL)/platform.json" > "$(DIST_PLAT)/$(PT_PLATFORM).json"
	@cp instance.json "$(DIST_ASSETS)/$(APP).json"
	@echo "dist/$(APP)/ regenerated (core $(PT_CORE_ID), \"$(PT_NAME)\" v$(PT_VERSION), $(PT_BITSTREAM))"

dist-regen:
	@rm -f "$(DIST_STAMP)"
	@$(MAKE) --no-print-directory dist

# ── Host build (Mac, clang) ───────────────────────────────────────────
HOST_CC     ?= clang
HOST_CFLAGS  = -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -DPT_HOST -I$(CURDIR) $(PT_DEFS)

host: $(HOST_BIN)

$(HOST_BIN): $(HOST_SRCS) hal/pt_hal.h hal/pt_hal_platform.h Makefile
	@mkdir -p $(HOST_DIR)
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_SRCS) -lm -o $@

# ── Test: offline render, check the WAV ───────────────────────────────
TEST_SECONDS = 2
TEST_DIR     = $(HOST_DIR)/test
TEST_WAV     = $(TEST_DIR)/out.wav
TEST_FRAMES  = $(TEST_DIR)/frames
TEST_SCRIPT  = $(ROOT)/tools/pt/test-buttons.txt
TEST_WAV_BYTES = $(shell echo $$(( 44 + $(TEST_SECONDS) * 48000 * 4 )))

test: $(HOST_BIN)
	@rm -rf "$(TEST_DIR)"; mkdir -p "$(TEST_FRAMES)"
	./$(HOST_BIN) --seconds $(TEST_SECONDS) --wav "$(TEST_WAV)" --frames "$(TEST_FRAMES)" --every 30 \
	    --script "$(TEST_SCRIPT)" --save-dir "$(TEST_DIR)/saves" --expect-sound
	@size=$$(stat -f %z "$(TEST_WAV)" 2>/dev/null || stat -c %s "$(TEST_WAV)"); \
	 if [ "$$size" -ne $(TEST_WAV_BYTES) ]; then echo "FAIL: $(TEST_WAV) is $$size bytes, expected $(TEST_WAV_BYTES)"; exit 1; fi; \
	 echo "ok: $(TEST_WAV) is $$size bytes ($(TEST_SECONDS) s of 48 kHz stereo)"
	@n=$$(ls "$(TEST_FRAMES)"/frame_*.ppm 2>/dev/null | wc -l | tr -d ' '); \
	 if [ "$$n" -lt 1 ]; then echo "FAIL: no frames written"; exit 1; fi; \
	 echo "ok: $$n frame(s) in $(TEST_FRAMES)/"
	@echo "test passed"

# ── Package: zip the staged core ──────────────────────────────────────
package: all
	@$(ROOT)/scripts/package.sh $(APP)

# ── Copy to the SD card (guarded) ─────────────────────────────────────
copy: all
	@echo "Would copy these files into $(SD_PATH)/ (Cores/, Assets/, Platforms/):"
	@cd "$(OUT)" && find Cores Assets Platforms -type f | sort | sed 's|^|  |'
	@if [ ! -d "$(SD_PATH)" ]; then \
	    echo ""; echo "REFUSED: $(SD_PATH) is not mounted. Insert the Pocket SD card and run 'make copy' again."; exit 1; \
	 fi
	@if [ ! -d "$(SD_PATH)/Cores" ] || [ ! -d "$(SD_PATH)/Assets" ]; then \
	    echo ""; echo "REFUSED: $(SD_PATH) has no Cores/ and Assets/ folders, so it does not look like a Pocket card."; exit 1; \
	 fi
	@echo ""; echo "Copying to $(SD_PATH) ..."
	@cp -R "$(OUT)/Cores/." "$(SD_PATH)/Cores/" && echo "  + Cores"
	@cp -R "$(OUT)/Assets/." "$(SD_PATH)/Assets/" && echo "  + Assets"
	@cp -R "$(OUT)/Platforms/." "$(SD_PATH)/Platforms/" && echo "  + Platforms"
	@sync 2>/dev/null || true
	@echo "Done. Eject the card and boot the Pocket."

debug: all
	@$(ROOT)/scripts/debug.sh $$(ls -d $(OUT)/Assets/*/common 2>/dev/null)/$(APP).elf

clean: sdk-clean
	rm -rf $(ROOT)/build/pocket/$(APP) $(ROOT)/build/mister/$(APP) $(HOST_DIR)

.PHONY: all elf release status dist dist-regen host test package copy debug clean
