#include "dma.hpp"

#include <memory/physical.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <lib/memory.hpp>

namespace memory::dma {

    void* Page::data() const {
        if (!physical) {
            return nullptr;
        }

        return reinterpret_cast<void*>(
            x86_64::paging::DIRECT_MAP_OFFSET
            + physical
        );
    }

    bool release_page(Page& page) {
        if (!page.physical) {
            return true;
        }

        if (!physical::free_page(page.physical)) {
            return false;
        }

        page.physical = 0;

        return true;
    }

    bool allocate_page(
        Page& page,
        uint64_t exclusive_limit
    ) {
        // Do not overwrite an existing allocation.
        if (page.physical) {
            return false;
        }

        if (!physical::allocate_page_below(
                exclusive_limit,
                page.physical
            )) {
            return false;
        }

        x86_64::paging::Translation translation {};

        if (!x86_64::paging::translate(
                reinterpret_cast<uint64_t>(
                    page.data()
                ),
                translation
            )
            || translation.physical != page.physical
            || !translation.writable
            || translation.executable
            || translation.user_accessible
            || (page.physical & (physical::PAGE_SIZE - 1))
            || page.physical >= exclusive_limit
            || physical::PAGE_SIZE >
                exclusive_limit - page.physical) {

            release_page(page);

            return false;
        }

        memset(
            page.data(),
            0,
            physical::PAGE_SIZE
        );

        return true;
    }

    bool self_test() {
        const uint64_t before =
            physical::free_pages();

        Page page;

        if (!allocate_page(page, LIMIT_64BIT)) {
            release_page(page);
            return false;
        }

        bool valid =
            physical::is_allocated(page.physical);

        auto* words =
            static_cast<volatile uint64_t*>(
                page.data()
            );

        constexpr uint64_t count =
            physical::PAGE_SIZE / sizeof(uint64_t);

        // Verify that the entire page was cleared.
        for (uint64_t i = 0; i < count; ++i) {
            valid &= words[i] == 0;
        }

        // Check both ends of the allocation.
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
            release_page(page);

        return valid
            && released
            && !page.physical
            && physical::free_pages() == before;
    }

}