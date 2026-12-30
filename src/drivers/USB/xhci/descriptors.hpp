#pragma once

#include "device_memory.hpp"
#include "ports.hpp"

#include <lib/memory.hpp>

namespace drivers::usb::xhci {

	enum class DescriptorPhase : uint8_t {
		Header,
		Evaluate,
		Full,
		ConfigurationHeader,
		ConfigurationFull,
		Known,
		Failed
	};

	enum class DescriptorKind : uint8_t {
		Device = 1,
		Configuration = 2,
        SetConfiguration,
        SetProtocol
	};

    struct DescriptorRead {
		DescriptorKind kind = DescriptorKind::Device;
        uint64_t setup = 0;
        uint64_t data = 0;
        uint64_t status = 0;

        unsigned length = 0;
        unsigned actual = 0;

        bool short_seen = false;
    };

    enum class ReadResult : uint8_t {
        More,
        Done,
        Fault
    };

	inline bool enqueue_descriptor_read(
		memory::dma::Page& ep0,
		memory::dma::Page& buffer,
		unsigned& next,
		DescriptorKind kind,
		unsigned length,
		DescriptorRead& read
	) {
        if (!ep0.allocated()
            || !buffer.allocated()
            || !ep0.data()
            || !buffer.data()
            || !ep0.device_address()
            || !buffer.device_address()
            || ep0.device_address()
                == buffer.device_address()
            || !length
            || length > memory::physical::PAGE_SIZE
			|| (kind != DescriptorKind::Device
				&& kind != DescriptorKind::Configuration)
			|| (buffer.device_address() & 0xffffull)
				+ length > 0x10000ull
            || next > TRBS_PER_PAGE - 4) {
            return false;
        }

        auto* ring =
            static_cast<volatile Trb*>(ep0.data());

        if (trb_cycle(ring[next].control)
            || trb_cycle(ring[next + 1].control)
            || trb_cycle(ring[next + 2].control)) {
            return false;
        }

        memset(buffer.data(), 0, length);

        constexpr uint32_t ISP = 1u << 2;
        constexpr uint32_t IOC = 1u << 5;
        constexpr uint32_t IDT = 1u << 6;
        constexpr uint32_t DIR_IN = 1u << 16;
        constexpr uint32_t TRT_IN = 3u << 16;

		// bmRequestType = 0x80
		// bRequest      = 0x06
		// wValue        = descriptor kind << 8
		// wIndex        = 0
		// wLength       = length

		ring[next].parameter =
			0x0680ull
			| (uint64_t(kind) << 24)
			| (uint64_t(length) << 48);

        ring[next].status = 8;

        // DATA: device -> host.

        ring[next + 1].parameter =
            buffer.device_address();

        ring[next + 1].status = length;

        // STATUS: host -> device.

        ring[next + 2].parameter = 0;
        ring[next + 2].status = 0;

        // Remember the DMA addresses of all stages.

        read = {};

		read.kind = kind;

        read.setup =
            ep0.device_address()
            + next * sizeof(Trb);

        read.data =
            read.setup + sizeof(Trb);

        read.status =
            read.data + sizeof(Trb);

        read.length = length;
        read.actual = length;

        // Publish the remaining stages before
        // allowing the controller to consume Setup.

        asm volatile("mfence" ::: "memory");

        ring[next + 2].control =
            trb_type_bits(TrbType::StatusStage)
            | IOC
            | TRB_CYCLE;

        ring[next + 1].control =
            trb_type_bits(TrbType::DataStage)
            | DIR_IN
            | ISP
            | TRB_CYCLE;

        asm volatile("mfence" ::: "memory");

        ring[next].control =
            trb_type_bits(TrbType::SetupStage)
            | IDT
            | TRT_IN
            | TRB_CYCLE;

        next += 3;

        asm volatile("mfence" ::: "memory");

        return true;
    }

    // Zero-data host-to-device control request. Status is IN.
    inline bool enqueue_control_no_data(
        memory::dma::Page& ep0, unsigned& next,
        DescriptorKind kind, unsigned value, unsigned interface_number,
        DescriptorRead& read
    ) {
        if (!ep0.allocated() || !ep0.data() || !ep0.device_address()
            || next > TRBS_PER_PAGE - 3
            || (kind != DescriptorKind::SetConfiguration
                && kind != DescriptorKind::SetProtocol)
            || (kind == DescriptorKind::SetConfiguration
                && (!value || value > 255 || interface_number))
            || (kind == DescriptorKind::SetProtocol
                && (value || interface_number > 255))) {
            return false;
        }

        auto* ring = static_cast<volatile Trb*>(ep0.data());
        if (trb_cycle(ring[next].control)
            || trb_cycle(ring[next + 1].control)) {
            return false;
        }

        // SET_CONFIGURATION: 00 09 vv 00 00 00 00 00
        // SET_PROTOCOL(boot): 21 0b 00 00 ii 00 00 00
        ring[next].parameter =
            kind == DescriptorKind::SetConfiguration
                ? (0x0900ull | (uint64_t(value) << 16))
                : (0x0b21ull | (uint64_t(interface_number) << 32));
        ring[next].status = 8;
        ring[next + 1].parameter = 0;
        ring[next + 1].status = 0;

        read = {};
        read.kind = kind;
        read.setup = ep0.device_address() + next * sizeof(Trb);
        read.status = read.setup + sizeof(Trb);

        asm volatile("mfence" ::: "memory");
        ring[next + 1].control =
            trb_type_bits(TrbType::StatusStage)
            | (1u << 16) | (1u << 5) | TRB_CYCLE;
        asm volatile("mfence" ::: "memory");
        ring[next].control = trb_type_bits(TrbType::SetupStage)
                           | (1u << 6) | TRB_CYCLE;
        next += 2;
        asm volatile("mfence" ::: "memory");
        return true;
    }

