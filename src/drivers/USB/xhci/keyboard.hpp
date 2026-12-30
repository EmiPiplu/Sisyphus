#pragma once

#include "device_memory.hpp"
#include "xhci.hpp"
#include "../configuration.hpp"
#include "../boot_keyboard.hpp"
#include <kernel/input/input.hpp>
#include <lib/memory.hpp>

namespace drivers::usb::xhci {

    enum class KeyboardPhase : uint8_t {
        None,
        Configure,
        SetConfiguration,
        SetProtocol,
        Ready
    };

    struct KeyboardEndpoint {
        unsigned interface_number = 0;
        unsigned address = 0;
        unsigned dci = 0;
        unsigned interval = 0;
    };

    // The current driver supports direct USB2 boot keyboards
    // with one 8-byte interrupt IN report per service interval.
    inline bool select_keyboard(
        const volatile uint8_t* data,
        const ConfigurationInfo& info,
        unsigned initial_ep0,
        bool full_speed,
        KeyboardEndpoint& out
    ) {
        out = {};

        const bool high_speed = initial_ep0 == 64;

        if (!data || !info.boot_keyboards
            || (!high_speed && initial_ep0 != 8)) {
            return false;
        }

        bool keyboard = false;
        unsigned interface_number = 0;
        uint32_t default_endpoints = 0;
        bool default_setting = false;

        // The configuration was validated before this call.
        // Additionally reject duplicate endpoint addresses across
        // simultaneously active alternate-zero interfaces.
        for (unsigned offset = CONFIG_HEADER_BYTES;
             offset < info.length;
             offset += data[offset]) {
            const auto* d = data + offset;

            if (d[1] == 4) {
                interface_number = d[2];
                default_setting = d[3] == 0;
                keyboard = boot_keyboard_interface(d);
            } else if (d[1] == 5 && default_setting) {
                const unsigned address = d[2];
                const unsigned dci =
                    2 * (address & 15u) + ((address >> 7) & 1u);
                const uint32_t bit = 1u << dci;
                if (default_endpoints & bit) {
                    out = {};
                    return false;
                }
                default_endpoints |= bit;

                if (out.dci || !keyboard || !(address & 0x80u)
                    || (d[3] & 3u) != 3
                    || descriptor_u16(d + 4) != BOOT_REPORT_BYTES
                    || !d[6]) {
                    continue;
                }

                unsigned interval = 0;
                if (high_speed) {
                    if (d[6] > 16) {
                        continue;
                    }
                    interval = d[6] - 1;
                } else {
                    // FS/LS bInterval in frames; xHCI interval is
                    // log2(microframes), rounded down.
                    if (!full_speed && d[6] < 10) {
                        continue;
                    }
                    unsigned microframes = unsigned(d[6]) * 8;
                    while (microframes > 1) {
                        microframes >>= 1;
                        ++interval;
                    }
                }

                out = {interface_number, address, dci, interval};
            }
        }

        return out.dci != 0;
    }

    struct Keyboard {
        memory::dma::Page ring;
        memory::dma::Page buffer;

        KeyboardEndpoint endpoint{};
        KeyboardPhase phase = KeyboardPhase::None;
        unsigned next = 0;
        bool cycle = true;
        uint64_t pending = 0;
        bool first_report = true;
        bool warned_short = false;

        // Retain the logical input ID for this root port across
        // reconnects. InputQueue currently has no unregister API.
        kernel::input::DeviceId device =
            kernel::input::INVALID_DEVICE;
        BootKeyboardReport report{};

        void submit_key(kernel::input::Key key, bool down) {
            if (device != kernel::input::INVALID_DEVICE) {
                kernel::input::queue().submit_key(
                    device, key,
                    down ? kernel::input::KeyAction::Press
                         : kernel::input::KeyAction::Release);
            }
        }

        void release_keys() {
            report.release([&](kernel::input::Key key, bool down) {
                submit_key(key, down);
            });
        }

        // Call only after Disable Slot completion (or before any
        // hardware has been given ownership of these pages).
        void clear_connection() {
            release_keys();
            endpoint = {};
            phase = KeyboardPhase::None;
            next = 0;
            cycle = true;
            pending = 0;
            first_report = true;
            warned_short = false;
        }
    };

    inline bool keyboard_page(const memory::dma::Page& p) {
        return p.allocated() && p.data() && p.device_address()
            && !(p.device_address() & (memory::physical::PAGE_SIZE - 1));
    }

    inline unsigned endpoint_state(
        const Controller& c,
        const memory::dma::Page& context,
        unsigned dci
    ) {
        if ((c.context_bytes != 32 && c.context_bytes != 64)
            || !context.data() || !dci || dci > 31) {
            return 0xff;
        }
        asm volatile("lfence" ::: "memory");
        auto* dw = reinterpret_cast<const volatile uint32_t*>(
            static_cast<const uint8_t*>(context.data())
            + dci * c.context_bytes);
        return dw[0] & 7u;
    }

