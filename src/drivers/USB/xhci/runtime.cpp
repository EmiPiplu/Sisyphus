#include "runtime.hpp"

#include "device_memory.hpp"
#include "ports.hpp"
#include "ring_io.hpp"
#include "port_reset.hpp"
#include <kernel/log/log.hpp>
#include <kernel/sched/scheduler.hpp>
#include <kernel/time/clocksource.hpp>
#include "slots.hpp"

namespace drivers::usb::xhci {

    namespace {

        namespace reg = registers;
        namespace sched = kernel::scheduler;
        namespace time = kernel::time;

        using kernel::KLog;
        using kernel::LogLevel;

        constexpr uint64_t MS = 1'000'000ull;

        constexpr uint64_t POLL_NS = 10 * MS;
        constexpr uint64_t LOG_NS = 500 * MS;

        constexpr unsigned MAX_POLLS = 2'000'000;

        constexpr uint32_t BUSY_STATUS =
              reg::STS_CNR
            | reg::STS_SSS
            | reg::STS_RSS;

        constexpr uint32_t BAD_STATUS =
              BUSY_STATUS
            | reg::STS_HSE
            | reg::STS_HCE
            | (1u << 10); // SRE

        constexpr uint32_t PENDING_STATUS =
              (1u << 3)   // EINT
            | (1u << 4);  // PCD

        constexpr uint32_t IP = 1u << 0;

        constexpr uint32_t WATCH_MASK =
              reg::PORT_CCS
            | reg::PORT_PED
            | reg::PORT_PP
            | reg::PORT_OCA
            | reg::PORT_RESET
            | reg::PORT_CAS
            | (0xfu << 5)
            | (0xfu << 10);

        enum class State : uint8_t {
            Inactive,
            Running,
            FailedHalted,
            HaltUnverified
        };

        struct Registers {
            uint32_t cmd = 0;
            uint32_t sts = 0;
        };

		struct PortRuntime {
			bool seen = false;

			PortStatus latest{};

			uint32_t changes = 0;

			unsigned events = 0;
			unsigned observations = 0;

			uint64_t next_report = 0;

			PortReset reset{};
		};

        struct Runtime {
            State state = State::Inactive;

            PortRuntime ports[256] {};
        };

        static Runtime
            runtimes[MAX_CONTROLLERS] {};

        static bool started = false;

        // ------------------------------------
        // Controller lifecycle
        // ------------------------------------

        bool read_state(
            const Controller& c,
            Registers& r
        ) {
            return reg::read32(
                    c,
                    reg::operational(c, reg::USBCMD),
                    r.cmd
                )

                && reg::read32(
                    c,
                    reg::operational(c, reg::USBSTS),
                    r.sts
                )

                && r.cmd != UINT32_MAX

                && r.sts != UINT32_MAX;
        }

        bool halted(const Registers& r) {
            return !(r.cmd & reg::CMD_RUN)
                && (r.sts & reg::STS_HALTED);
        }

        bool running(const Registers& r) {
            return (r.cmd & reg::CMD_RUN)

                && !(r.cmd & (
                    reg::CMD_ASYNC
                    | reg::CMD_EVENTS
                ))

                && !(r.sts & (
                    reg::STS_HALTED
                    | BAD_STATUS
                ));
        }

        bool wait_state(
            const Controller& c,
            bool want_running
        ) {
            const uint64_t start =
                time::monotonic_ns();

            for (
                unsigned i = 0;
                i < MAX_POLLS;
                ++i
            ) {
                Registers r;

                if (!read_state(c, r)) {
                    return false;
                }

                if (want_running
                    && (r.sts & BAD_STATUS)) {

                    return false;
                }

                if (want_running
                    ? running(r)
                    : halted(r)) {

                    return true;
                }

                if (time::healthy()

                    && time::monotonic_ns() - start
                        >= 100 * MS) {

                    return false;
                }

                asm volatile("pause" ::: "memory");
            }

            return false;
        }

