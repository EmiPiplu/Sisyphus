#include "paging_info.hpp"

#include "boot_protocol.hpp"
#include <arch/x86_64/cpu/registers.hpp>
#include <drivers/serial/serial.hpp>

namespace boot {

    bool inspect_paging(
        const uint8_t* payload,
        size_t length
    ) {
        if (length != sizeof(PagingInfo)) {
            return false;
        }

        const uint64_t root = read_u64(payload);
        const uint64_t direct_map = read_u64(payload + 8);
        const uint64_t page_size = read_u64(payload + 16);

        const uint32_t levels = read_u32(payload + 24);

        const uint8_t physical_bits = payload[28];
        const uint8_t virtual_bits = payload[29];

        const uint64_t flags = read_u64(payload + 32);

        if (page_size != 4096 ||
            levels != 4 ||
            virtual_bits != 48 ||
            physical_bits < 32 ||
            physical_bits > 52 ||
            read_u16(payload + 30) != 0) {
            return false;
        }

        const uint64_t address_mask =
            ((1ull << physical_bits) - 1) & ~0xFFFull;

        if (root == 0 || (root & ~address_mask) != 0) {
            return false;
        }

        const uint64_t cr0 = x86_64::read_cr0();
        const uint64_t cr3 = x86_64::read_cr3();
        const uint64_t cr4 = x86_64::read_cr4();
        const uint64_t efer = x86_64::read_msr(0xC0000080);

        const uint64_t actual_root = cr3 & address_mask;

        const bool pe = (cr0 & (1ull << 0)) != 0;
        const bool pg = (cr0 & (1ull << 31)) != 0;
        const bool wp = (cr0 & (1ull << 16)) != 0;

        const bool pae = (cr4 & (1ull << 5)) != 0;
        const bool la57 = (cr4 & (1ull << 12)) != 0;
        const bool pcide = (cr4 & (1ull << 17)) != 0;

        const bool lma = (efer & (1ull << 10)) != 0;
        const bool nxe = (efer & (1ull << 11)) != 0;

        if (actual_root != root) {
            serial::write("  CR3 root mismatch!\n");
            return false;
        }

        if (!pe || !pg || !pae || !lma || la57 || pcide) {
            serial::write("  Unexpected paging environment!\n");
            return false;
        }

        if (wp != bool(flags & PAGING_WRITE_PROTECT)) {
            serial::write("  Write protection mismatch!\n");
            return false;
        }

        if ((flags & PAGING_NX_ENFORCED) && !nxe) {
            serial::write("  NX protection mismatch!\n");
            return false;
        }

        serial::write("  PML4 physical:   ");
        serial::hex(root);
        serial::write("\n");

        serial::write("  Actual CR3 root: ");
        serial::hex(actual_root);
        serial::write("\n");

        serial::write("  Direct map:      ");
        serial::hex(direct_map);
        serial::write("\n");

        serial::write("  Base page size:  ");
        serial::hex(page_size);
        serial::write("\n");

        serial::write("  Paging levels:   ");
        serial::hex(levels);
        serial::write("\n");

        serial::write("  Physical bits:   ");
        serial::hex(physical_bits);
        serial::write("\n");

        serial::write("  Virtual bits:    ");
        serial::hex(virtual_bits);
        serial::write("\n");

        serial::write("\n");

        serial::write("  CR0:  ");
        serial::hex(cr0);
        serial::write("\n");

        serial::write("  CR3:  ");
        serial::hex(cr3);
        serial::write("\n");

        serial::write("  CR4:  ");
        serial::hex(cr4);
        serial::write("\n");

        serial::write("  EFER: ");
        serial::hex(efer);
        serial::write("\n");

        serial::write("\n");

        serial::write("  Supervisor WP: ");
        serial::write(wp ? "Enabled\n" : "Disabled\n");

        serial::write("  NXE:           ");
        serial::write(nxe ? "Enabled\n" : "Disabled\n");

        serial::write("  NX enforced:   ");
        serial::write(
            (flags & PAGING_NX_ENFORCED)
                ? "Advertised\n"
                : "No\n"
        );

        serial::write("  Paging state check PASSED\n");

        return true;
    }

}