#include "slots.hpp"
#include "ring_io.hpp"
#include "contexts.hpp"
#include "descriptors.hpp"
#include "keyboard.hpp"
#include "../configuration.hpp"

#include <kernel/sync/spinlock.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <kernel/log/log.hpp>
#include <kernel/time/clocksource.hpp>
#include <lib/memory.hpp>

namespace drivers::usb::xhci {

    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        namespace time = kernel::time;
        namespace dma = memory::dma;

		constexpr bool VERBOSE_ENUMERATION = false;

		template<typename... Args>
		void enumeration_log(
			LogLevel level,
			const char* format,
			Args... args
		) {
			if constexpr (VERBOSE_ENUMERATION) {
				KLog(level, format, args...);
			}
		}

        constexpr unsigned LIMIT = 256;

        constexpr uint64_t COMMAND_TIMEOUT_NS =
            1'000'000'000ull;

        // Changes which may invalidate an existing
        // device connection or slot association.
        constexpr uint32_t INVALIDATE =
              (1u << 17)
            | (1u << 18)
            | (1u << 19)
            | (1u << 20)
            | (1u << 21)
            | (1u << 23);

		enum class Command : uint8_t {
			None,
			Enable,
			Address,
			Evaluate,
            Configure,
            StopKeyboard,
            ResetKeyboard,
            ResetControl,
			Disable
		};

        struct Pending {
			Command kind = Command::None;

			unsigned port = 0;
			unsigned slot = 0;

			unsigned speed_id = 0;
			unsigned packet_size = 0;

			bool cancelled = false;

			uint64_t since = 0;
		};

        struct PortSlot {
			dma::Page context;
			dma::Page input;
			dma::Page ep0;
			dma::Page configuration;
            Keyboard keyboard{};

			ConfigurationInfo configuration_info{};

			uint8_t configuration_header[
				CONFIG_HEADER_BYTES
			]{};

			unsigned slot = 0;
			unsigned slot_type = 0;

			bool wanted = false;
			bool retire = false;
			bool no_slots = false;
			bool blocked = false;

			unsigned speed_id = 0;
			unsigned packet_size = 0;

			unsigned address = 0;

			uint64_t addressed_since = 0;

			bool full_speed = false;

			DescriptorPhase descriptor_phase =
				DescriptorPhase::Header;

            bool ep0_halted = false;
            uint64_t retire_wait_since = 0;
			unsigned ep0_next = 0;
			unsigned descriptor_mps = 0;

			uint8_t descriptor[18]{};

			bool descriptor_valid = false;

			bool first_interface_known = false;
			uint8_t first_interface[3]{};
		};

        struct SlotService {
			bool ready = false;

			uint64_t doorbells[LIMIT]{};

			dma::Page descriptor_buffer;

			unsigned transfer_port = 0;
			uint64_t transfer_since = 0;

			DescriptorRead read{};

			Pending pending{};

			PortSlot ports[LIMIT]{};

			uint8_t owner[LIMIT]{};
		};

        static constinit SlotService
            services[MAX_CONTROLLERS]{};

        static bool attempted = false;

		constinit kernel::sync::SpinLock inventory_lock{};

		constinit DeviceInfo
			inventory[MAX_CONTROLLERS][LIMIT]{};

        void fence() {
            asm volatile("mfence" ::: "memory");
        }

        volatile uint64_t* dcbaa(DeviceMemory& m) {
            return static_cast<volatile uint64_t*>(
                m.dcbaa.data()
            );
        }

        bool prepare_one(
			const boot::BootSnapshot& snapshot,
			const Controller& c,
			DeviceMemory& m,
			SlotService& s
		) {
			if (!m.dma.ready()
				|| !m.dcbaa.data()
				|| !m.slots
				|| m.slots >= LIMIT
				|| !c.doorbell_offset
				|| (c.doorbell_offset & 3u)
				|| c.mmio_physical
					> UINT64_MAX - c.doorbell_offset) {
				return false;
			}

			const uint64_t physical =
				c.mmio_physical + c.doorbell_offset;

			if (physical > UINT64_MAX - 4ull * m.slots) {
				return false;
			}

			uint64_t mapped_physical = UINT64_MAX;
			uint64_t page = 0;

			for (unsigned id = 0; id <= m.slots; ++id) {
				const uint64_t reg =
					physical + 4ull * id;

				const uint64_t base =
					reg & ~0xfffull;

				if (base != mapped_physical) {
					if (!x86_64::paging::map_mmio_page(
							snapshot,
							base,
							page)) {
						return false;
					}

					mapped_physical = base;
				}

				s.doorbells[id] =
					page + (reg & 0xfffull);
			}

			if (!dma::allocate_page(
					s.descriptor_buffer,
					m.dma)) {
				return false;
			}

			for (unsigned id = 1; id <= m.slots; ++id) {
				if (dcbaa(m)[id] != 0) {
					return false;
				}
			}

			for (unsigned p = 1; p <= c.max_ports; ++p) {
				auto& port = s.ports[p];

				if (!dma::allocate_page(port.context, m.dma)
					|| !dma::allocate_page(port.input, m.dma)
					|| !dma::allocate_page(port.ep0, m.dma)
					|| !dma::allocate_page(port.configuration, m.dma)
                    || !dma::allocate_page(port.keyboard.ring, m.dma)
                    || !dma::allocate_page(port.keyboard.buffer, m.dma)) {
					return false;
				}
			}

			s.ready = true;

			return true;
		}