        bool usb2_resets_clear(
            const Controller& c,
            const ExtendedCapabilities& e
        ) {
            const uint64_t start =
                time::monotonic_ns();

            for (
                unsigned i = 0;
                i < MAX_POLLS;
                ++i
            ) {
                bool clear = true;

                for (
                    unsigned p = 1;
                    p <= c.max_ports;
                    ++p
                ) {

                    const auto* protocol =
                        protocol_for_port(e, p);

                    if (!protocol) {
                        return false;
                    }

                    if (protocol->major != 2) {
                        continue;
                    }

                    PortStatus s;

                    if (!read_port_status(c, p, s)) {
                        return false;
                    }

                    if (s.resetting()) {
                        clear = false;
                    }
                }

                if (clear) {
                    return true;
                }

                if (time::healthy()

                    && time::monotonic_ns() - start
                        >= 500 * MS) {

                    return false;
                }

                asm volatile("pause" ::: "memory");
            }

            return false;
        }

        bool halt_controller(
            const Controller& c,
            const ExtendedCapabilities& e
        ) {
            Registers r;

            if (!read_state(c, r)) {
                return false;
            }

            if (halted(r)) {
                return true;
            }

            if (!usb2_resets_clear(c, e)

                || !read_state(c, r)

                || (r.cmd & reg::CMD_ASYNC)

                || (r.sts & BUSY_STATUS)) {

                return false;
            }

            return reg::write32(
                    c,
                    reg::operational(c, reg::USBCMD),

                    r.cmd & ~(
                        reg::CMD_RUN
                        | reg::CMD_EVENTS
                    )
                )

                && wait_state(c, false);
        }

        void fail(
            unsigned index,
            const Controller& c,
            const ExtendedCapabilities& e,
            const char* reason
        ) {
            release_controller_keyboards(index);

            const bool stopped =
                halt_controller(c, e);

            runtimes[index].state =
                stopped

                ? State::FailedHalted

                : State::HaltUnverified;

            KLog(
                LogLevel::Warn,

                "xHCI %u: %s; halt=%s",

                index,
                reason,

                stopped
                    ? "verified"
                    : "UNVERIFIED"
            );

            Registers r;

            if (read_state(c, r)) {

                KLog(
                    LogLevel::Warn,

                    "  USBCMD=%08x USBSTS=%08x",

                    r.cmd,
                    r.sts
                );
            }
        }

        volatile uint32_t& iman(
            const DeviceMemory& m
        ) {
            return *reinterpret_cast<
                volatile uint32_t*
            >(
                m.interrupter0_virtual + reg::IMAN
            );
        }

        bool start_controller(
            unsigned index,
            const Controller& c,
            const ExtendedCapabilities& e,
            const DeviceMemory& m
        ) {
            auto& rt = runtimes[index];

            Registers r;

            if (!read_state(c, r)
                || !halted(r)) {

                rt.state =
                    State::HaltUnverified;

                KLog(
                    LogLevel::Warn,
                    "xHCI %u: initial halt unverified",
                    index
                );

                return false;
            }

            if (!m.dma.ready()

                || !m.interrupter0_virtual

                || !m.rings.prepared

                || !m.rings.command.data()
                || !m.rings.command.device_address()

                || !m.rings.event.data()
                || !m.rings.event.device_address()

                || m.rings.pending_command

                || m.rings.command_enqueue
                || m.rings.event_dequeue

                || !m.rings.command_cycle
                || !m.rings.event_cycle

                || (r.sts & BAD_STATUS)

                || (r.cmd & (
                    reg::CMD_ASYNC
                    | reg::CMD_EVENTS
                ))

                || !time::healthy()) {

                KLog(
                    LogLevel::Warn,
                    "xHCI %u: runtime preconditions failed",
                    index
                );

                return false;
            }

            const uint32_t v = iman(m);

            if (v == UINT32_MAX
                || (v & reg::IMAN_IE)) {

                KLog(
                    LogLevel::Warn,
                    "xHCI %u: interrupter not disabled",
                    index
                );

                return false;
            }

            if (!reg::write32(
                    c,
                    reg::operational(c, reg::USBCMD),

                    r.cmd | reg::CMD_RUN
                )

                || !wait_state(c, true)) {

                fail(
                    index,
                    c,
                    e,
                    "start failed"
                );

                return false;
            }

            rt.state = State::Running;

            KLog(
                LogLevel::Ok,
                "xHCI %u: running (polled)",
                index
            );

            return true;
        }

        // ------------------------------------
        // Event ring servicing
        // ------------------------------------

        void publish_dequeue(
            const Controller& c,
            const DeviceMemory& m
        ) {
            const uint64_t value =
                (
                    m.rings.event.device_address()

                    + uint64_t(m.rings.event_dequeue)
                        * sizeof(Trb)
                )
                | reg::ERDP_EHB;

            const uint64_t address =
                m.interrupter0_virtual
                + reg::ERDP;

            asm volatile("mfence" ::: "memory");

            if (c.dma64) {

                *reinterpret_cast<
                    volatile uint64_t*
                >(address) = value;

            } else {

                *reinterpret_cast<
                    volatile uint32_t*
                >(address) = uint32_t(value);
            }
        }

