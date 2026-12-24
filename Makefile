CXX := clang++
LD := ld.lld

CPPFLAGS := -Isrc

ASFLAGS := --target=x86_64-unknown-none-elf

CXXFLAGS := --target=x86_64-unknown-none-elf \
            -std=c++20 \
            -ffreestanding \
            -fno-exceptions \
            -fno-rtti \
            -fno-stack-protector \
            -fno-pic \
            -fno-pie \
            -fno-unwind-tables \
            -fno-asynchronous-unwind-tables \
            -mno-red-zone \
            -mcmodel=kernel \
            -mgeneral-regs-only \
            -O2 \
            -Wall \
            -Wextra

CPP_SOURCES := $(sort $(shell find src -type f -name '*.cpp'))
ASM_SOURCES := $(sort $(shell find src -type f -name '*.S'))

OBJECTS := $(patsubst src/%.cpp,build/%.o,$(CPP_SOURCES)) \
           $(patsubst src/%.S,build/%.o,$(ASM_SOURCES))

KERNEL := build/kernel.elf

INITRD := build/initrd.img

INITRD_FILES := $(shell find initrd -type f)

.PHONY: all install clean

all: $(KERNEL) $(INITRD)

build/%.o: src/%.cpp
	mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

build/%.o: src/%.S
	mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(ASFLAGS) -MMD -MP -c $< -o $@

$(INITRD): $(INITRD_FILES) Makefile
	mkdir -p build
	cd initrd && find . -print0 | cpio --null -o -H newc > ../$(INITRD)

$(KERNEL): $(OBJECTS) linker.ld Makefile
	$(LD) -static \
		-z max-page-size=0x1000 \
		-T linker.ld \
		-o $@ $(OBJECTS)

install: $(KERNEL) $(INITRD)
	mkdir -p ../Sentinel/disk
	cp $(KERNEL) ../Sentinel/disk/kernel.elf
	cp $(INITRD) ../Sentinel/disk/initrd.img

clean:
	rm -rf build
	rm -f ../Sentinel/disk/kernel.elf
	rm -f ../Sentinel/disk/initrd.img

-include $(OBJECTS:.o=.d)