#include "boot_stack.hpp"

#include "boot_protocol.hpp"
#include <arch/x86_64/cpu/registers.hpp>
#include <drivers/serial/serial.hpp>

namespace boot {

    bool inspect_boot_stack(
        const uint8_t* payload,
        size_t length
    ) {
        if (length != sizeof(BootStack)) {
            return false;
        }

        const uint64_t physical = read_u64(payload);
        const uint64_t virtual_addr = read_u64(payload + 8);
        const uint64_t size = read_u64(payload + 16);
        const uint64_t initial_rsp = read_u64(payload + 24);

        if (size < 64 * 1024 ||
            (size & 0xFFF) != 0 ||
            (physical & 0xFFF) != 0 ||
            (virtual_addr & 0xFFF) != 0 ||
            physical > UINT64_MAX - size ||
            virtual_addr > UINT64_MAX - size) {
            return false;
        }

        const uint64_t virtual_end = virtual_addr + size;

        if (initial_rsp != virtual_end - 8 ||
            (initial_rsp & 0xF) != 8) {
            return false;
        }

        const uint64_t current_rsp = x86_64::read_rsp();

        if (current_rsp < virtual_addr ||
            current_rsp > initial_rsp) {
            serial::write("  RSP outside bootstrap stack!\n");
            return false;
        }

        serial::write("  Physical start: ");
        serial::hex(physical);
        serial::write("\n");

        serial::write("  Virtual start:  ");
        serial::hex(virtual_addr);
        serial::write("\n");

        serial::write("  Virtual end:    ");
        serial::hex(virtual_end);
        serial::write("\n");

        serial::write("  Stack size:     ");
        serial::hex(size);
        serial::write("\n");

        serial::write("  Initial RSP:    ");
        serial::hex(initial_rsp);
        serial::write("\n");

        serial::write("  Current RSP:    ");
        serial::hex(current_rsp);
        serial::write("\n");

        serial::write("  Stack consumed: ");
        serial::hex(virtual_end - current_rsp);
        serial::write("\n");

        serial::write("  Stack remaining:");
        serial::hex(current_rsp - virtual_addr);
        serial::write("\n");

        serial::write("  Stack bounds check PASSED\n");

        return true;
    }

}