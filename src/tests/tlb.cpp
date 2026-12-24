#include <arch/x86_64/paging/paging.hpp>
#include <arch/x86_64/paging/tlb.hpp>
#include <arch/x86_64/smp/smp.hpp>

#include <memory/physical.hpp>
#include <kernel/log/log.hpp>
#include <kernel/panic/panic.hpp>

namespace selftest {

    namespace p = x86_64::paging;
    namespace t = x86_64::tlb;
    namespace s = x86_64::smp;

    namespace phys = memory::physical;

    static constexpr uint64_t P =
        p::KERNEL_DYNAMIC_BASE;

    static constexpr uint64_t KEEP =
        P + phys::PAGE_SIZE;

    static constexpr uint64_t A =
        0x1122334455667788ull;

    static constexpr uint64_t B =
        0x8877665544332211ull;

    static void require(
        bool ok,
        const char* message
    ) {
        if (!ok) {
            kernel::panic(
                message,
                kernel::PanicCode::PagingInitialisation
            );
        }
    }
    static void verify_word(uint64_t expected) {
        require(
            *reinterpret_cast<
                const volatile uint64_t*
            >(P) == expected,

            "BSP stale translation"
        );

        for (uint32_t i = 1;
             i < s::count();
             ++i) {

            uint64_t observed = 0;

            if (const char* error =
                    t::read_probe(i, observed)) {

                kernel::panic(
                    error,
                    kernel::PanicCode::PagingInitialisation
                );
            }

            if (observed != expected) {
                kernel::KLog(
                    kernel::LogLevel::Error,

                    "CPU %u stale TLB: "
                    "expected=%llx actual=%llx",

                    i,

                    static_cast<unsigned long long>(
                        expected
                    ),

                    static_cast<unsigned long long>(
                        observed
                    )
                );

                kernel::panic(
                    "Remote TLB read mismatch",
                    kernel::PanicCode::PagingInitialisation
                );
            }
        }
    }

    void tlb_shootdowns() {
        if (s::count() < 2) {
            return;
        }

        const uint64_t before =
            phys::free_pages();

        p::Translation mapping {};

        require(
            !p::translate(P, mapping) &&
            !p::translate(KEEP, mapping),

            "TLB test area occupied"
        );

        uint64_t a = 0;
        uint64_t b = 0;
        uint64_t removed = 0;

        require(
            phys::allocate_page(a) &&
            phys::allocate_page(b),

            "TLB test allocation failed"
        );

        *reinterpret_cast<volatile uint64_t*>(
            p::DIRECT_MAP_OFFSET + a
        ) = A;

        *reinterpret_cast<volatile uint64_t*>(
            p::DIRECT_MAP_OFFSET + b
        ) = B;

        require(
            p::map_page(P, a) &&
            p::map_page(KEEP, b),

            "TLB test mapping failed"
        );

        // Populate translations on all CPUs.
        verify_word(A);
        const uint64_t before_leaf =
            phys::free_pages();

        require(
            p::unmap_page(P, removed) &&
            removed == a &&
            phys::free_pages() == before_leaf,

            "Leaf invalidation failed"
        );

        require(
            p::map_page(P, b),

            "Leaf remap failed"
        );

        verify_word(B);

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Single-page remote TLB invalidation PASSED"
        );
        require(
            p::unmap_page(KEEP, removed) &&
            removed == b,

            "Keeper removal failed"
        );

        verify_word(B);

        const uint64_t before_full =
            phys::free_pages();

        require(
            p::unmap_page(P, removed) &&
            removed == b &&
            phys::free_pages() > before_full,

            "Page-table reclaim test failed"
        );

        require(
            p::map_page(P, a),

            "Full-flush remap failed"
        );

        verify_word(A);

        kernel::KLog(
            kernel::LogLevel::Ok,
            "Full remote TLB flush PASSED"
        );
        require(
            p::unmap_page(P, removed) &&
            removed == a &&
            phys::free_page(a) &&
            phys::free_page(b) &&
            phys::free_pages() == before,

            "TLB test cleanup failed"
        );

        kernel::KLog(
            kernel::LogLevel::Ok,
            "TLB shootdown self-test PASSED"
        );
    }

}