#include "publish.hpp"
#include "device_memory.hpp"
#include "registers.hpp"

#include <arch/x86_64/paging/paging.hpp>
#include <kernel/log/log.hpp>

namespace drivers::usb::xhci {

    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        namespace reg = registers;

        uint32_t read32(uint64_t a) {
            return *reinterpret_cast<
                volatile const uint32_t*
            >(a);
        }

        void write32(uint64_t a, uint32_t v) {
            *reinterpret_cast<
                volatile uint32_t*
            >(a) = v;
        }

        uint64_t read_address(
            uint64_t a,
            bool dma64
        ) {
            const uint64_t low = read32(a);

            return dma64
                ? low | (uint64_t(read32(a + 4)) << 32)
                : low;
        }

        void write_address(
            uint64_t a,
            uint64_t v,
            bool dma64
        ) {
            if (dma64) {
                *reinterpret_cast<
                    volatile uint64_t*
                >(a) = v;
            } else {
                write32(a, uint32_t(v));
            }
        }

        bool halted(const Controller& c) {
            uint32_t cmd;
            uint32_t sts;

            return reg::read32(
                    c,
                    reg::operational(c, reg::USBCMD),
                    cmd
                )

                && reg::read32(
                    c,
                    reg::operational(c, reg::USBSTS),
                    sts
                )

                && cmd != UINT32_MAX
                && sts != UINT32_MAX

                && !(cmd & (
                    reg::CMD_RUN
                    | reg::CMD_EVENTS
                    | reg::CMD_ASYNC
                ))

                && (sts & reg::STS_HALTED)

                && !(sts & (
                    reg::STS_CNR
                    | reg::STS_HSE
                    | reg::STS_HCE
                    | reg::STS_SSS
                    | reg::STS_RSS
                ));
        }

        bool map_interrupter0(
            const boot::BootSnapshot& snapshot,
            const Controller& c,
            uint64_t& address
        ) {
            // Deliberate initial-driver layout limit.

            constexpr uint64_t LIMIT = 0x10000;

            const uint64_t op_end =
                uint64_t(c.capability_length)
                + reg::PORT_BASE
                + uint64_t(c.max_ports)
                    * reg::PORT_STRIDE;

            const uint64_t rt =
                c.runtime_offset;

            const uint64_t rt_end =
                rt + reg::IR0
                + uint64_t(c.max_interrupters) * 32;

            const uint64_t db =
                c.doorbell_offset;

            const uint64_t db_end =
                db + (uint64_t(c.max_slots) + 1) * 4;

            if (
                (rt & 31)
                || (db & 3)
                || rt < op_end
                || db < op_end
                || rt_end > LIMIT
                || db_end > LIMIT
                || (rt < db_end && db < rt_end)
            ) {
                return false;
            }

            const uint64_t offset =
                rt + reg::IR0;

            const uint64_t page =
                offset & ~0xfffull;

            if (c.mmio_physical > UINT64_MAX - page) {
                return false;
            }

            uint64_t mapped = 0;

            if (!x86_64::paging::map_mmio_page(
                    snapshot,
                    c.mmio_physical + page,
                    mapped
                )) {

                return false;
            }

            // A 32-byte aligned interrupter
            // fits entirely within one page.

            address =
                mapped + (offset & 0xfff);

            return true;
        }

        bool valid_page(
            const memory::dma::Page& p,
            bool dma64
        ) {
            const uint64_t a =
                p.device_address();

            return p.allocated()
                && p.data()
                && a
                && !(a & 0xfff)
                && (dma64 || a <= 0xfffff000ull);
        }

        bool bind_memory(
            const Controller& c,
            DeviceMemory& m
        ) {
            if (
                !m.dma.ready()
                || !m.rings.prepared
                || !m.slots
                || m.slots > c.max_slots

                || m.scratchpad_count != c.scratchpads
                || m.scratchpad_count > MAX_SCRATCHPADS

                || !valid_page(m.dcbaa, c.dma64)
                || !valid_page(m.rings.command, c.dma64)
                || !valid_page(m.rings.event, c.dma64)
                || !valid_page(m.rings.erst, c.dma64)
            ) {
                return false;
            }

            if (m.scratchpad_count) {
                if (!valid_page(
                        m.scratchpad_array,
                        c.dma64
                    )) {

                    return false;
                }

                for (
                    unsigned i = 0;
                    i < m.scratchpad_count;
                    ++i
                ) {
                    if (!valid_page(
                            m.scratchpads[i],
                            c.dma64
                        )) {

                        return false;
                    }
                }
            }

            auto* dcbaa =
                static_cast<uint64_t*>(
                    m.dcbaa.data()
                );

            if (m.scratchpad_count) {

                auto* array =
                    static_cast<uint64_t*>(
                        m.scratchpad_array.data()
                    );

                for (
                    unsigned i = 0;
                    i < m.scratchpad_count;
                    ++i
                ) {
                    array[i] =
                        m.scratchpads[i].device_address();
                }

                dcbaa[0] =
                    m.scratchpad_array.device_address();
            }

            auto* command =
                static_cast<Trb*>(
                    m.rings.command.data()
                );

            command[COMMAND_LINK_INDEX].parameter =
                m.rings.command.device_address();

            auto* erst =
                static_cast<EventRingSegment*>(
                    m.rings.erst.data()
                );

            erst[0].base =
                m.rings.event.device_address();

            return true;
        }