        const char* submit(
			unsigned index,
			DeviceMemory& m,
			SlotService& s,
			Command kind,
			unsigned p
		) {
			auto& port = s.ports[p];

			Trb trb{};

			if (kind == Command::Enable) {
				trb.control =
					trb_type_bits(TrbType::EnableSlot)
					| (uint32_t(port.slot_type) << 16);

			} else if (kind == Command::Address) {
				trb.parameter =
					port.input.device_address();

				trb.control =
					trb_type_bits(TrbType::AddressDevice)
					| (uint32_t(port.slot) << 24);

			} else if (kind == Command::Evaluate) {
				trb.parameter =
					port.input.device_address();

				trb.control =
					trb_type_bits(TrbType::EvaluateContext)
					| (uint32_t(port.slot) << 24);

			} else if (kind == Command::Configure) {
                trb.parameter = port.input.device_address();
                trb.control = trb_type_bits(TrbType::ConfigureEndpoint)
                            | (uint32_t(port.slot) << 24);

            } else if (kind == Command::StopKeyboard
                       || kind == Command::ResetKeyboard
                       || kind == Command::ResetControl) {
                trb.control = trb_type_bits(
                    kind == Command::StopKeyboard
                        ? TrbType::StopEndpoint
                        : TrbType::ResetEndpoint)
                    | (uint32_t(kind == Command::ResetControl
                        ? 1u : port.keyboard.endpoint.dci) << 16)
                    | (uint32_t(port.slot) << 24);

            } else if (kind == Command::Disable) {
				trb.control =
					trb_type_bits(TrbType::DisableSlot)
					| (uint32_t(port.slot) << 24);

			} else {
				return "invalid slot command";
			}

			uint64_t address = 0;

			if (!enqueue_command(m.rings, trb, address)) {
				return "slot command enqueue failed";
			}

			s.pending.kind = kind;
			s.pending.port = p;
			s.pending.slot = port.slot;
			s.pending.speed_id = port.speed_id;

			s.pending.packet_size =
				kind == Command::Evaluate
					? port.descriptor_mps
					: port.packet_size;

			s.pending.cancelled = false;
			s.pending.since = time::monotonic_ns();

			fence();

			*reinterpret_cast<volatile uint32_t*>(
				s.doorbells[0]
			) = 0;

			enumeration_log(LogLevel::Debug,
				"xHCI %u P%u: %s submitted TRB=%016llx",
				index,
				p,
				kind == Command::Enable
					? "Enable Slot"
					: kind == Command::Address
						? "Address Device"
						: kind == Command::Evaluate
							? "Evaluate Context"
                            : kind == Command::Configure
                                ? "Configure Endpoint"
                                : kind == Command::StopKeyboard
                                    ? "Stop Endpoint"
                                    : (kind == Command::ResetKeyboard
                                        || kind == Command::ResetControl)
                                        ? "Reset Endpoint"
                                        : "Disable Slot",
				(unsigned long long)address);

			return nullptr;
		}

	}

    void prepare_slot_service(
        const boot::BootSnapshot& snapshot
    ) {
        if (attempted) {
            return;
        }

        attempted = true;

        for (
            unsigned i = 0;
            i < count();
            ++i
        ) {
            const auto* c = controller_at(i);
            auto* m = device_memory_at(i);

            if (
                !c
                || !m
                || m->state != MemoryState::Published
            ) {
                continue;
            }

            auto& s = services[i];

            if (
                !prepare_one(
                    snapshot,
                    *c,
                    *m,
                    s
                )
            ) {
                bool reclaimed =
					dma::release_page(s.descriptor_buffer);

                for (
                    unsigned p = 1;
                    p <= c->max_ports;
                    ++p
                ) {
                    reclaimed &= dma::release_page(
						s.ports[p].ep0
					);

					reclaimed &= dma::release_page(
						s.ports[p].input
					);

					reclaimed &= dma::release_page(
						s.ports[p].context
					);
					reclaimed &= dma::release_page(
						s.ports[p].configuration
					);
                    reclaimed &= dma::release_page(s.ports[p].keyboard.ring);
                    reclaimed &= dma::release_page(s.ports[p].keyboard.buffer);
                }

                KLog(
                    LogLevel::Warn,
                    "xHCI %u: slot service unavailable; cleanup=%s",
                    i,
                    reclaimed ? "OK" : "INCOMPLETE"
                );

                continue;
            }

			KLog(
				LogLevel::Ok,
				"xHCI %u: DB0 mapped; %u root-port DMA pages reserved",
				i,
				6u * unsigned(c->max_ports)
			);
        }
    }


	void publish_device_inventory(
		unsigned index,
		const Controller& c
	) {
		if (index >= MAX_CONTROLLERS) {
			return;
		}

		const auto& s = services[index];

		DeviceInfo next[LIMIT]{};

		if (s.ready) {
			for (unsigned p = 1; p <= c.max_ports; ++p) {
				const auto& port = s.ports[p];

				if (!port.slot
					|| !port.address
					|| !port.descriptor_valid
					|| port.retire
					|| port.blocked) {

					continue;
				}

				auto& info = next[p];

				info.present = true;

				info.vendor_id = uint16_t(
					descriptor_u16(port.descriptor + 8)
				);

				info.product_id = uint16_t(
					descriptor_u16(port.descriptor + 10)
				);

				info.bcd_usb = uint16_t(
					descriptor_u16(port.descriptor + 2)
				);

				info.slot = uint8_t(port.slot);
				info.address = uint8_t(port.address);
				info.speed_id = uint8_t(port.speed_id);

				info.class_code = port.descriptor[4];
				info.subclass = port.descriptor[5];
				info.protocol = port.descriptor[6];

				info.configuration_known =
					port.descriptor_phase ==
						DescriptorPhase::Known;

				if (info.configuration_known) {
					info.interfaces = uint8_t(
						port.configuration_info.interfaces
					);

					info.first_interface_known =
						port.first_interface_known;

					if (info.first_interface_known) {
						info.interface_class =
							port.first_interface[0];

						info.interface_subclass =
							port.first_interface[1];

						info.interface_protocol =
							port.first_interface[2];
					}
				}

				info.keyboard_online =
					port.keyboard.phase ==
						KeyboardPhase::Ready;
			}
		}

		kernel::sync::IrqSpinGuard guard(inventory_lock);

		for (unsigned p = 1; p < LIMIT; ++p) {
			inventory[index][p] = next[p];
		}
	}

	bool device_info_at(
		unsigned index,
		unsigned port,
		DeviceInfo& out
	) {
		if (index >= MAX_CONTROLLERS
			|| !port
			|| port >= LIMIT) {

			return false;
		}

		kernel::sync::IrqSpinGuard guard(inventory_lock);

		out = inventory[index][port];

		return out.present;
	}

    void observe_slot_port(
		unsigned index,
		unsigned port,
		const SupportedProtocol& protocol,
		const PortStatus& status,
		bool usb2_ready
	) {
		auto& s = services[index];

		if (!s.ready) {
			return;
		}

		auto& p = s.ports[port];

		const bool live =
			status.connected()
			&& status.powered()
			&& status.enabled()
			&& !status.resetting()
			&& !status.overcurrent()
			&& !status.cold_attach()
			&& status.speed_id() != 0
			&& (
				protocol.major == 3
				|| (
					protocol.major == 2
					&& usb2_ready
				)
			);

		const unsigned speed =
			status.speed_id();

		const unsigned packet =
			default_ep0_packet_size(
				protocol,
				speed
			);

		const bool new_connection =
			!status.connected()
			|| !status.powered()
			|| (status.changes() & (1u << 17));

		const bool changed =
			(status.changes() & INVALIDATE) != 0
			|| (
				p.speed_id
				&& p.speed_id != speed
			);

		const bool pending_address =
			s.pending.kind == Command::Address
			&& s.pending.port == port;

		if (new_connection) {
			p.blocked = false;
		}

		if (!live || changed || !packet) {

			// Block a newly invalidated addressed identity,
			// not subsequent observations while retiring.
			if (
				!new_connection
				&& !p.retire
				&& (p.address || pending_address)
			) {
				p.blocked = true;
			}

			if (p.slot) {
				p.retire = true;
                p.keyboard.release_keys();
			}

			if (
				s.pending.port == port
				&& (
					s.pending.kind == Command::Enable
					|| pending_address
				)
			) {
				s.pending.cancelled = true;
			}

			p.no_slots = false;
		}

		if (live && !packet && !p.blocked) {

			KLog(
				LogLevel::Warn,
				"xHCI %u P%u: unsupported EP0 speed SID=%u",
				index,
				port,
				speed
			);

			p.blocked = true;
		}

		p.wanted =
			live
			&& !changed
			&& packet
			&& !p.blocked
			&& status.link_state() == 0;

		p.slot_type = protocol.slot_type;

		p.speed_id = speed;

		p.packet_size = packet;

		p.full_speed =
			packet == 8
			&& full_speed_port(protocol, speed);
	}

    const char* service_slot_commands(
        unsigned index,
        const Controller& c,
        DeviceMemory& m
    ) {
        auto& s = services[index];

        if (!s.ready) {
            return nullptr;
        }

        if (!time::healthy()) {
            return "slot command clock unhealthy";
        }

        // Interrupt IN requests live independently of enumeration.
        // Refill an empty keyboard ring even when an EP0 or command
        // request for a different slot is outstanding.
        for (unsigned p = 1; p <= c.max_ports; ++p) {
            auto& port = s.ports[p];
            auto& k = port.keyboard;
            if (k.phase != KeyboardPhase::Ready || k.pending
                || !port.wanted || port.retire || port.blocked) {
                continue;
            }

            if (!port.slot || port.slot > m.slots
                || s.owner[port.slot] != p
                || dcbaa(m)[port.slot] != port.context.device_address()
                || !s.doorbells[port.slot]
                || !enqueue_keyboard_report(k)) {
                return "keyboard transfer enqueue failed";
            }

            *reinterpret_cast<volatile uint32_t*>(s.doorbells[port.slot])
                = k.endpoint.dci;
        }

		if (s.transfer_port) {
			if (s.pending.kind != Command::None
				|| m.rings.pending_command) {
				return "simultaneous command and descriptor transfer";
			}

			if (time::monotonic_ns() - s.transfer_since
				>= COMMAND_TIMEOUT_NS) {

				KLog(LogLevel::Warn,
					"xHCI %u P%u: descriptor transfer timeout",
					index,
					s.transfer_port);

				return "descriptor transfer timeout";
			}

			return nullptr;
		}

        // Only one outstanding command per controller.
        if (s.pending.kind != Command::None) {

            if (!m.rings.pending_command) {
                return "slot command tracking lost";
            }

            if (
                time::monotonic_ns() - s.pending.since
                >= COMMAND_TIMEOUT_NS
            ) {
                KLog(
                    LogLevel::Warn,
                    "xHCI %u P%u: slot command timeout",
                    index,
                    s.pending.port
                );

                return "slot command timeout";
            }

            return nullptr;
        }

        if (m.rings.pending_command) {
            return "unowned pending command";
        }

        // Retire old device identities before
        // allocating any new slots.
        for (
            unsigned p = 1;
            p <= c.max_ports;
            ++p
        ) {
            auto& port = s.ports[p];

            if (port.slot && port.retire) {

                if (
                    port.slot > m.slots
                    || s.owner[port.slot] != p
                    || dcbaa(m)[port.slot] !=
                        port.context.device_address()
                ) {
                    return "invalid slot ownership";
                }

                auto& k = port.keyboard;
                k.release_keys();

                if (port.ep0_halted) {
                    if (endpoint_state(c, port.context, 1) != 2) {
                        return "EP0 retirement state invalid";
                    }
                    return submit(index, m, s, Command::ResetControl, p);
                }

                if (k.endpoint.dci) {
                    const unsigned state = endpoint_state(
                        c, port.context, k.endpoint.dci);

                    // Never Disable Slot while a keyboard TD is in flight.
                    // A Stop completion proves that the xHC has relinquished
                    // its transfer ring. Halted endpoints are reset before
                    // retirement (no new transfers are submitted).
                    if (state == 1 && k.pending) {
                        return submit(index, m, s, Command::StopKeyboard, p);
                    }
                    if (state == 2 && k.pending) {
                        // The hardware state may have changed after
                        // drain_events(); wait for the terminal event.
                        const uint64_t now = time::monotonic_ns();
                        if (!port.retire_wait_since) {
                            port.retire_wait_since = now;
                        }
                        if (now - port.retire_wait_since >= COMMAND_TIMEOUT_NS) {
                            return "keyboard retirement event timeout";
                        }
                        return nullptr;
                    }
                    if (state == 2 && !k.pending) {
                        return submit(index, m, s, Command::ResetKeyboard, p);
                    }
                    if (k.pending || (state != 0 && state != 1 && state != 3)) {
                        return "keyboard retirement endpoint state invalid";
                    }
                }

                return submit(
                    index,
                    m,
                    s,
                    Command::Disable,
                    p
                );
            }
        }

		// Address an enabled slot before allocating another.
		for (
			unsigned p = 1;
			p <= c.max_ports;
			++p
		) {
			auto& port = s.ports[p];

			if (
				port.slot
				&& !port.address
				&& port.wanted
				&& !port.blocked
			) {
				if (
					port.slot > m.slots
					|| s.owner[port.slot] != p
					|| dcbaa(m)[port.slot] !=
						port.context.device_address()
				) {
					return "invalid address slot ownership";
				}

				PortStatus fresh{};

				if (!read_port_status(c, p, fresh)) {
					return "pre-address port read failed";
				}

				if (
					fresh.changes()
					|| !fresh.connected()
					|| !fresh.enabled()
					|| !fresh.powered()
					|| fresh.resetting()
					|| fresh.overcurrent()
					|| fresh.cold_attach()
					|| fresh.link_state() != 0
					|| fresh.speed_id() != port.speed_id
				) {
					// Let the next port scan handle changes.
					return nullptr;
				}

				if (
					!build_address_context(
						c,
						p,
						port.speed_id,
						port.packet_size,
						port.input,
						port.ep0
					)
				) {
					return "address context construction failed";
				}

				return submit(
					index,
					m,
					s,
					Command::Address,
					p
				);
			}
		}

		for (unsigned p = 1; p <= c.max_ports; ++p) {
			auto& port = s.ports[p];

			if (!port.slot
				|| !port.address
				|| !port.wanted
				|| port.retire
				|| port.blocked
				|| port.descriptor_phase
					== DescriptorPhase::Known
				|| port.descriptor_phase
					== DescriptorPhase::Failed
				|| time::monotonic_ns()
					- port.addressed_since < 2'000'000ull) {
				continue;
			}

			if (port.slot > m.slots
				|| s.owner[port.slot] != p
				|| dcbaa(m)[port.slot]
					!= port.context.device_address()) {
				return "invalid descriptor slot ownership";
			}

			PortStatus fresh{};

			if (!read_port_status(c, p, fresh)) {
				return "pre-descriptor port read failed";
			}

			if (fresh.changes()
				|| !fresh.connected()
				|| !fresh.enabled()
				|| !fresh.powered()
				|| fresh.resetting()
				|| fresh.overcurrent()
				|| fresh.cold_attach()
				|| fresh.link_state() != 0
				|| fresh.speed_id() != port.speed_id) {
				return nullptr;
			}

			if (port.descriptor_phase
				== DescriptorPhase::Evaluate) {

				if (!build_packet_size_context(
						c,
						port.input,
						port.descriptor_mps)) {
					return "Evaluate Context construction failed";
				}

				return submit(
					index,
					m,
					s,
					Command::Evaluate,
					p
				);
			}

			DescriptorKind kind = DescriptorKind::Device;

			unsigned length = 0;

			dma::Page* buffer = &s.descriptor_buffer;

			switch (port.descriptor_phase) {

			case DescriptorPhase::Header:
				length = 8;
				break;

			case DescriptorPhase::Full:
				length = 18;
				break;

			case DescriptorPhase::ConfigurationHeader:
				kind = DescriptorKind::Configuration;
				length = CONFIG_HEADER_BYTES;
				break;

			case DescriptorPhase::ConfigurationFull:
				kind = DescriptorKind::Configuration;
				length = port.configuration_info.length;
				buffer = &port.configuration;
				break;

			default:
				return "unexpected descriptor phase";
			}

			if (!s.doorbells[port.slot]
				|| !enqueue_descriptor_read(
					port.ep0,
					*buffer,
					port.ep0_next,
					kind,
					length,
					s.read)) {
				return "descriptor enqueue failed";
			}

			s.transfer_port = p;

			s.transfer_since =
				time::monotonic_ns();

			fence();

			*reinterpret_cast<volatile uint32_t*>(
				s.doorbells[port.slot]
			) = 1;

			enumeration_log(LogLevel::Debug,
				"xHCI %u P%u: GET_DESCRIPTOR(%s,%u) slot=%u",
				index,
				p,
				kind == DescriptorKind::Device
					? "Device"
					: "Configuration",
				length,
				port.slot);

			return nullptr;
		}

        // Bind only inspected USB2 boot keyboard interfaces. The
        // other interfaces are not used by our driver at this stage.
        for (unsigned p = 1; p <= c.max_ports; ++p) {
            auto& port = s.ports[p];
            auto& k = port.keyboard;
            if (!port.slot || !port.address || !port.wanted
                || port.retire || port.blocked
                || port.descriptor_phase != DescriptorPhase::Known
                || k.phase == KeyboardPhase::None
                || k.phase == KeyboardPhase::Ready) {
                continue;
            }

            if (port.slot > m.slots || s.owner[port.slot] != p
                || dcbaa(m)[port.slot] != port.context.device_address()) {
                return "keyboard configuration slot ownership mismatch";
            }

            PortStatus fresh{};
            if (!read_port_status(c, p, fresh)) {
                return "pre-keyboard port read failed";
            }
            if (fresh.changes() || !fresh.connected() || !fresh.enabled()
                || !fresh.powered() || fresh.resetting() || fresh.overcurrent()
                || fresh.cold_attach() || fresh.link_state() != 0
                || fresh.speed_id() != port.speed_id) {
                continue;
            }

            if (k.phase == KeyboardPhase::Configure) {
                if (!build_keyboard_context(c, port.context, port.input, k)) {
                    return "keyboard context construction failed";
                }
                return submit(index, m, s, Command::Configure, p);
            }

            const bool configure = k.phase == KeyboardPhase::SetConfiguration;
            const auto kind = configure
                ? DescriptorKind::SetConfiguration
                : DescriptorKind::SetProtocol;

            if (!s.doorbells[port.slot]
                || !enqueue_control_no_data(
                    port.ep0, port.ep0_next, kind,
                    configure ? port.configuration_info.value : 0,
                    configure ? 0 : k.endpoint.interface_number,
                    s.read)) {
                return "keyboard control request enqueue failed";
            }

            s.transfer_port = p;
            s.transfer_since = time::monotonic_ns();
            fence();
            *reinterpret_cast<volatile uint32_t*>(s.doorbells[port.slot]) = 1;
            return nullptr;
        }

        unsigned used = 0;

        for (
            unsigned id = 1;
            id <= m.slots;
            ++id
        ) {
            used += s.owner[id] != 0;
        }

        if (used == m.slots) {
            return nullptr;
        }

        // Find a ready root port without a slot.
        for (
            unsigned p = 1;
            p <= c.max_ports;
            ++p
        ) {
            auto& port = s.ports[p];

            if (
				port.wanted
				&& !port.slot
				&& !port.no_slots
				&& !port.blocked
			) {
                if (
                    port.slot_type > 31
                    || !port.context.allocated()
                    || !port.context.device_address()
                ) {
                    return "invalid context or slot type";
                }

                return submit(
                    index,
                    m,
                    s,
                    Command::Enable,
                    p
                );
            }
        }

        return nullptr;
    }

	namespace {

		const char* endpoint_type(unsigned attributes) {
			switch (attributes & 3u) {
			case 0:
				return "Control";

			case 1:
				return "Isoch";

			case 2:
				return "Bulk";

			default:
				return "Interrupt";
			}
		}

		void report_configuration(
			unsigned index,
			unsigned p,
			const PortSlot& port
		) {
			const auto& info =
				port.configuration_info;

			auto* data =
				static_cast<const volatile uint8_t*>(
					port.configuration.data()
				);
			
			if constexpr (!VERBOSE_ENUMERATION) {
				KLog(LogLevel::Ok,
					"USB C%u P%u: %04x:%04x addr=%u cfg=%u if=%u EPs=%u bootkbd=%u",
					index,
					p,
					le16(port.descriptor + 8),
					le16(port.descriptor + 10),
					port.address,
					info.value,
					info.interfaces,
					info.endpoints,
					info.boot_keyboards);

				bool keyboard = false;
				unsigned interface_number = 0;

				for (unsigned offset = CONFIG_HEADER_BYTES;
					offset < info.length;
					offset += data[offset]) {

					const auto* d = data + offset;

					if (d[1] == 4) {
						interface_number = d[2];

						keyboard =
							boot_keyboard_interface(d);

					} else if (d[1] == 5 && keyboard) {
						const bool input =
							(d[2] & 0x80u) != 0;

						const bool interrupt =
							(d[3] & 3u) == 3;

						if (input && interrupt) {
							KLog(LogLevel::Info,
								"  Keyboard I%u EP=%02x MPS=%u interval=%u",
								interface_number,
								unsigned(d[2]),
								descriptor_u16(d + 4) & 0x7ffu,
								unsigned(d[6]));
						}
					}
				}

				return;
			}

			KLog(LogLevel::Ok,
				"xHCI %u P%u: config=%u bytes=%u interfaces=%u settings=%u EPs=%u power=%u mA",
				index,
				p,
				info.value,
				info.length,
				info.interfaces,
				info.settings,
				info.endpoints,
				info.max_power
					* (port.packet_size == 512 ? 8u : 2u));

			unsigned interface_class = 0;
			unsigned interface_number = 0;
			unsigned alternate = 0;

			// The complete descriptor block has
			// already passed validation.

			for (unsigned offset = CONFIG_HEADER_BYTES;
				offset < info.length;
				offset += data[offset]) {

				const auto* d = data + offset;

				switch (d[1]) {

				case 4:
					interface_number = d[2];
					alternate = d[3];
					interface_class = d[5];

					KLog(LogLevel::Info,
						"  I%u alt=%u class=%02x/%02x/%02x EPs=%u%s",
						interface_number,
						alternate,
						unsigned(d[5]),
						unsigned(d[6]),
						unsigned(d[7]),
						unsigned(d[4]),
						boot_keyboard_interface(d)
							? " BOOT KEYBOARD"
							: "");

					break;

				case 5: {
					const unsigned mps =
						descriptor_u16(d + 4);

					KLog(LogLevel::Info,
						"    EP=%02x %s %s MPS=%u raw=%04x interval=%u",
						unsigned(d[2]),
						d[2] & 0x80u ? "IN" : "OUT",
						endpoint_type(d[3]),
						mps & 0x7ffu,
						mps,
						unsigned(d[6]));

					break;
				}

				case 0x0b:
					KLog(LogLevel::Info,
						"  IAD first=%u count=%u class=%02x/%02x/%02x",
						unsigned(d[2]),
						unsigned(d[3]),
						unsigned(d[4]),
						unsigned(d[5]),
						unsigned(d[6]));

					break;

				case 0x21:
					if (interface_class == 3) {
						for (unsigned i = 0;
							i < d[5];
							++i) {

							const auto* entry =
								d + 6 + 3 * i;

							KLog(LogLevel::Info,
								"    HID %04x descriptor=%02x length=%u",
								descriptor_u16(d + 2),
								unsigned(entry[0]),
								descriptor_u16(entry + 1));
						}
					}

					break;

				case 0x30:
					KLog(LogLevel::Info,
						"    SS companion burst=%u attr=%02x bytes/interval=%u",
						unsigned(d[2]),
						unsigned(d[3]),
						descriptor_u16(d + 4));

					break;

				default:
					break;
				}
			}

			KLog(LogLevel::Ok,
				"xHCI %u P%u: configuration inspected; boot keyboard interfaces=%u (unconfigured)",
				index,
				p,
				info.boot_keyboards);
		}

		const char* finish_configuration(
			unsigned index,
			unsigned p,
			SlotService& s,
			PortSlot& port,
			unsigned actual,
			unsigned length
		) {
			auto reject =
				[&](const char* reason) -> const char* {

				port.descriptor_phase =
					DescriptorPhase::Failed;

				port.configuration_info = {};

				KLog(LogLevel::Warn,
					"USB C%u P%u: %04x:%04x configuration skipped: %s",
					index,
					p,
					le16(port.descriptor + 8),
					le16(port.descriptor + 10),
					reason);

				return nullptr;
			};

			if (actual != length) {
				return reject("short configuration read");
			}

			ConfigurationInfo info{};

			if (port.descriptor_phase
				== DescriptorPhase::ConfigurationHeader) {

				auto* data =
					static_cast<const volatile uint8_t*>(
						s.descriptor_buffer.data()
					);

				if (length != CONFIG_HEADER_BYTES
					|| !read_configuration_header(
						data,
						length,
						info)) {
					return reject("invalid configuration header");
				}

				if (info.length
					> memory::physical::PAGE_SIZE) {
					return reject(
						"configuration exceeds one DMA page"
					);
				}

				for (unsigned i = 0;
					i < CONFIG_HEADER_BYTES;
					++i) {

					port.configuration_header[i] =
						data[i];
				}

				port.configuration_info = info;

				port.descriptor_phase =
					DescriptorPhase::ConfigurationFull;

				enumeration_log(LogLevel::Debug,
					"xHCI %u P%u: configuration header value=%u total=%u",
					index,
					p,
					info.value,
					info.length);

				return nullptr;
			}

			if (port.descriptor_phase
					!= DescriptorPhase::ConfigurationFull
				|| length != port.configuration_info.length
				|| length < CONFIG_HEADER_BYTES
				|| length > memory::physical::PAGE_SIZE) {
				return "configuration completion tracking mismatch";
			}

			auto* data =
				static_cast<const volatile uint8_t*>(
					port.configuration.data()
				);

			for (unsigned i = 0;
				i < CONFIG_HEADER_BYTES;
				++i) {

				if (data[i] != port.configuration_header[i]) {
					return reject(
						"configuration header changed"
					);
				}
			}

			if (const char* error =
					validate_configuration(
						data,
						length,
						info)) {
				return reject(error);
			}

			port.configuration_info = info;

			// The complete configuration descriptor block
			// has already passed validation.

			port.first_interface_known = false;

			for (unsigned offset = CONFIG_HEADER_BYTES;
				offset < length;
				offset += data[offset]) {

				const auto* d = data + offset;

				// Interface descriptor, alternate setting zero.
				if (d[1] == 4 && d[3] == 0) {
					port.first_interface[0] = d[5];
					port.first_interface[1] = d[6];
					port.first_interface[2] = d[7];

					port.first_interface_known = true;

					break;
				}
			}

			port.descriptor_phase = DescriptorPhase::Known;

			report_configuration(index, p, port);

            if (select_keyboard(
                    data, info, port.packet_size, port.full_speed,
                    port.keyboard.endpoint)) {
                port.keyboard.phase = KeyboardPhase::Configure;
            }

			return nullptr;
		}

	}

	const char* complete_descriptor_transfer(
		unsigned index,
		const Controller& c,
		DeviceMemory& m,
		const Trb& event
	) {
		auto& s = services[index];

		const unsigned p = s.transfer_port;

		if (!s.ready
			|| !p
			|| p > c.max_ports) {
			return "unexpected EP0 transfer event";
		}

		auto& port = s.ports[p];

		if (!port.slot
			|| port.slot > m.slots
			|| s.owner[port.slot] != p
			|| dcbaa(m)[port.slot]
				!= port.context.device_address()) {
			return "descriptor completion slot ownership mismatch";
		}

		const auto result =
			accept_descriptor_event(
				s.read,
				port.slot,
				event
			);

		if (result == ReadResult::More) {
			return nullptr;
		}

		if (result == ReadResult::Fault) {
			KLog(LogLevel::Warn,
				"xHCI %u P%u: EP0 transfer event CC=%u residual=%u TRB=%016llx",
				index,
				p,
				event.status >> 24,
				event.status & 0xffffffu,
				(unsigned long long)event.parameter);

            // Only recover a recognised terminal USB error on the
            // exact in-flight EP0 TD. Do not treat arbitrary events
            // or a timeout as proof that DMA has stopped.
            const unsigned cc = event.status >> 24;
            if ((cc == 4 || cc == 6)
                && !(event.control & (1u << 2))
                && (event.control >> 24) == port.slot
                && ((event.control >> 16) & 31u) == 1
                && (event.parameter == s.read.setup
                    || (s.read.data && event.parameter == s.read.data)
                    || event.parameter == s.read.status)
                && endpoint_state(c, port.context, 1) == 2) {
                s.transfer_port = 0;
                s.read = {};
                port.ep0_halted = true;
                port.blocked = true;
                port.retire = true;
                return nullptr;
            }

			return "EP0 transfer failed";
		}

		const DescriptorKind kind = s.read.kind;

		const unsigned actual = s.read.actual;
		const unsigned length = s.read.length;

		s.transfer_port = 0;
		s.read = {};

		if (port.retire || !port.wanted) {
			port.retire = true;
			return nullptr;
		}

		asm volatile("lfence" ::: "memory");

        if (kind == DescriptorKind::SetConfiguration
            || kind == DescriptorKind::SetProtocol) {
            auto& k = port.keyboard;

            if (length || actual) {
                return "unexpected keyboard control data";
            }

            if (kind == DescriptorKind::SetConfiguration) {
                if (k.phase != KeyboardPhase::SetConfiguration) {
                    return "SET_CONFIGURATION phase mismatch";
                }
                k.phase = KeyboardPhase::SetProtocol;
                KLog(LogLevel::Ok,
                    "USB C%u P%u: configuration %u selected",
                    index, p, port.configuration_info.value);
            } else {
                if (k.phase != KeyboardPhase::SetProtocol) {
                    return "SET_PROTOCOL phase mismatch";
                }

                if (k.device == kernel::input::INVALID_DEVICE) {
                    k.device = kernel::input::queue().register_keyboard();
                }

                if (k.device == kernel::input::INVALID_DEVICE) {
                    port.blocked = true;
                    port.retire = true;
                    KLog(LogLevel::Warn,
                        "USB C%u P%u: input device limit reached",
                        index, p);
                    return nullptr;
                }

                k.phase = KeyboardPhase::Ready;
                KLog(LogLevel::Ok,
                    "USB C%u P%u: keyboard online I%u EP=%02x DCI=%u input=%u",
                    index, p, k.endpoint.interface_number,
                    k.endpoint.address, k.endpoint.dci, unsigned(k.device));
            }
            return nullptr;
        }

		if (kind == DescriptorKind::Configuration) {
			return finish_configuration(
				index,
				p,
				s,
				port,
				actual,
				length
			);
		}

		if (kind != DescriptorKind::Device
			|| !((port.descriptor_phase
					== DescriptorPhase::Header
					&& length == 8)
				|| (port.descriptor_phase
					== DescriptorPhase::Full
					&& length == 18))) {

			return "device descriptor completion tracking mismatch";
		}

		auto* source =
			static_cast<volatile const uint8_t*>(
				s.descriptor_buffer.data()
			);

		uint8_t bytes[18]{};

		if (actual <= sizeof(bytes)) {
			for (unsigned i = 0; i < actual; ++i) {
				bytes[i] = source[i];
			}
		}

		const unsigned mps =
			descriptor_packet_size(
				port.packet_size,
				port.full_speed,
				bytes[7]
			);

		bool valid =
			actual == length
			&& (length == 8 || length == 18)
			&& bytes[0] == 18
			&& bytes[1] == 1
			&& mps != 0;

		if (length == 18) {
			// The device's initial eight bytes should
			// agree with the header we previously read.

			for (unsigned i = 0; i < 8; ++i) {
				valid &= bytes[i] == port.descriptor[i];
			}

			// At least one configuration must exist.

			valid &= bytes[17] != 0;
		}

		if (!valid) {
			port.descriptor_phase =
				DescriptorPhase::Failed;

			port.blocked = true;
			port.retire = true;

			KLog(LogLevel::Warn,
				"xHCI %u P%u: invalid device descriptor (%u/%u bytes, type=%u MPS=%u)",
				index,
				p,
				actual,
				length,
				unsigned(bytes[1]),
				unsigned(bytes[7]));

			return nullptr;
		}

		for (unsigned i = 0; i < length; ++i) {
			port.descriptor[i] = bytes[i];
		}

		if (length == 8) {
			port.descriptor_mps = mps;

			port.descriptor_phase =
				mps != port.packet_size
					? DescriptorPhase::Evaluate
					: DescriptorPhase::Full;

			enumeration_log(LogLevel::Ok,
				"xHCI %u P%u: descriptor header USB=%04x EP0=%u",
				index,
				p,
				le16(bytes + 2),
				mps);

			return nullptr;
		}

		port.descriptor_valid = true;

		port.descriptor_phase =
			DescriptorPhase::ConfigurationHeader;

		enumeration_log(LogLevel::Ok,
			"xHCI %u P%u: USB=%u VID:PID=%04x:%04x bcdUSB=%04x",
			index,
			p,
			port.address,
			le16(bytes + 8),
			le16(bytes + 10),
			le16(bytes + 2));

		enumeration_log(LogLevel::Info,
			"  Class=%02x/%02x/%02x bcdDevice=%04x configurations=%u",
			unsigned(bytes[4]),
			unsigned(bytes[5]),
			unsigned(bytes[6]),
			le16(bytes + 12),
			unsigned(bytes[17]));

		return nullptr;
	}

    // All Transfer Events share the primary event ring.
    // EP0 and the interrupt endpoint have separate ownership records.
    const char* complete_transfer(
        unsigned index, const Controller& c,
        DeviceMemory& m, const Trb& event
    ) {
        const unsigned dci = (event.control >> 16) & 31u;
        if (dci == 1) {
            return complete_descriptor_transfer(index, c, m, event);
        }

        auto& s = services[index];
        const unsigned slot = event.control >> 24;

        if (!s.ready || trb_type(event.control) != TrbType::TransferEvent
            || (event.control & (1u << 2))
            || !slot || slot > m.slots) {
            return "invalid keyboard transfer event";
        }

        const unsigned p = s.owner[slot];
        if (!p || p > c.max_ports) {
            return "keyboard completion has no port owner";
        }

        auto& port = s.ports[p];
        auto& k = port.keyboard;

        if (port.slot != slot || k.phase != KeyboardPhase::Ready
            || k.endpoint.dci != dci
            || dcbaa(m)[slot] != port.context.device_address()) {
            return "keyboard completion slot/endpoint mismatch";
        }

        const unsigned cc = event.status >> 24;
        const unsigned residual = event.status & 0xffffffu;

        // Stop Endpoint can report the currently executing TD OR
        // the dequeue pointer between TDs. These events precede
        // its Command Completion Event on the primary event ring.
        if (cc == 26 || cc == 27 || cc == 28) {
            if (!port.retire || s.pending.kind != Command::StopKeyboard
                || s.pending.port != p
                || !keyboard_ring_pointer(k, event.parameter)) {
                return "unexpected stopped keyboard transfer";
            }
            k.pending = 0;
            return nullptr;
        }

        if (!k.pending || event.parameter != k.pending) {
            return "keyboard completion TRB mismatch";
        }

        k.pending = 0;

        if ((cc == 1 && residual == 0)
            || (cc == 13 && residual <= BOOT_REPORT_BYTES)) {
            if (residual != 0) {
                if (!k.warned_short) {
                    k.warned_short = true;
                    KLog(LogLevel::Warn,
                        "USB C%u P%u: short keyboard report (%u bytes)",
                        index, p, BOOT_REPORT_BYTES - residual);
                }
                return nullptr;
            }

            if (!port.wanted || port.retire || port.blocked) {
                return nullptr;
            }

            asm volatile("lfence" ::: "memory");
            auto* source = static_cast<const volatile uint8_t*>(k.buffer.data());
            uint8_t report[BOOT_REPORT_BYTES]{};
            for (unsigned i = 0; i < BOOT_REPORT_BYTES; ++i) {
                report[i] = source[i];
            }

            if (k.report.update(report,
                    [&](kernel::input::Key key, bool down) {
                        k.submit_key(key, down);
                    }) && k.first_report) {
                k.first_report = false;
                KLog(LogLevel::Ok,
                    "USB C%u P%u: first boot keyboard report received",
                    index, p);
            }

            return nullptr;
        }

        KLog(LogLevel::Warn,
            "USB C%u P%u: keyboard transfer CC=%u residual=%u",
            index, p, cc, residual);

        // A detached device may report a transaction error before
        // its root-port change is observed. A halted endpoint can
        // be retired without stopping unrelated controllers/slots.
        if (endpoint_state(c, port.context, dci) == 2) {
            port.blocked = true;
            port.retire = true;
            k.release_keys();
            return nullptr;
        }

        return "keyboard transfer failed with unverified endpoint state";
    }

	void release_controller_keyboards(unsigned index) {
		if (index >= MAX_CONTROLLERS) {
			return;
		}

		// This controller is being retired.
		// Its published inventory is no longer valid.
		{
			kernel::sync::IrqSpinGuard guard(inventory_lock);

			for (auto& info : inventory[index]) {
				info = {};
			}
		}

		// Runtime worker shutdown: release only
		// software state. Do not reclaim DMA pages
		// based on a failed controller.
		auto& s = services[index];

		for (auto& port : s.ports) {
			port.keyboard.release_keys();
		}
	}

    const char* complete_slot_command(
        unsigned index,
        const Controller& c,
        DeviceMemory& m,
        const Trb& event
    ) {
        auto& s = services[index];

        const Pending pending = s.pending;

        if (
            !s.ready
            || pending.kind == Command::None
            || !pending.port
            || pending.port > c.max_ports
            || !complete_command(m.rings, event)
        ) {
            return "unexpected command completion";
        }

        auto& port = s.ports[pending.port];

        const unsigned cc =
            event.status >> 24;

        const unsigned slot =
            event.control >> 24;

        s.pending = {};

        // Completion code 9: No Slots Available.
        if (
            pending.kind == Command::Enable
            && cc == 9
            && slot == 0
        ) {
            port.no_slots = !pending.cancelled;

            KLog(
                LogLevel::Warn,
                "xHCI %u P%u: no device slots available",
                index,
                pending.port
            );

            return nullptr;
        }

        if (pending.kind == Command::Configure
            || pending.kind == Command::StopKeyboard
            || pending.kind == Command::ResetKeyboard
            || pending.kind == Command::ResetControl) {
            auto& k = port.keyboard;

            if (!slot || slot > m.slots || slot != pending.slot
                || port.slot != slot || s.owner[slot] != pending.port
                || dcbaa(m)[slot] != port.context.device_address()) {
                return "keyboard command ownership mismatch";
            }

            if (pending.kind == Command::ResetControl) {
                if (cc != 1 || !port.ep0_halted
                    || endpoint_state(c, port.context, 1) != 3) {
                    return "EP0 Reset Endpoint completion mismatch";
                }
                port.ep0_halted = false;
                return nullptr;
            }

            if (pending.kind == Command::Configure) {
                if (k.phase != KeyboardPhase::Configure) {
                    return "Configure Endpoint phase mismatch";
                }
                if (cc == 7 || cc == 8) {
                    // Resource/Bandwidth Error: no endpoint was installed.
                    if (endpoint_state(c, port.context, k.endpoint.dci) != 0) {
                        return "failed Configure Endpoint altered context";
                    }
                    KLog(LogLevel::Warn,
                        "USB C%u P%u: keyboard configure rejected CC=%u",
                        index, pending.port, cc);
                    k.clear_connection();
                    return nullptr;
                }
                if (cc != 1 || !verify_keyboard_context(
                        c, port.context, k, port.address)) {
                    KLog(LogLevel::Warn,
                        "USB C%u P%u: Configure Endpoint CC=%u DCI=%u",
                        index, pending.port, cc, k.endpoint.dci);
                    if (c.context_bytes == 32 || c.context_bytes == 64) {
                        asm volatile("lfence" ::: "memory");
                        auto* slot_ctx = static_cast<const volatile uint32_t*>(
                            port.context.data());
                        auto* ep_ctx = reinterpret_cast<const volatile uint32_t*>(
                            static_cast<const uint8_t*>(port.context.data())
                            + k.endpoint.dci * c.context_bytes);
                        KLog(LogLevel::Warn,
                            "  S0=%08x S3=%08x E0=%08x E1=%08x",
                            slot_ctx[0], slot_ctx[3], ep_ctx[0], ep_ctx[1]);
                        KLog(LogLevel::Warn,
                            "  TRDP=%08x%08x expected=%016llx",
                            ep_ctx[3], ep_ctx[2],
                            (unsigned long long)(k.ring.device_address() | 1ull));
                    }
                    return "keyboard output context mismatch";
                }

                k.phase = KeyboardPhase::SetConfiguration;
                KLog(LogLevel::Ok,
                    "USB C%u P%u: interrupt endpoint configured DCI=%u interval=%u",
                    index, pending.port, k.endpoint.dci, k.endpoint.interval);
                return nullptr;
            }

            const unsigned state = endpoint_state(c, port.context, k.endpoint.dci);

            if (pending.kind == Command::StopKeyboard) {
                // A transaction error can race a Stop command.
                // Only accept a Context State Error if a prior transfer
                // completion proved the endpoint halted.
                if (cc == 19 && state == 2 && !k.pending) {
                    return nullptr;
                }
                if (cc != 1 || state != 3) {
                    return "Stop Endpoint completion mismatch";
                }
                // All outstanding stopped transfer events precede this
                // completion. The stopped ring won't be restarted.
                k.pending = 0;
                return nullptr;
            }

            if (cc != 1 || state != 3 || k.pending) {
                return "Reset Endpoint completion mismatch";
            }
            return nullptr;
        }

		if (pending.kind == Command::Evaluate) {
			if (cc != 1
				|| !slot
				|| slot > m.slots
				|| slot != pending.slot
				|| port.slot != slot
				|| s.owner[slot] != pending.port
				|| dcbaa(m)[slot]
					!= port.context.device_address()
				|| !verify_packet_size(
					c,
					port.context,
					pending.packet_size)) {
				return "Evaluate Context completion mismatch";
			}

			port.descriptor_phase =
				DescriptorPhase::Full;

			enumeration_log(LogLevel::Ok,
				"xHCI %u P%u: EP0 max packet size updated to %u",
				index,
				pending.port,
				pending.packet_size);

			return nullptr;
		}

		if (pending.kind == Command::Address) {

			if (
				!slot
				|| slot > m.slots
				|| slot != pending.slot
				|| port.slot != slot
				|| s.owner[slot] != pending.port
				|| dcbaa(m)[slot] !=
					port.context.device_address()
			) {
				return "address completion slot mismatch";
			}

			// CC=4: USB Transaction Error.
			// CC=7: Resource Error.
			if (cc == 4 || cc == 7) {

				port.blocked = true;
				port.retire = true;

				KLog(
					LogLevel::Warn,
					"xHCI %u P%u: Address Device failed CC=%u; retiring slot %u",
					index,
					pending.port,
					cc,
					slot
				);

				return nullptr;
			}

			if (cc != 1) {

				KLog(
					LogLevel::Warn,
					"xHCI %u P%u: Address Device failed CC=%u",
					index,
					pending.port,
					cc
				);

				return "unexpected Address Device completion";
			}

			unsigned usb_address = 0;

			if (
				!verify_address_context(
					c,
					port.context,
					port.ep0,
					pending.port,
					pending.speed_id,
					pending.packet_size,
					usb_address
				)
			) {
				return "Address Device output context mismatch";
			}

			port.address = usb_address;

			port.addressed_since =
				time::monotonic_ns();

			port.retire |=
				pending.cancelled
				|| !port.wanted;

			enumeration_log(
				LogLevel::Ok,
				"xHCI %u P%u: slot %u addressed USB=%u EP0=%u%s",
				index,
				pending.port,
				slot,
				usb_address,
				pending.packet_size,
				port.retire ? " (retiring)" : ""
			);

			return nullptr;
		}

        // Completion code 1: Success.
        if (
            cc != 1
            || !slot
            || slot > m.slots
        ) {
            KLog(
                LogLevel::Warn,
                "xHCI %u P%u: slot completion CC=%u slot=%u",
                index,
                pending.port,
                cc,
                slot
            );

            return "slot command failed";
        }

        if (pending.kind == Command::Enable) {

            if (
                port.slot
                || s.owner[slot]
                || dcbaa(m)[slot]
            ) {
                return "duplicate slot assignment";
            }

            // Prepare a clean Output Device Context.
            memset(
                port.context.data(),
                0,
                memory::physical::PAGE_SIZE
            );

            fence();

            // Associate the context with the newly
            // allocated hardware slot.
            dcbaa(m)[slot] =
                port.context.device_address();

            fence();

            port.slot = slot;

            s.owner[slot] =
                uint8_t(pending.port);

            port.retire =
                pending.cancelled
                || !port.wanted;

            enumeration_log(
                LogLevel::Ok,
                "xHCI %u P%u: slot %u enabled%s",
                index,
                pending.port,
                slot,
                port.retire ? " (retiring)" : ""
            );

            return nullptr;
        }

        if (
            pending.kind != Command::Disable
            || slot != pending.slot
            || port.slot != slot
            || s.owner[slot] != pending.port
            || dcbaa(m)[slot] !=
                port.context.device_address()
        ) {
            return "disable slot completion mismatch";
        }

        // The controller has confirmed that the
        // slot is disabled.
        dcbaa(m)[slot] = 0;

        fence();

        s.owner[slot] = 0;

        port.keyboard.clear_connection();

		port.descriptor_valid = false;
		port.first_interface_known = false;

		port.slot = 0;
		port.address = 0;
		port.addressed_since = 0;
		port.retire = false;

		port.descriptor_phase =
			DescriptorPhase::Header;

        port.ep0_halted = false;
        port.retire_wait_since = 0;
		port.ep0_next = 0;
		port.descriptor_mps = 0;

		memset(
			port.descriptor,
			0,
			sizeof(port.descriptor)
		);

		port.configuration_info = {};

		memset(
			port.configuration_header,
			0,
			sizeof(port.configuration_header)
		);

        // A newly freed slot may satisfy a port
        // previously waiting for resources.
        for (
            unsigned p = 1;
            p <= c.max_ports;
            ++p
        ) {
            s.ports[p].no_slots = false;
        }

        KLog(
            LogLevel::Ok,
            "xHCI %u P%u: slot %u disabled",
            index,
            pending.port,
            slot
        );

        return nullptr;
    }

}