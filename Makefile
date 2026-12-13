CXX := clang++
LD := ld.lld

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

.PHONY: all install clean

all: $(KERNEL)

build/%.o: src/%.cpp
	mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

build/%.o: src/%.S
	mkdir -p $(dir $@)
	$(CXX) $(ASFLAGS) -MMD -MP -c $< -o $@

$(KERNEL): $(OBJECTS) linker.ld Makefile
	$(LD) -static \
		-z max-page-size=0x1000 \
		-T linker.ld \
		-o $@ $(OBJECTS)

install: $(KERNEL)
	mkdir -p ../Sentinel/disk
	cp $(KERNEL) ../Sentinel/disk/kernel.elf

clean:
	rm -rf build
	rm -f ../Sentinel/disk/kernel.elf

-include $(OBJECTS:.o=.d)