    inline ReadResult accept_descriptor_event(
        DescriptorRead& read,
        unsigned slot,
        const Trb& event
    ) {
        if (!read.setup || !read.status
            || (!read.length
                && read.kind != DescriptorKind::SetConfiguration
                && read.kind != DescriptorKind::SetProtocol)
            || trb_type(event.control)
                != TrbType::TransferEvent
            || (event.control >> 24) != slot
            || ((event.control >> 16) & 31u) != 1
            || (event.control & (1u << 2))) {
            return ReadResult::Fault;
        }

        const unsigned cc =
            event.status >> 24;

        const unsigned remaining =
            event.status & 0xffffffu;

        // A short data packet is not the end of
        // the control transfer.

        if (read.length && read.data && event.parameter == read.data
            && cc == 13
            && remaining
            && remaining <= read.length
            && !read.short_seen) {

            read.actual =
                read.length - remaining;

            read.short_seen = true;

            return ReadResult::More;
        }

        // Only the Status Stage completion proves
        // the entire control transfer has finished.

        if (event.parameter == read.status
            && cc == 1
            && remaining == 0) {
            return ReadResult::Done;
        }

        return ReadResult::Fault;
    }

    inline bool full_speed_port(
        const SupportedProtocol& protocol,
        unsigned sid
    ) {
        if (protocol.major != 2) {
            return false;
        }

        if (!protocol.speed_id_count) {
            return sid == 1;
        }

        bool found = false;

        for (unsigned i = 0;
             i < protocol.speed_id_count;
             ++i) {

            const uint32_t psi =
                protocol.speed_ids[i];

            if ((psi & 15u) != sid) {
                continue;
            }

            uint64_t rate = psi >> 16;

            for (unsigned n = 0;
                 n < ((psi >> 4) & 3u);
                 ++n) {
                rate *= 1000;
            }

            if (rate != 12'000'000
                || ((psi >> 6) & 3u)) {
                return false;
            }

            found = true;
        }

        return found;
    }

    inline unsigned descriptor_packet_size(
        unsigned initial,
        bool full_speed,
        uint8_t field
    ) {
        // SuperSpeed encodes the size as an exponent.

        if (initial == 512) {
            return field == 9 ? 512 : 0;
        }

        // High-speed must use 64-byte EP0 packets.

        if (initial == 64) {
            return field == 64 ? 64 : 0;
        }

        if (initial != 8) {
            return 0;
        }

        if (field == 8) {
            return 8;
        }

        if (full_speed
            && (field == 16
                || field == 32
                || field == 64)) {
            return field;
        }

        return 0;
    }

    inline unsigned le16(const uint8_t* p) {
        return unsigned(p[0])
            | (unsigned(p[1]) << 8);
    }

    inline bool build_packet_size_context(
        const Controller& c,
        memory::dma::Page& input,
        unsigned packet
    ) {
        if ((c.context_bytes != 32
                && c.context_bytes != 64)
            || !input.allocated()
            || !input.data()
            || !input.device_address()
            || (packet != 16
                && packet != 32
                && packet != 64)) {
            return false;
        }

        memset(
            input.data(),
            0,
            memory::physical::PAGE_SIZE
        );

        auto* base =
            static_cast<uint8_t*>(input.data());

        // Input Control Context:
        // A1 = evaluate EP0.
        // All other fields are zero.

        reinterpret_cast<uint32_t*>(base)[1] =
            1u << 1;

        auto* ep =
            reinterpret_cast<uint32_t*>(
                base + 2 * c.context_bytes
            );

        ep[1] = uint32_t(packet) << 16;

        asm volatile("mfence" ::: "memory");

        return true;
    }

    inline bool verify_packet_size(
        const Controller& c,
        const memory::dma::Page& output,
        unsigned packet
    ) {
        if ((c.context_bytes != 32
                && c.context_bytes != 64)
            || !output.data()) {
            return false;
        }

        asm volatile("lfence" ::: "memory");

        auto* base =
            static_cast<volatile const uint8_t*>(
                output.data()
            );

        auto* ep =
            reinterpret_cast<volatile const uint32_t*>(
                base + c.context_bytes
            );

        return (ep[1] >> 16) == packet;
    }

}