#include "boot_snapshot.hpp"

#include "boot_protocol.hpp"
#include <drivers/serial/serial.hpp>
#include "kernel_image.hpp"
#include "boot_stack.hpp"
#include "paging_info.hpp"
#include "mappings.hpp"
#include "memory_map.hpp"
#include "reservations.hpp"
#include "framebuffer.hpp"
#include "modules.hpp"
#include "interrupt_topology.hpp"

namespace boot {

    static bool framebuffer_backed(
        const BootSnapshot& snapshot,
        const FramebufferInfo& fb
    ) {
        const auto* mappings = snapshot.mappings.payload;

        const uint32_t count = read_u32(mappings);
        const uint32_t stride = read_u32(mappings + 4);

        uint64_t covered = 0;

        while (covered < fb.size) {
            const uint64_t physical =
                fb.physical_base + covered;

            const uint64_t virt =
                fb.virtual_base + covered;

            uint64_t advance = 0;

            for (uint32_t i = 0; i < count; ++i) {
                const auto* entry =
                    mappings + 8 + size_t(i) * stride;

                // Framebuffer, RW/NX, UC.
                if (read_u32(entry + 32) != 6 ||
                    read_u32(entry + 24) != 3 ||
                    read_u32(entry + 28) != 0) {
                    continue;
                }

                const uint64_t start = read_u64(entry);
                const uint64_t length = read_u64(entry + 16);

                if (physical < start ||
                    physical - start >= length) {
                    continue;
                }

                const uint64_t offset = physical - start;

                if (read_u64(entry + 8) + offset != virt) {
                    continue;
                }

                advance = length - offset;
                break;
            }

            if (advance == 0) {
                return false;
            }

            covered += advance > fb.size - covered
                ? fb.size - covered
                : advance;
        }

        return true;
    }

