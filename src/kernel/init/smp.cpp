#include "init.hpp"
#include <arch/x86_64/interrupts/vectors.hpp>
#include <config.hpp>
#include <tests/selftest.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>
#include <arch/x86_64/smp/smp.hpp>

namespace kernel::init {

void smp_paging() {
    if (!x86_64::smp::trampoline_page()) {
        return;
    }

    if (const char* error =
            x86_64::smp::prepare_paging()) {

        KLog(
            LogLevel::Warn,
            "AP bootstrap paging: %s",
            error
        );

        return;
    }

    const auto* page =
        x86_64::smp::trampoline_page();

    KLog(
        LogLevel::Info,
        "Kernel CR3: %016llx",
        static_cast<unsigned long long>(
            page->kernel_cr3
        )
    );

    KLog(
        LogLevel::Info,
        "AP bootstrap CR3: %016llx",
        static_cast<unsigned long long>(
            page->bootstrap_cr3
        )
    );

    KLog(
        LogLevel::Ok,
        "AP bootstrap identity mapping verified"
    );

    KLog(
        LogLevel::Ok,
        "AP startup parameters verified at offset 0x%x",
        page->parameter_offset
    );

    KLog(
        LogLevel::Ok,
        "Permanent AP contexts prepared: %u",
        x86_64::smp::count() - 1
    );

    KLog(
        LogLevel::Info,
        "CPU 1 handoff prepared"
    );
}

void smp_startup() {
    namespace smp = x86_64::smp;

    const uint32_t total =
        smp::count();

    if (total < 2) {
        return;
    }

    const auto* page =
        smp::trampoline_page();

    if (!page ||
        !page->parameters_ready) {

        KLog(
            LogLevel::Warn,
            "SMP startup skipped: trampoline not ready"
        );

        return;
    }

    static constinit smp::StartupReport
        reports[smp::MAX_PROCESSORS] {};

    KLog(
        LogLevel::Info,
        "Starting %u APs (pipelined, batch size %u)",
        total - 1,
        config::AP_STARTUP_BATCH_SIZE
    );

    const char* error =
        smp::start_all(
            reports,
            smp::MAX_PROCESSORS
        );

    uint32_t online = 1;

    for (uint32_t i = 1;
         i < total;
         ++i) {

        const auto* cpu =
            smp::processor_at(i);

        const auto& report =
            reports[i];

        if (cpu->state == smp::State::Online) {
            ++online;
        }

        if (!report.error &&
            (!config::VERBOSE_SMP_STARTUP ||
             !report.sipis)) {

            continue;
        }

        KLog(
            report.error
                ? LogLevel::Warn
                : LogLevel::Ok,

            "CPU %u (APIC ID=%u): %s",

            i,
            cpu->apic_id,

            report.error
                ? report.error
                : "online"
        );

        KLog(
            LogLevel::Debug,
            "  SIPIs=%u, marker=%08x (%s), stage=%s",

            report.sipis,
            report.marker,

            smp::marker_name(report.marker),

            smp::stage_name(report.stage)
        );

        KLog(
            LogLevel::Debug,

            "  Observed APIC ID=%u; "
            "GS=%s; lock=%s; allocator=%s",

            report.observed_id,

            report.gs_verified
                ? "OK"
                : "unverified",

            report.lock_probe_ok
                ? "OK"
                : "unverified",

            report.memory_probe_ok
                ? "OK"
                : "unverified"
        );

        if (report.stage == smp::ApStage::Failed) {
            const auto& v =
                report.verification;

            KLog(
                LogLevel::Warn,
                "  AP verification mask: %08x",
                v.failures
            );

            KLog(
                LogLevel::Debug,
                "  CS=%04x DS=%04x ES=%04x SS=%04x",

                unsigned(v.cs),
                unsigned(v.ds),
                unsigned(v.es),
                unsigned(v.ss)
            );

            KLog(
                LogLevel::Debug,
                "  TR=%04x TSS access=%02x",

                unsigned(v.tr),
                unsigned(v.tss_access)
            );

            KLog(
                LogLevel::Debug,
                "  CR3=%016llx RSP=%016llx",

                static_cast<unsigned long long>(
                    v.cr3
                ),

                static_cast<unsigned long long>(
                    v.rsp
                )
            );

            if (v.lvt.reg) {
                KLog(
                    LogLevel::Warn,
                    "  LVT offset: %03x",
                    v.lvt.reg
                );

                KLog(
                    LogLevel::Debug,
                    "  Before=%08x Requested=%08x Readback=%08x",

                    v.lvt.before,
                    v.lvt.requested,
                    v.lvt.readback
                );

                KLog(
                    LogLevel::Debug,
                    "  Verify=%08x SVR=%08x",

                    v.lvt.verify_mask,
                    v.lvt.svr
                );
            }
        }
    }

    if (error) {
        KLog(
            LogLevel::Warn,
            "SMP startup stopped: %s",
            error
        );
    }

    KLog(
        !error && online == total
            ? LogLevel::Ok
            : LogLevel::Warn,

        "SMP bringup complete: %u/%u CPUs online",

        online,
        total
    );
}

}
