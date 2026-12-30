# Mochi: static Mach-O programs. OUT is where they go.
MOCHI_TC ?= /opt/mochi-tc
TC  = $(MOCHI_TC)/mochi/bin
OUT ?= ../../BUILD/mochi/userland
CFLAGS = -target x86_64-apple-macosx11.0 -O2 -g0 -std=gnu11 -Wall -Wextra -Werror \
	-Wno-missing-field-initializers -ffreestanding -fno-builtin -fno-stack-protector -static -mno-red-zone
PROGS = launchd sh mochibox selftest

all: $(PROGS:%=$(OUT)/%)

$(OUT)/%.o: %.c mochi.h
	@mkdir -p $(OUT)
	$(TC)/clang $(CFLAGS) -c -o $@ $<
$(OUT)/%.o: %.s
	@mkdir -p $(OUT)
	$(TC)/clang -target x86_64-apple-macosx11.0 -c -o $@ $<
$(OUT)/mochibox.o: box.c mochi.h
	@mkdir -p $(OUT)
	$(TC)/clang $(CFLAGS) -c -o $@ $<
$(OUT)/%: $(OUT)/start.o $(OUT)/libc.o $(OUT)/%.o
	$(TC)/ld -Z -arch x86_64 -static -platform_version macos 11.0 11.0 -e start -o $@ $^

clean:
	rm -rf $(OUT)
.PRECIOUS: $(OUT)/%.o
.PHONY: all clean
