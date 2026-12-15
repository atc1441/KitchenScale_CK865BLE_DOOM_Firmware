# DOOM for the CK865BLE scale (HS6621CG).
#
# Based on Artur Bieniek's DMC100-Doom (upstream/), which targets an AT32F415
# with 32 KB of SRAM and a 101 KB app slot and therefore streams code overlays
# from storage.  We have ~680 KB of free internal flash, so this build is flat:
# every overlay source is linked resident and the --wrap indirection is left
# out.  The platform layer underneath is ours (plat/).
#
#   make engine   compile the engine and port objects only
#   make doom     the full image

U        := upstream
CC       := arm-none-eabi-gcc
OBJCOPY  := arm-none-eabi-objcopy
B        := build

ARCH     := -mcpu=cortex-m4 -mthumb -mfloat-abi=soft
# Upstream squeezes its meter build into a 99 KB slot and therefore uses -Oz.
# We have about 680 KB of internal flash free, so the roomier setting its own
# PY32 target uses applies here: -O2 throughout.  Worth 2.4x the frame rate.
OPT      ?= -O2
# Measuring costs time too.  PROFILE=1 builds the sampling profiler into the
# millisecond tick and the per-second RTT report that src/tools/doomprof.py
# reads; off, the frame line stays (it is cheap) and the sampler does not.
PROFILE  ?= 0
# The panel bus at the full core clock rather than half of it: 64 MHz
# instead of 32, which halves the pixel half of a frame.  Verified with the
# camera, not with the ST7789 datasheet, which asks for a quarter of it.
LCD_BUS  ?= -DLCD_FAST_BUS
DEFS     := -DDMC_FW -DDMC_HASHORDER -DDMC_SINE_L1 -DOVL_RESIDENT             -DPLAT_PROFILE=$(PROFILE)
INC      := -I$(U)/platform -I$(U)/platform/apps -I$(U)/port/game -I$(U)/port/data -I$(U)/port/math \
            -I$(U)/port/render -I$(U)/port/obj -I$(U)/port/ovl -I$(U)/tests/lockstep -I$(U)/controller/rc-n1 -I$(U)/gen -I../fw -Iplat -I. \
            -isystem $(U)/engine
CFLAGS   := $(ARCH) $(OPT) -g -std=gnu11 -ffreestanding -fno-builtin -fno-common \
            -ffunction-sections -fdata-sections -fwrapv -fsigned-char -w \
            $(DEFS) $(INC) -MMD -MP

ENG_OUT  := am_map.c z_zone.c m_argv.c
ENG_SRC  := $(filter-out $(addprefix $(U)/engine/,$(ENG_OUT)),$(wildcard $(U)/engine/*.c))
# The scale has no USB host, so the data volume is left out.
PORT_OUT := $(U)/port/game/dmc_usb.c
PORT_SRC := $(filter-out $(PORT_OUT),$(wildcard $(U)/port/game/*.c) \
            $(wildcard $(U)/port/data/*.c) $(wildcard $(U)/port/obj/*.c) \
            $(wildcard $(U)/port/render/*.c) $(wildcard $(U)/port/math/*.c))
GEN_SRC  := $(U)/gen/info.c $(U)/gen/trig_tables.c $(U)/gen/view.c $(U)/gen/colormap.c
PLAT_SRC := $(U)/tests/lockstep/hash.c $(U)/platform/rt.c $(U)/platform/text.c $(U)/platform/font8x8.c $(U)/platform/apps/ui.c \
            $(wildcard plat/*.c)

# The scale's own drivers, pulled in under panel_* names (plat/fw_rename.h),
# plus the port's small UI helpers.
FW_SRC   := ../fw/lcd.c ../fw/board.c ../fw/rtt.c ../fw/ui.c ../fw/scale.c ../fw/store.c ../fw/pics.c ../fw/font_aa.c
FW_OBJ   := $(patsubst ../fw/%.c,$(B)/fw/%.o,$(FW_SRC))

SRC      := $(ENG_SRC) $(PORT_SRC) $(GEN_SRC) $(PLAT_SRC)
OBJ      := $(patsubst %.c,$(B)/%.o,$(SRC))

# --wrap=D_PostEvent is not optional.
#
# With -DDMC_FW the engine's event ring holds two entries (d_event.c),
# because the port is built to handle each event the moment it is posted
# -- that is what __wrap_D_PostEvent in port/game/i_dmc.c does.  Without
# the wrap the ring silently overwrites itself: of seventeen key presses
# the engine saw none, which is why firing in DOOM did nothing for a
# long time.  The overlay wraps really are unnecessary in this flat
# build; this one is not.
LDFLAGS  := $(ARCH) -nostdlib -Wl,--wrap=D_PostEvent -Wl,--gc-sections -Wl,-Map,$(B)/doom.map -Wl,--defsym=__dmc_variant=1 -Wl,--defsym=STACK_SIZE_OVERRIDE=0x1000 -Wl,--defsym=CORE_SIZE_OVERRIDE=19456 -Wl,-L,link -T link/doom.ld

# The drawer inner loops: upstream keeps them unrolled-off deliberately.
$(B)/$(U)/port/render/r_inner.o: CFLAGS += -fno-unroll-loops

# The lockstep hash helper is built the way the firmware builds it.
$(B)/$(U)/tests/lockstep/hash.o: CFLAGS += -DLS_SMALL -DLS_NOFILE -DLS_SKIP_RESTING_CORPSES=1

# Objects depend on the switches, not only on their source.  Without this a
# PROFILE=1 or LCD_BUS= build quietly reuses objects compiled the other way
# round, and the measurement that follows compares an image with itself --
# which is exactly what happened once.  The stamp changes only when the
# switches do, so an ordinary edit still rebuilds just what it touched.
STAMP    := $(B)/flags.stamp
OPTS     := $(OPT) | $(DEFS) | $(LCD_BUS)
$(shell mkdir -p $(B) && { [ "$$(cat $(STAMP) 2>/dev/null)" = "$(OPTS)" ] || printf '%s' '$(OPTS)' > $(STAMP); })

.PHONY: engine doom clean
engine: $(patsubst %.c,$(B)/%.o,$(ENG_SRC) $(PORT_SRC) $(GEN_SRC))
	@echo "engine objects: $(words $^)"

doom: $(B)/doom.bin

$(B)/doom.elf: $(OBJ) $(FW_OBJ) link/doom.ld link/regions.ld
	$(CC) $(CFLAGS) $(LDFLAGS) $(OBJ) $(FW_OBJ) -o $@ -lgcc
	@arm-none-eabi-size $@

$(B)/doom.bin: $(B)/doom.elf
	$(OBJCOPY) -O binary $< $@
	@stat -c '%n: %s bytes' $@

$(B)/%.o: %.c $(STAMP)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

# The scale's drivers need their own defines and the rename header.
$(B)/fw/%.o: ../fw/%.c $(STAMP)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -DMID_TAKEOVER -DSET_VTOR -DBAND_ROWS=4 -DBOARD_BEEPER $(LCD_BUS) -include plat/fw_rename.h -c $< -o $@

clean:
	rm -rf $(B)

-include $(OBJ:.o=.d)