    inline bool build_keyboard_context(
        const Controller& c, const memory::dma::Page& output,
        memory::dma::Page& input, Keyboard& k
    ) {
        const auto& ep = k.endpoint;
        if ((c.context_bytes != 32 && c.context_bytes != 64)
            || ep.dci < 3 || ep.dci > 31 || !(ep.dci & 1)
            || ep.interval > 15
            || !keyboard_page(output) || !keyboard_page(input)
            || !keyboard_page(k.ring) || !keyboard_page(k.buffer)
            || k.pending) {
            return false;
        }

        asm volatile("lfence" ::: "memory");
        const auto* old = static_cast<const volatile uint32_t*>(output.data());
        if ((old[3] >> 27) != 2 || (old[0] >> 27) != 1) {
            return false;
        }

        memset(input.data(), 0, memory::physical::PAGE_SIZE);
        memset(k.ring.data(), 0, memory::physical::PAGE_SIZE);
        memset(k.buffer.data(), 0, memory::physical::PAGE_SIZE);
        k.next = 0;
        k.cycle = true;

        auto* base = static_cast<uint8_t*>(input.data());
        auto* control = reinterpret_cast<uint32_t*>(base);
        auto* slot = reinterpret_cast<uint32_t*>(base + c.context_bytes);
        auto* ctx = reinterpret_cast<uint32_t*>(
            base + (ep.dci + 1) * c.context_bytes);

        // A0 + selected endpoint. A1 remains clear: EP0 is unchanged.
        control[1] = 1u | (1u << ep.dci);
        slot[0] = (old[0] & 0x07ffffffu) | (uint32_t(ep.dci) << 27);
        slot[1] = old[1];
        slot[2] = old[2];

        ctx[0] = uint32_t(ep.interval) << 16;
        ctx[1] = (3u << 1) | (7u << 3) | (BOOT_REPORT_BYTES << 16);
        const uint64_t dequeue = k.ring.device_address() | 1ull;
        ctx[2] = uint32_t(dequeue);
        ctx[3] = uint32_t(dequeue >> 32);
        ctx[4] = BOOT_REPORT_BYTES | (BOOT_REPORT_BYTES << 16);

        auto* ring = static_cast<Trb*>(k.ring.data());
        ring[COMMAND_LINK_INDEX] = {
            k.ring.device_address(), 0,
            trb_type_bits(TrbType::Link) | TRB_TOGGLE_CYCLE
        };

        asm volatile("mfence" ::: "memory");
        return true;
    }

    inline bool verify_keyboard_context(
        const Controller& c, const memory::dma::Page& output,
        const Keyboard& k, unsigned address
    ) {
        const auto& ep = k.endpoint;
        if ((c.context_bytes != 32 && c.context_bytes != 64)
            || !output.data() || ep.dci < 3 || ep.dci > 31) {
            return false;
        }

        asm volatile("lfence" ::: "memory");
        auto* slot = static_cast<const volatile uint32_t*>(output.data());
        auto* ctx = reinterpret_cast<const volatile uint32_t*>(
            static_cast<const uint8_t*>(output.data())
            + ep.dci * c.context_bytes);
        const uint64_t dequeue = uint64_t(ctx[2]) | (uint64_t(ctx[3]) << 32);
        return (slot[3] >> 27) == 3
            && (slot[3] & 0xffu) == address
            && (slot[0] >> 27) == ep.dci
            && (ctx[0] & 7u) == 1
            && ((ctx[0] >> 16) & 0xffu) == ep.interval
            && ((ctx[1] >> 3) & 7u) == 7
            && (ctx[1] >> 16) == BOOT_REPORT_BYTES
            && dequeue == (k.ring.device_address() | 1ull);
    }

    // Exactly one outstanding TD, one Normal TRB per report.
    // A NAK is not a timeout; the keyboard can remain idle forever.
    inline bool enqueue_keyboard_report(Keyboard& k) {
        if (k.phase != KeyboardPhase::Ready || k.pending
            || !keyboard_page(k.ring) || !keyboard_page(k.buffer)
            || k.next >= COMMAND_LINK_INDEX) {
            return false;
        }

        auto* ring = static_cast<volatile Trb*>(k.ring.data());
        auto& trb = ring[k.next];
        if (trb_cycle(trb.control) == k.cycle) {
            return false;
        }

        const uint32_t cycle = k.cycle ? TRB_CYCLE : 0;
        const bool wraps = k.next + 1 == COMMAND_LINK_INDEX;
        if (wraps) {
            auto& link = ring[COMMAND_LINK_INDEX];
            if (link.parameter != k.ring.device_address()
                || link.status != 0
                || (link.control & ~TRB_CYCLE)
                    != (trb_type_bits(TrbType::Link) | TRB_TOGGLE_CYCLE)
                || trb_cycle(link.control) == k.cycle) {
                return false;
            }
            link.control = trb_type_bits(TrbType::Link)
                         | TRB_TOGGLE_CYCLE | cycle;
        }

        trb.parameter = k.buffer.device_address();
        trb.status = BOOT_REPORT_BYTES;
        k.pending = k.ring.device_address() + k.next * sizeof(Trb);
        asm volatile("mfence" ::: "memory");
        trb.control = trb_type_bits(TrbType::Normal)
                    | (1u << 2)   // Interrupt on Short Packet
                    | (1u << 5)   // Interrupt on Completion
                    | cycle;

        if (wraps) {
            k.next = 0;
            k.cycle = !k.cycle;
        } else {
            ++k.next;
        }

        asm volatile("mfence" ::: "memory");
        return true;
    }

    inline bool keyboard_ring_pointer(const Keyboard& k, uint64_t ptr) {
        return ptr >= k.ring.device_address()
            && ptr - k.ring.device_address() < memory::physical::PAGE_SIZE
            && !(ptr & (sizeof(Trb) - 1));
    }

}
