ifeq ($(strip $(DEVKITARM)),)
$(error DEVKITARM is not set; run this from the devkitPro shell)
endif
include $(DEVKITARM)/3ds_rules

ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS  := -std=gnu11 -Wall -Wextra -O2 -mword-relocations -ffunction-sections $(ARCH) -D__3DS__ -I$(DEVKITPRO)/libctru/include
LDFLAGS := -specs=3dsx.specs $(ARCH) -L$(DEVKITPRO)/libctru/lib
OBJS    := source/main.o source/core.o source/fruit.o source/gx.o source/layers.o source/video.o source/shader_shbin.o source/lowlevel.o source/sound.o source/ui.o source/tween.o source/scale.o source/dspfirm.o

all: acww-port.3dsx
acww-port.elf: $(OBJS)
	$(CC) $(LDFLAGS) $^ -lcitro3d -lctru -lm -o $@
source/shader_shbin.h: source/shader.v.pica
	picasso -o source/shader.shbin $<
	bin2s -a 4 -H source/shader_shbin.h source/shader.shbin > source/shader_shbin.s
source/shader_shbin.s: source/shader_shbin.h
source/video.o: source/shader_shbin.h source/video.h
source/main.o: source/video.h source/dspfirm.h
source/dspfirm.o: source/dspfirm.h
source/video.o: source/ui.h
source/%.o: source/%.c source/core.h source/gx.h source/sound.h source/ui.h source/video.h source/known.h
	$(CC) $(CFLAGS) -c $< -o $@
source/%.o: source/%.s
	$(CC) $(ARCH) -c $< -o $@
cia/acww.smdh: cia/icon48.png cia/icon24.png
	smdhtool --create "Animal Crossing: Wild World" "Animal Crossing: Wild World, native 3DS port" "Homebrew port" cia/icon48.png $@ cia/icon24.png
acww-port.3dsx: acww-port.elf cia/acww.smdh
	3dsxtool $< $@ --smdh=cia/acww.smdh
	@echo built ... $@
clean:
	rm -f $(OBJS) acww-port.elf acww-port.3dsx
.PHONY: all clean