        const char* drain_events(
			unsigned index,
			const Controller& c,
			DeviceMemory& m,
			Runtime& rt
		) {
			for (
				unsigned n = 0;
				n < TRBS_PER_PAGE;
				++n
			) {
				Trb event{};

				const auto result =
					consume_event(
						m.rings,
						event
					);

				if (result == EventRead::Empty) {

					if (n != 0) {
						publish_dequeue(c, m);
					}

					return nullptr;
				}

				if (result != EventRead::Ready) {
					return "invalid event ring entry";
				}

				const auto type =
					trb_type(event.control);

				if (type == TrbType::CommandCompletion) {

					const char* error =
						complete_slot_command(
							index,
							c,
							m,
							event
						);

					if (error) {
						return error;
					}

					continue;
				}

				if (trb_type(event.control)
					== TrbType::TransferEvent) {

					const char* error =
						complete_transfer(
							index,
							c,
							m,
							event
						);

					if (error) {
						return error;
					}

					continue;
				}

				if (type != TrbType::PortStatusChange) {
					return "unexpected event TRB";
				}

				if ((event.status >> 24) != 1) {
					return "port event completion error";
				}

				const unsigned p =
					(event.parameter >> 24) & 0xffu;

				if (!p || p > c.max_ports) {
					return "invalid event port ID";
				}

				++rt.ports[p].events;
			}

			return "event ring did not drain";
		}

        // ------------------------------------
        // Root port servicing
        // ------------------------------------

        const char* scan_ports(
			unsigned index,
			const Controller& c,
			const ExtendedCapabilities& e,
			Runtime& rt
		) {
			for (
				unsigned p = 1;
				p <= c.max_ports;
				++p
			) {
				const SupportedProtocol* protocol =
					protocol_for_port(e, p);

				PortStatus s{};

				if (
					!protocol
					|| !read_port_status(c, p, s)
				) {
					return "port read failed";
				}

				auto& port = rt.ports[p];

				if (
					s.changes()
					|| (
						port.seen
						&& (
							(port.latest.raw ^ s.raw)
							& WATCH_MASK
						)
					)
				) {
					++port.observations;

					port.changes |= s.changes();
				}

				port.latest = s;
				port.seen = true;

				if (
					!acknowledge_port_changes(
						c,
						p,
						*protocol,
						s
					)
				) {
					return "port change acknowledgement failed";
				}

				const char* error =
					service_usb2_port(
						index,
						c,
						p,
						*protocol,
						s,
						port.reset
					);

				if (error) {
					return error;
				}

				observe_slot_port(
					index,
					p,
					*protocol,
					s,
					port.reset.phase == PortPhase::Ready
						&& port.reset.verified_reset
				);
			}

			return nullptr;
		}

        void report_ports(
            unsigned index,
            const Controller& c,
            Runtime& rt,
            uint64_t now
        ) {
            for (
                unsigned p = 1;
                p <= c.max_ports;
                ++p
            ) {
                auto& port = rt.ports[p];

                if (
                    (!port.events
                        && !port.observations)

                    || now < port.next_report
                ) {

                    continue;
                }

                const auto& s = port.latest;

                KLog(
                    LogLevel::Info,

                    "xHCI %u P%u: CCS=%u PED=%u PLS=%u SID=%u evt=%u obs=%u chg=%08x SC=%08x",

                    index,
                    p,

                    unsigned(s.connected()),
                    unsigned(s.enabled()),

                    s.link_state(),
                    s.speed_id(),

                    port.events,
                    port.observations,

                    port.changes,
                    s.raw
                );

                port.events = 0;
                port.observations = 0;
                port.changes = 0;

                port.next_report =
                    now + LOG_NS;
            }
        }

