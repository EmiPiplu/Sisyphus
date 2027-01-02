#include "admin.hpp"
#include "registers.hpp"

#include <kernel/log/log.hpp>
#include <kernel/time/clocksource.hpp>

namespace drivers::nvme {
    namespace {

        namespace reg = registers;

        using kernel::KLog;
        using kernel::LogLevel;

        constexpr uint16_t TARGET_DEPTH = 32;

        constexpr uint32_t CONFIGURATION =
            (6u << 16) |
            (4u << 20);

        constinit AdminQueue queues[MAX_CONTROLLERS] {};

        bool read_status(
            const Controller& c,
            uint32_t& status
        ) {
            return reg::read32(c, reg::CSTS, status) &&
                   status != UINT32_MAX &&
                   !(status & (
                       reg::CSTS_CFS |
                       reg::CSTS_SHST_MASK
                   ));
        }

        bool wait_ready(
            const Controller& c,
            bool ready
        ) {
            const uint64_t units =
                c.capabilities.timeout_units();

            const uint64_t timeout =
                (units ? units : 1) * 500000000ull;

            const uint64_t start =
                kernel::time::monotonic_ns();

            uint64_t last = start;
            uint32_t stagnant = 0;

            for (;;) {
                uint32_t status = 0;

                if (!read_status(c, status)) {
                    return false;
                }

                if (((status & reg::CSTS_RDY) != 0)
                    == ready) {

                    return true;
                }

                const uint64_t now =
                    kernel::time::monotonic_ns();

                if (!kernel::time::healthy() ||
                    now < last ||
                    now - start >= timeout) {

                    return false;
                }

                if (now == last) {
                    if (++stagnant >= 1000000) {
                        return false;
                    }
                } else {
                    stagnant = 0;
                }

                last = now;

                asm volatile("pause");
            }
        }

        bool fail(
            AdminQueue& q,
            const char* detail
        ) {
            q.detail = detail;

            // Once queue addresses may have reached
            // the controller, keep the pages pinned.
            if (q.state != AdminState::Quarantined) {
                q.state = AdminState::Failed;

                if (q.submission.allocated() &&
                    !memory::dma::release_page(q.submission)) {

                    KLog(
                        LogLevel::Warn,
                        "NVMe: SQ release failed"
                    );
                }

                if (q.completion.allocated() &&
                    !memory::dma::release_page(q.completion)) {

                    KLog(
                        LogLevel::Warn,
                        "NVMe: CQ release failed"
                    );
                }
            }

            return false;
        }

