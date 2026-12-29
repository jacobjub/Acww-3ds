export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM PATH=/opt/devkitpro/devkitARM/bin:$PATH
cd "$(dirname "$0")/.."
arm-none-eabi-gcc -std=gnu11 -Wall -Wextra -O2 -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -nostartfiles -DGX_LOG \
  -Wl,-Ttext=0x00100000 -Wl,-e,_start -o ${OUT:-test/core.elf} test/stub.s test/stub.c source/core.c source/fruit.c source/gx.c source/layers.c source/sound.c source/ui.c source/tween.c source/scale.c source/lowlevel.s 2>&1
