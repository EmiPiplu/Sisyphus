#include "dma.hpp"

#include <memory/physical.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <lib/memory.hpp>

namespace memory::dma {

    static bool allocate_backing(
        uint64_t exclusive_limit,
        uint64_t& address,
        void*& cpu
    ) {
        if (address || cpu) {
            return false;
        }

        if (!physical::allocate_page_below(
                exclusive_limit,
                address
            )) {

            return false;
        }

        const uint64_t virtual_address =
            x86_64::paging::DIRECT_MAP_OFFSET
            + address;

        x86_64::paging::Translation translation {};

        if (!x86_64::paging::translate(
                virtual_address,
                translation
            )
            || translation.physical != address
            || !translation.writable
            || translation.executable
            || translation.user_accessible
            || (address & (physical::PAGE_SIZE - 1))
            || address >= exclusive_limit
            || physical::PAGE_SIZE >
                exclusive_limit - address) {

            if (physical::free_page(address)) {
                address = 0;
            }

            return false;
        }

        cpu = reinterpret_cast<void*>(
            virtual_address
        );

        memset(
            cpu,
            0,
            physical::PAGE_SIZE
        );

        return true;
    }

    bool allocate_page(
        Page& page,
        const Device& device
    ) {
        if (page.allocated() ||
            device.backend_ != Backend::Direct) {

            return false;
        }

        if (!allocate_backing(
                device.limit_,
                page.physical_,
                page.cpu_
            )) {

            return false;
        }

        page.requester_ = device.requester_;
        page.backend_ = device.backend_;

        // Only the direct backend makes these addresses equal.
        page.device_address_ = page.physical_;

        return true;
    }

    bool release_page(Page& page) {
        if (!page.allocated()) {
            return true;
        }

        // Future translated backends must unmap and complete
        // IOMMU invalidation before this physical free.

        if (page.backend_ != Backend::Unavailable &&
            page.backend_ != Backend::Direct) {

            return false;
        }

        if (!physical::free_page(page.physical_)) {
            return false;
        }

        page.physical_ = 0;
        page.cpu_ = nullptr;
        page.device_address_ = 0;

        page.requester_ = {};

        page.backend_ = Backend::Unavailable;

        return true;
    }

    static bool test_backing(uint64_t limit) {
        const uint64_t before =
            physical::free_pages();

        uint64_t address = 0;

        void* cpu = nullptr;

        if (!allocate_backing(
                limit,
                address,
                cpu
            )) {

            if (address) {
                physical::free_page(address);
            }

            return false;
        }

        bool valid =
            physical::is_allocated(address);

        auto* words =
            static_cast<volatile uint64_t*>(cpu);

        constexpr uint64_t count =
            physical::PAGE_SIZE / sizeof(uint64_t);

        for (uint64_t i = 0;
             i < count;
             ++i) {

            valid &= words[i] == 0;
        }

        words[0] =
            0x1122334455667788ull;

        words[count - 1] =
            0x8877665544332211ull;

        valid &=
            words[0] == 0x1122334455667788ull;

        valid &=
            words[count - 1] ==
                0x8877665544332211ull;

        const bool released =
            physical::free_page(address);

        return valid
            && released
            && physical::free_pages() == before;
    }

    bool self_test() {
        Page page;

        const Device unattached;

        if (allocate_page(page, unattached) ||
            page.allocated() ||
            page.device_address() ||
            page.data()) {

            release_page(page);

            return false;
        }

        return test_backing(LIMIT_64BIT) &&
               test_backing(LIMIT_32BIT);
    }

}