        const char* poll_controller(
            unsigned index,
            const Controller& c,
            const ExtendedCapabilities& e,
            DeviceMemory& m,
            uint64_t now
        ) {
            Registers r;

            if (!read_state(c, r)
                || !running(r)) {

                return "controller stopped or faulted";
            }

            auto& rt = runtimes[index];

            if (const char* error =
                    drain_events(index, c, m, rt)) {

                return error;
            }

            if (const char* error =
                    scan_ports(index, c, e, rt)) {

                return error;
            }

            // Pending flags are advisory.
            // We always inspect the rings
            // and port registers regardless.

            if (!read_state(c, r)
                || !running(r)) {

                return "controller stopped or faulted";
            }

            if (
                (r.sts & PENDING_STATUS)

                && !reg::write32(
                    c,
                    reg::operational(c, reg::USBSTS),
                    r.sts & PENDING_STATUS
                )
            ) {

                return "USBSTS acknowledgement failed";
            }

            const uint32_t v = iman(m);

            if (v == UINT32_MAX
                || (v & reg::IMAN_IE)) {

                return "unexpected interrupter state";
            }

            if (v & IP) {

                // W1C interrupt pending.
                // Keep interrupt enable zero.

                iman(m) = IP;
            }

            report_ports(
                index,
                c,
                rt,
                now
            );

            if (const char* error =
					service_slot_commands(index, c, m)) {

				return error;
			}

			publish_device_inventory(index, c);

			return nullptr;
        }

        // ------------------------------------
        // Service thread
        // ------------------------------------

        void stop_running(
            const char* reason
        ) {
            for (
                unsigned i = 0;
                i < count();
                ++i
            ) {
                if (runtimes[i].state
                    != State::Running) {

                    continue;
                }

                const auto* c =
                    controller_at(i);

                const auto* e =
                    extended_at(i);

                if (c && e) {
                    fail(i, *c, *e, reason);
                }
            }
        }

        void service_thread() {
            unsigned online = 0;

            for (
                unsigned i = 0;
                i < count();
                ++i
            ) {
                const auto* c =
                    controller_at(i);

                const auto* e =
                    extended_at(i);

                auto* m =
                    device_memory_at(i);

                if (!c
                    || !e
                    || !e->valid
                    || !m

                    || m->state
                        != MemoryState::Published) {

                    continue;
                }

                if (start_controller(
                        i,
                        *c,
                        *e,
                        *m
                    )) {

                    ++online;
                }

                if (runtimes[i].state
                    == State::HaltUnverified) {

                    stop_running(
                        "peer halt unverified"
                    );

                    return;
                }
            }

            KLog(
                online
                    ? LogLevel::Ok
                    : LogLevel::Warn,

                "xHCI runtime: %u/%u controllers running",

                online,
                unsigned(count())
            );

            while (online) {

                const uint64_t now =
                    time::monotonic_ns();

                if (!time::healthy()) {

                    stop_running(
                        "runtime clock failed"
                    );

                    return;
                }

                for (
                    unsigned i = 0;
                    i < count();
                    ++i
                ) {

                    if (runtimes[i].state
                        != State::Running) {

                        continue;
                    }

                    // The inventory and published
                    // DMA allocations remain valid
                    // for the worker's lifetime.

                    const auto& c =
                        *controller_at(i);

                    const auto& e =
                        *extended_at(i);

                    auto& m =
                        *device_memory_at(i);

                    if (const char* error =
                            poll_controller(
                                i,
                                c,
                                e,
                                m,
                                now
                            )) {

                        fail(i, c, e, error);

                        --online;

                        if (runtimes[i].state
                            == State::HaltUnverified) {

                            stop_running(
                                "peer halt unverified"
                            );

                            return;
                        }
                    }
                }

                if (online

                    && !sched::sleep_for_ns(POLL_NS)) {

                    stop_running(
                        "runtime sleep failed"
                    );

                    return;
                }
            }
        }

    }

    // ----------------------------------------
    // Public interface
    // ----------------------------------------

    void start_service() {
        if (started || !count()) {
            return;
        }

        bool candidate = false;

        for (
            unsigned i = 0;
            i < count();
            ++i
        ) {
            const auto* m =
                device_memory_at(i);

            if (m && m->state
                == MemoryState::Published) {

                candidate = true;
                break;
            }
        }

        if (!candidate) {

            KLog(
                LogLevel::Warn,
                "xHCI runtime: no published controllers"
            );

            return;
        }

        if (!sched::local_preemption_enabled()

            || sched::create(service_thread)
                == sched::INVALID_THREAD) {

            KLog(
                LogLevel::Warn,
                "xHCI runtime worker unavailable"
            );

            return;
        }

        started = true;

        KLog(
            LogLevel::Ok,
            "xHCI runtime worker scheduled (BSP)"
        );
    }

}