        bool initialise_one(
            const Controller& c,
            AdminQueue& q
        ) {
            if (!kernel::time::healthy()) {
                return fail(
                    q,
                    "No healthy monotonic clock"
                );
            }

            if (!c.capabilities.nvm_supported() ||
                c.capabilities.min_page_bytes() != 4096 ||
                c.capabilities.max_page_bytes() < 4096) {

                return fail(
                    q,
                    "Unsupported command set or page size"
                );
            }

            uint32_t pci_command = 0;

            if (!pci::read32(
                    c.function.address,
                    0x04,
                    pci_command
                ) ||
                pci_command == UINT32_MAX ||
                (pci_command & 6u) != 6u) {

                return fail(
                    q,
                    "PCI memory or bus mastering disabled"
                );
            }

            uint32_t cc = 0;
            uint32_t status = 0;

            if (!reg::read32(c, reg::CC, cc) ||
                cc == UINT32_MAX ||
                (cc & reg::CC_SHN_MASK) ||
                !read_status(c, status)) {

                return fail(
                    q,
                    "Controller unavailable or shutting down"
                );
            }

            const auto& a = c.function.address;

            const uint16_t rid = uint16_t(
                (uint16_t(a.bus) << 8) |
                (uint16_t(a.device) << 3) |
                uint16_t(a.function)
            );

            q.dma = memory::dma::attach(
                {a.segment, rid},
                64
            );

            if (!q.dma.ready()) {
                return fail(q, q.dma.detail());
            }

            const uint32_t limit =
                c.capabilities.max_queue_entries();

            q.depth = uint16_t(
                limit < TARGET_DEPTH
                    ? limit
                    : TARGET_DEPTH
            );

            if (q.depth < 2) {
                return fail(
                    q,
                    "Insufficient queue entries"
                );
            }

            if (!memory::dma::allocate_page(
                    q.submission,
                    q.dma
                ) ||
                !memory::dma::allocate_page(
                    q.completion,
                    q.dma
                )) {

                return fail(
                    q,
                    "DMA queue allocation failed"
                );
            }

            const uint64_t sq =
                q.submission.device_address();

            const uint64_t cq =
                q.completion.device_address();

            if (!sq ||
                !cq ||
                sq == cq ||
                ((sq | cq) & 0xFFF)) {

                return fail(
                    q,
                    "Invalid queue DMA addresses"
                );
            }

            // Don't modify EN while the preceding
            // controller transition is still pending.
            const bool enabled =
                (cc & reg::CC_EN) != 0;

            if (!wait_ready(c, enabled)) {
                return fail(
                    q,
                    "Initial ready state did not settle"
                );
            }

            if (enabled) {
                if (!reg::write32(
                        c,
                        reg::CC,
                        cc & ~reg::CC_EN
                    )) {

                    return fail(
                        q,
                        "Cannot disable controller"
                    );
                }
            }

            if (!wait_ready(c, false)) {
                return fail(
                    q,
                    "Controller did not become disabled"
                );
            }

            uint32_t disabled_cc = 0;

            if (!reg::read32(
                    c,
                    reg::CC,
                    disabled_cc
                ) ||
                disabled_cc == UINT32_MAX ||
                (disabled_cc & (
                    reg::CC_EN |
                    reg::CC_SHN_MASK
                ))) {

                return fail(
                    q,
                    "Controller not disabled"
                );
            }

            const uint32_t size =
                uint32_t(q.depth) - 1;

            const uint32_t aqa =
                size | (size << 16);

            // From here onwards, we must not release
            // these DMA pages on an ordinary failure.
            q.state = AdminState::Quarantined;

            if (!reg::write32(c, reg::AQA, aqa) ||
                !reg::write64(c, reg::ASQ, sq) ||
                !reg::write64(c, reg::ACQ, cq)) {

                return fail(
                    q,
                    "Cannot publish admin queue registers"
                );
            }

            uint32_t read_aqa = 0;
            uint64_t read_sq = 0;
            uint64_t read_cq = 0;

            if (!reg::read32(c, reg::AQA, read_aqa) ||
                !reg::read64(c, reg::ASQ, read_sq) ||
                !reg::read64(c, reg::ACQ, read_cq) ||
                read_aqa != aqa ||
                read_sq != sq ||
                read_cq != cq) {

                return fail(
                    q,
                    "Admin queue register readback mismatch"
                );
            }

            // Publish the zeroed DMA queue contents
            // before enabling the controller.
            asm volatile("mfence" ::: "memory");

            if (!reg::write32(
                    c,
                    reg::CC,
                    CONFIGURATION | reg::CC_EN
                ) ||
                !wait_ready(c, true)) {

                return fail(
                    q,
                    "Controller enable failed"
                );
            }

            q.state = AdminState::Ready;
            q.detail = "Ready";

            return true;
        }

    }

    const AdminQueue* admin_at(uint32_t index) {
        if (index >= count() ||
            index >= MAX_CONTROLLERS) {

            return nullptr;
        }

        return &queues[index];
    }

    void initialise_admin_queues() {
        const uint32_t total = count();

        uint32_t ready = 0;

        for (uint32_t i = 0;
             i < total && i < MAX_CONTROLLERS;
             ++i) {

            const auto* c = controller_at(i);
            auto& q = queues[i];

            if (!c) {
                continue;
            }

            if (q.state == AdminState::NotAttempted) {
                KLog(
                    LogLevel::Info,
                    "NVMe %u: preparing admin queues",
                    unsigned(i)
                );

                if (initialise_one(*c, q)) {
                    KLog(
                        LogLevel::Ok,
                        "NVMe %u: admin ready; depth=%u",
                        unsigned(i),
                        unsigned(q.depth)
                    );

                    KLog(
                        LogLevel::Info,
                        "  ASQ=%016llx ACQ=%016llx",
                        (unsigned long long)
                            q.submission.device_address(),
                        (unsigned long long)
                            q.completion.device_address()
                    );
                } else {
                    KLog(
                        LogLevel::Warn,
                        "NVMe %u: %s%s",
                        unsigned(i),
                        q.detail,
                        q.state == AdminState::Quarantined
                            ? " (DMA pages retained)"
                            : ""
                    );
                }
            }

            if (q.state == AdminState::Ready) {
                ++ready;
            }
        }

        KLog(
            ready == total
                ? LogLevel::Ok
                : LogLevel::Warn,
            "NVMe admin: %u/%u controllers ready",
            unsigned(ready),
            unsigned(total)
        );
    }

}