    bool inspect_boot_block(
        const uint8_t* bytes,
        size_t available,
        BootSnapshot& out
    ) {
        if (available < 56 ||
            identify(bytes, available) != Format::SentinelV2) {
            return false;
        }

        const size_t header_size = read_u32(bytes + 12);
        const size_t total_size = read_u32(bytes + 16);
        const uint32_t count = read_u32(bytes + 20);

        if (read_u16(bytes + 8) != MAJOR ||
            read_u16(bytes + 10) != MINOR ||
            read_u32(bytes + 24) != PROFILE_X86_64_4LEVEL ||
            header_size != 56 ||
            total_size < header_size ||
            total_size > available ||
            total_size > MAX_BLOCK_SIZE ||
            (total_size & 7) != 0 ||
            read_u64(bytes + 40) !=
                reinterpret_cast<uint64_t>(bytes)) {
            return false;
        }

        BootSnapshot candidate {};

        candidate.block = bytes;
        candidate.total_size = total_size;

        serial::write("Block size: ");
        serial::hex(total_size);
        serial::write("\n");

        serial::write("Tag count: ");
        serial::hex(count);
        serial::write("\n");

        size_t offset = header_size;

        bool seen_kernel = false;
        bool seen_stack = false;
        bool seen_paging = false;
        bool seen_mappings = false;
        bool seen_memory_map = false;
        bool seen_reservations = false;

        for (uint32_t i = 0; i < count; ++i) {
            const size_t remaining = total_size - offset;

            if (remaining < 16) {
                return false;
            }

            const uint8_t* tag = bytes + offset;

            const uint32_t kind = read_u32(tag);
            const uint16_t version = read_u16(tag + 4);
            const uint16_t flags = read_u16(tag + 6);
            const size_t size = read_u32(tag + 8);

            if (kind == 0 ||
                version == 0 ||
                size < 16 ||
                size > remaining) {
                return false;
            }

            const size_t padding = (8 - (size & 7)) & 7;

            if (padding > remaining - size) {
                return false;
            }

            const uint8_t* payload = tag + 16;
            const size_t payload_size = size - 16;

            serial::write("Tag: ");
            serial::hex(kind);
            serial::write("\n");

            serial::write("  Version: ");
            serial::hex(version);
            serial::write("\n");

            serial::write("  Size: ");
            serial::hex(size);
            serial::write("\n");

            if (kind == static_cast<uint32_t>(TagKind::KernelImage)
                && version == 1) {

                if (seen_kernel || !(flags & TAG_REQUIRED)) {
                    return false;
                }

                if (!inspect_kernel_image(payload, payload_size)) {
                    return false;
                }

                seen_kernel = true;

                candidate.kernel_image = {
                    payload,
                    payload_size
                };

            } else if (
                kind == static_cast<uint32_t>(TagKind::BootStack)
                && version == 1
            ) {
                if (seen_stack || !(flags & TAG_REQUIRED)) {
                    return false;
                }

                if (!inspect_boot_stack(payload, payload_size)) {
                    return false;
                }

                seen_stack = true;

                candidate.boot_stack = {
                    payload,
                    payload_size
                };

            }  else if (
                kind == static_cast<uint32_t>(TagKind::Paging)
                && version == 1
            ) {
                if (seen_paging || !(flags & TAG_REQUIRED)) {
                    return false;
                }

                if (!inspect_paging(payload, payload_size)) {
                    return false;
                }

                seen_paging = true;
                candidate.paging = {
                    payload,
                    payload_size
                };

           } else if (
                kind == static_cast<uint32_t>(TagKind::Mappings)
                && version == 1
            ) {
                if (seen_mappings || !(flags & TAG_REQUIRED)) {
                    return false;
                }

                if (!inspect_mappings(payload, payload_size)) {
                    return false;
                }

                seen_mappings = true;

                candidate.mappings = {
                    payload,
                    payload_size
                };
            } else if (
                kind == static_cast<uint32_t>(TagKind::MemoryMap)
                && version == 1
            ) {
                if (seen_memory_map || !(flags & TAG_REQUIRED)) {
                    return false;
                }

                candidate.memory_map = {
                    payload,
                    payload_size
                };

                seen_memory_map = true;  
            } else if (
                kind == static_cast<uint32_t>(TagKind::Reservations)
                && version == 1
            ) {
                if (seen_reservations || !(flags & TAG_REQUIRED)) {
                    return false;
                }

                candidate.reservations = {
                    payload,
                    payload_size
                };

                seen_reservations = true;

                } else if (
                    kind == static_cast<uint32_t>(TagKind::Framebuffer)
                    && version == 1
                ) {
                    if (candidate.framebuffer.payload) {
                        return false;
                    }

                    FramebufferInfo info {};

                    if (!decode_framebuffer(
                            payload,
                            payload_size,
                            info
                        )) {
                        return false;
                    }

                    candidate.framebuffer = {
                        payload,
                        payload_size
                    };

              } else if (
                    kind == static_cast<uint32_t>(TagKind::Modules)
                    && version == 1
                ) {
                    if (candidate.modules.payload) {
                        return false;
                    }

                    candidate.modules = {
                        payload,
                        payload_size
                    };

             } else if (
                    kind == static_cast<uint32_t>(
                        TagKind::InterruptTopology
                    )
                    && version == 1
                ) {
                    if (candidate.interrupt_topology.payload) {
                        return false;
                    }

                    candidate.interrupt_topology = {
                        payload,
                        payload_size
                    };

			} else if (
					kind == static_cast<uint32_t>(TagKind::AcpiRoot)
					&& version == 1
				) {
					if (candidate.acpi_root.payload
						|| payload_size < 28
						|| payload_size > 4104) {
						return false;
					}

					candidate.acpi_root = {
						payload,
						payload_size
					};
              } else {
                if (flags & TAG_REQUIRED) {
                    serial::write("  Unsupported required tag\n");
                    return false;
                }


            }

            offset += size + padding;
        }

        if (!(offset == total_size
            && seen_kernel
            && seen_stack
            && seen_paging
            && seen_mappings
            && seen_memory_map
            && seen_reservations)) {
            return false;
        }

        if (!inspect_memory_map(
            candidate.memory_map.payload,
            candidate.memory_map.length,
            candidate.paging.payload[28]
        )) {
            return false;
        }

        if (!inspect_reservations(
            candidate.reservations.payload,
            candidate.reservations.length,
            candidate.paging.payload[28]
        )) {
            return false;
        }

        if (candidate.framebuffer.payload) {
            FramebufferInfo fb {};

            if (!decode_framebuffer(
                    candidate.framebuffer.payload,
                    candidate.framebuffer.length,
                    fb
                ) ||
                !framebuffer_backed(candidate, fb)) {
                return false;
            }
        }

        if (!inspect_modules(candidate)) {
            return false;
        }

        if (candidate.interrupt_topology.payload) {

            InterruptTopology topology {};

            if (!decode_interrupt_topology(
                candidate.interrupt_topology.payload,
                candidate.interrupt_topology.length,
                candidate.paging.payload[28],
                topology
            )) {
                return false;
            }
        }

        out = candidate;

        return true;

    }

}