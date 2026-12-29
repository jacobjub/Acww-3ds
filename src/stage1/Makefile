ifeq ($(strip $(DEVKITARM)),)
$(error DEVKITARM is not set; run this from the devkitPro shell)
endif
include $(DEVKITARM)/3ds_rules

ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS  := -std=gnu11 -Wall -Wextra -O2 -mword-relocations -ffunction-sections \
           $(ARCH) -D__3DS__ -I$(DEVKITPRO)/libctru/include
LDFLAGS := -specs=3dsx.specs $(ARCH) -L$(DEVKITPRO)/libctru/lib

all: acww-stage1.3dsx

acww-stage1.elf: source/main.o
	$(CC) $(LDFLAGS) $^ -lctru -lm -o $@

source/main.o: source/main.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f source/main.o acww-stage1.elf acww-stage1.3dsx

.PHONY: all clean
