#include "identify.hpp"
#include "transport.hpp"

#include <kernel/log/log.hpp>
#include <lib/memory.hpp>

namespace drivers::nvme {
    namespace {

        using kernel::KLog;
        using kernel::LogLevel;

        constinit ControllerIdentity
            identities[MAX_CONTROLLERS] {};

        uint16_t le16(const uint8_t* p) {
            return uint16_t(p[0]) |
                   (uint16_t(p[1]) << 8);
        }

        uint32_t le32(const uint8_t* p) {
            return uint32_t(p[0]) |
                   (uint32_t(p[1]) << 8) |
                   (uint32_t(p[2]) << 16) |
                   (uint32_t(p[3]) << 24);
        }

        template<size_t N>
        void copy_string(
            char (&out)[N],
            const uint8_t* in
        ) {
            size_t length = N - 1;

            while (length &&
                   (in[length - 1] == ' ' ||
                    in[length - 1] == 0)) {

                --length;
            }

            for (size_t i = 0; i < length; ++i) {
                const uint8_t c = in[i];

                out[i] =
                    (c >= 0x20 && c <= 0x7E)
                        ? char(c)
                        : '?';
            }

            out[length] = '\0';
        }

        bool identify_one(
            uint32_t i,
            ControllerIdentity& id
        ) {
            auto* q = admin_at(i);
            const auto* c = controller_at(i);

            if (!q ||
                !c ||
                q->state != AdminState::Ready) {

                return false;
            }

            if (!q->scratch.allocated() &&
                !memory::dma::allocate_page(
                    q->scratch,
                    q->dma
                )) {

                KLog(
                    LogLevel::Warn,
                    "NVMe %u: Identify buffer allocation failed",
                    unsigned(i)
                );

                return false;
            }

            const uint64_t address =
                q->scratch.device_address();

            if (!q->scratch.data() ||
                !address ||
                (address & 0xFFF)) {

                return false;
            }

            memset(
                q->scratch.data(),
                0,
                4096
            );

            Submission command {};

            command.cdw0 = 0x06;
            command.prp1 = address;
            command.cdw10 = 1;

            Completion completion {};

            if (!submit_admin(
                    i,
                    command,
                    completion
                )) {

                return false;
            }

            if (!completion.success()) {
                KLog(
                    LogLevel::Warn,
                    "NVMe %u: Identify failed SCT=%u SC=%02x",
                    unsigned(i),
                    unsigned(completion.status_type()),
                    unsigned(completion.status_code())
                );

                return false;
            }

            const auto* data =
                static_cast<const uint8_t*>(
                    q->scratch.data()
                );

            id.vendor = le16(data);
            id.subsystem_vendor = le16(data + 2);

            copy_string(id.serial, data + 4);
            copy_string(id.model, data + 24);
            copy_string(id.firmware, data + 64);

            id.mdts = data[77];
            id.controller_id = le16(data + 78);
			id.rtd3e_us = le32(data + 88);

            id.sqes = data[512];
            id.cqes = data[513];

            id.nn = le32(data + 516);

            if (id.vendor != c->function.vendor_id) {
                KLog(
                    LogLevel::Warn,
                    "NVMe %u: Identify VID mismatch",
                    unsigned(i)
                );

                return false;
            }

            id.valid = true;

            const auto& a = c->function.address;

            KLog(
                LogLevel::Ok,
                "NVMe %u %04x:%02x:%02x.%u: %s",
                unsigned(i),
                unsigned(a.segment),
                unsigned(a.bus),
                unsigned(a.device),
                unsigned(a.function),
                id.model
            );

            KLog(
                LogLevel::Info,
                "  Serial=%s Firmware=%s",
                id.serial,
                id.firmware
            );

            KLog(
                LogLevel::Info,
                "  CNTLID=%u NN=%u MDTS=%u",
                unsigned(id.controller_id),
                unsigned(id.nn),
                unsigned(id.mdts)
            );

            KLog(
                LogLevel::Info,
                "  SQES=%02x CQES=%02x",
                unsigned(id.sqes),
                unsigned(id.cqes)
            );

            return true;
        }

    }

    const ControllerIdentity* identity_at(
        uint32_t index
    ) {
        if (index >= count() ||
            index >= MAX_CONTROLLERS ||
            !identities[index].valid) {

            return nullptr;
        }

        return &identities[index];
    }

    void identify_controllers(
        const boot::BootSnapshot& snapshot
    ) {
        uint32_t identified = 0;

        const uint32_t total = count();

        for (uint32_t i = 0;
             i < total && i < MAX_CONTROLLERS;
             ++i) {

            auto& id = identities[i];

            if (id.valid ||
                (prepare_admin_transport(snapshot, i) &&
                 identify_one(i, id))) {

                ++identified;
            }
        }

        KLog(
            identified == total
                ? LogLevel::Ok
                : LogLevel::Warn,
            "NVMe Identify: %u/%u controllers identified",
            unsigned(identified),
            unsigned(total)
        );
    }

}