#include "contexts.hpp"

#include <lib/memory.hpp>
#include <kernel/log/log.hpp>

namespace drivers::usb::xhci {

    namespace {

        namespace dma = memory::dma;

        constexpr unsigned PAGE_BYTES =
            memory::physical::PAGE_SIZE;

        static_assert(33 * 64 <= PAGE_BYTES);
        static_assert(32 * 64 <= PAGE_BYTES);

        bool valid_stride(const Controller& c) {
            return c.context_bytes == 32
                || c.context_bytes == 64;
        }

        bool valid_page(const dma::Page& page) {
            return page.allocated()
                && page.data()
                && page.device_address()
                && !(
                    page.device_address()
                    & (PAGE_BYTES - 1)
                );
        }

        uint64_t psi_rate(uint32_t psi) {
            uint64_t rate = psi >> 16;

            for (
                unsigned i = 0;
                i < ((psi >> 4) & 3u);
                ++i
            ) {
                rate *= 1000;
            }

            return rate;
        }

    }

    unsigned default_ep0_packet_size(
        const SupportedProtocol& protocol,
        unsigned speed_id
    ) {
        if (
            protocol.name != 0x20425355u
            || !speed_id
            || speed_id > 15
            || protocol.speed_id_count > 15
        ) {
            return 0;
        }

        // Default USB protocol speed ID mapping.
        if (protocol.speed_id_count == 0) {

            if (
                protocol.major == 2
                && protocol.minor == 0
            ) {
                if (speed_id == 1 || speed_id == 2) {
                    return 8;
                }

                if (speed_id == 3) {
                    return 64;
                }

            } else if (protocol.major == 3) {

                if (
                    (
                        protocol.minor == 0x00
                        && speed_id == 4
                    )
                    || (
                        protocol.minor == 0x10
                        && speed_id >= 4
                        && speed_id <= 5
                    )
                    || (
                        protocol.minor == 0x20
                        && speed_id >= 4
                        && speed_id <= 7
                    )
                ) {
                    return 512;
                }
            }

            return 0;
        }

        // Explicit protocol speed ID mapping.
        unsigned packet = 0;

        for (
            unsigned i = 0;
            i < protocol.speed_id_count;
            ++i
        ) {
            const uint32_t psi =
                protocol.speed_ids[i];

            if ((psi & 15u) != speed_id) {
                continue;
            }

            if (!(psi >> 16)) {
                return 0;
            }

            if (protocol.major == 3) {
                return 512;
            }

            if (
                protocol.major != 2
                || ((psi >> 6) & 3u)
            ) {
                return 0;
            }

            const uint64_t rate = psi_rate(psi);

            unsigned candidate = 0;

            if (
                rate == 1'500'000
                || rate == 12'000'000
            ) {
                candidate = 8;

            } else if (rate == 480'000'000) {

                candidate = 64;
            }

            if (
                !candidate
                || (packet && packet != candidate)
            ) {
                return 0;
            }

            packet = candidate;
        }

        return packet;
    }

    bool build_address_context(
        const Controller& c,
        unsigned port,
        unsigned speed_id,
        unsigned packet_size,
        dma::Page& input,
        dma::Page& ep0
    ) {
        if (
            !valid_stride(c)
            || !port
            || port > c.max_ports
            || !speed_id
            || speed_id > 15
            || (
                packet_size != 8
                && packet_size != 64
                && packet_size != 512
            )
            || !valid_page(input)
            || !valid_page(ep0)
            || input.device_address() ==
                ep0.device_address()
        ) {
            return false;
        }

        memset(input.data(), 0, PAGE_BYTES);
        memset(ep0.data(), 0, PAGE_BYTES);

        auto* base =
            static_cast<uint8_t*>(input.data());

        auto* control =
            reinterpret_cast<uint32_t*>(base);

        auto* slot =
            reinterpret_cast<uint32_t*>(
                base + c.context_bytes
            );

        auto* endpoint =
            reinterpret_cast<uint32_t*>(
                base + 2 * c.context_bytes
            );

        // Input Control Context.
        //
        // DWORD 0: Drop Context flags = 0.
        // DWORD 1: Add Context flags = A0 | A1.
        control[1] = 3;

        // Slot Context.
        //
        // Route String = 0 (direct root-port device).
        // Speed = negotiated protocol speed ID.
        // Context Entries = 1 (EP0 only).
        slot[0] =
              (uint32_t(speed_id) << 20)
            | (1u << 27);

        // Root Hub Port Number.
        slot[1] = uint32_t(port) << 16;

        // Endpoint Context.
        //
        // Error Count = 3.
        // Endpoint Type = Control (4).
        // Maximum Packet Size = speed-dependent.
        endpoint[1] =
              (3u << 1)
            | (4u << 3)
            | (uint32_t(packet_size) << 16);

        // Transfer Ring Dequeue Pointer.
        // DCS = 1.
        const uint64_t dequeue =
            ep0.device_address() | 1ull;

        endpoint[2] = uint32_t(dequeue);

        endpoint[3] = uint32_t(dequeue >> 32);

        // Average TRB Length for control endpoints.
        endpoint[4] = 8;

        // Empty transfer ring.
        //
        // Initial producer/consumer cycle = 1.
        // Every unused TRB starts with cycle = 0.
        auto* ring =
            static_cast<Trb*>(ep0.data());

        auto& link =
            ring[TRBS_PER_PAGE - 1];

        link.parameter =
            ep0.device_address();

        link.status = 0;

        link.control =
              trb_type_bits(TrbType::Link)
            | TRB_TOGGLE_CYCLE;

        asm volatile("mfence" ::: "memory");

        return true;
    }

    bool verify_address_context(
        const Controller& c,
        const dma::Page& output,
        const dma::Page& ep0,
        unsigned port,
        unsigned speed_id,
        unsigned packet_size,
        unsigned& usb_address
    ) {
        usb_address = 0;

        if (
            !valid_stride(c)
            || !valid_page(output)
            || !valid_page(ep0)
        ) {
            return false;
        }

        asm volatile("lfence" ::: "memory");

        auto* base =
            static_cast<volatile const uint8_t*>(
                output.data()
            );

        auto* slot =
            reinterpret_cast<
                volatile const uint32_t*
            >(base);

        auto* endpoint =
            reinterpret_cast<
                volatile const uint32_t*
            >(
                base + c.context_bytes
            );

        const uint32_t s0 = slot[0];
        const uint32_t s1 = slot[1];
        const uint32_t s3 = slot[3];

        const uint32_t e0 = endpoint[0];
        const uint32_t e1 = endpoint[1];

        const uint64_t dequeue =
              uint64_t(endpoint[2])
            | (uint64_t(endpoint[3]) << 32);

        const unsigned address =
            s3 & 0xffu;

        if (
            (s3 >> 27) != 2
            || !address
            || address > 127
            || ((s0 >> 20) & 15u) != speed_id
            || (s0 >> 27) != 1
            || ((s1 >> 16) & 0xffu) != port
            || (e0 & 7u) != 1
            || ((e1 >> 3) & 7u) != 4
            || (e1 >> 16) != packet_size
            || dequeue != (ep0.device_address() | 1ull)
        ) {
            kernel::KLog(
                kernel::LogLevel::Warn,
                "xHCI address context: S0=%08x S1=%08x S3=%08x",
                s0,
                s1,
                s3
            );

            kernel::KLog(
                kernel::LogLevel::Warn,
                "  EP0=%08x EP1=%08x TRDP=%016llx",
                e0,
                e1,
                (unsigned long long)dequeue
            );

            return false;
        }

        usb_address = address;

        return true;
    }

}