        const char* publish_one(
            const boot::BootSnapshot& snapshot,
            const Controller& c,
            DeviceMemory& m
        ) {
            const uint64_t op =
                c.mmio_virtual + c.capability_length;

            // Use naturally aligned address-register writes.

            if ((op & 7) || !halted(c)) {
                return "controller not halted/ready or OP base unaligned";
            }

            pci::Function current {};
            pci::MemoryBar bar {};

            if (
                !pci::read_function(
                    c.function.address,
                    current
                )

                || current.vendor_id != c.function.vendor_id
                || current.device_id != c.function.device_id
                || (current.command & 6u) != 6u

                || !pci::memory_bar0(current, bar)
                || bar.address != c.mmio_physical
            ) {
                return "PCI BAR or DMA readiness changed";
            }

            uint64_t ir = 0;

            if (!map_interrupter0(
                    snapshot,
                    c,
                    ir
                )) {

                return "runtime register mapping rejected";
            }

            const uint32_t config =
                read32(op + reg::CONFIG);

            const uint32_t iman =
                read32(ir + reg::IMAN);

            const uint32_t size =
                read32(ir + reg::ERSTSZ);

            const uint32_t crcr =
                read32(op + reg::CRCR);

            if (
                config == UINT32_MAX
                || iman == UINT32_MAX
                || size == UINT32_MAX
                || crcr == UINT32_MAX

                || (config & 0xffu)
                || (iman & reg::IMAN_IE)
                || (size & 0xffffu)
                || (crcr & reg::CRCR_CRR)
            ) {
                return "registers not in expected reset state";
            }

            if (!bind_memory(c, m) || !halted(c)) {
                return "DMA binding or halt verification failed";
            }

            // Make coherent DMA structures visible
            // before publishing their addresses.

            asm volatile("mfence" ::: "memory");

            const uint64_t dcbaa =
                m.dcbaa.device_address();

            const uint64_t cmd =
                m.rings.command.device_address();

            const uint64_t evt =
                m.rings.event.device_address();

            const uint64_t erst =
                m.rings.erst.device_address();

            m.interrupter0_virtual = ir;

            write32(
                op + reg::CONFIG,
                (config & ~0xffu) | m.slots
            );

            write_address(
                op + reg::DCBAAP,
                dcbaa,
                c.dma64
            );

            write_address(
                op + reg::CRCR,
                cmd | reg::CRCR_RCS,
                c.dma64
            );

            write32(
                ir + reg::ERSTSZ,
                (size & 0xffff0000u) | 1u
            );

            write_address(
                ir + reg::ERDP,
                evt,
                c.dma64
            );

            write_address(
                ir + reg::ERSTBA,
                erst,
                c.dma64
            );

            if (
                (read32(op + reg::CONFIG) & 0xffu)
                    != m.slots

                || (
                    read_address(op + reg::DCBAAP, c.dma64)
                        & ~0x3full
                ) != dcbaa

                || (
                    read32(ir + reg::ERSTSZ) & 0xffffu
                ) != 1

                || (
                    read_address(ir + reg::ERDP, c.dma64)
                        & ~0xfull
                ) != evt

                || (
                    read_address(ir + reg::ERSTBA, c.dma64)
                        & ~0x3full
                ) != erst

                || (
                    read32(op + reg::CRCR) & reg::CRCR_CRR
                )

                || (
                    read32(ir + reg::IMAN) & reg::IMAN_IE
                )

                || !halted(c)
            ) {
                return "publication register verification failed";
            }

            return nullptr;
        }

    }

    void publish_device_memory(
        const boot::BootSnapshot& snapshot
    ) {
        unsigned published = 0;

        for (unsigned i = 0; i < count(); ++i) {

            auto* m =
                device_memory_at(i);

            const auto* c =
                controller_at(i);

            if (!m || !c) {
                continue;
            }

            if (m->state == MemoryState::Published) {
                ++published;
                continue;
            }

            if (m->state != MemoryState::Prepared) {
                continue;
            }

            // Do not retry or reclaim these pages
            // on a publication failure.

            m->state =
                MemoryState::PublicationFailed;

            if (const char* error =
                    publish_one(snapshot, *c, *m)) {

                KLog(
                    LogLevel::Warn,
                    "xHCI %u: publication failed: %s; pages retained",
                    i,
                    error
                );

                continue;
            }

            m->state =
                MemoryState::Published;

            ++published;

            KLog(
                LogLevel::Ok,
                "xHCI %u: DCBAA, CMD and EVT published; halted",
                i
            );
        }

        KLog(
            published == count() && published
                ? LogLevel::Ok
                : LogLevel::Warn,

            "xHCI publication: %u/%u controllers ready to start",
            published,
            unsigned(count())
        );
    }

}