CC      = gcc
CFLAGS  = -m32 -march=i686 -Os -Wall -Wextra -ffreestanding -fno-pic -fno-stack-protector -fno-builtin -fcf-protection=none -mno-sse -mno-mmx
OUT    ?= .

$(OUT)/mochi-boot.elf: start.S loader.c loader.ld Makefile
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -nostdlib -static -no-pie -Wl,-T,loader.ld -Wl,--build-id=none -Wl,-z,noexecstack -Wl,--no-warn-rwx-segments -o $@ start.S loader.c -lgcc
