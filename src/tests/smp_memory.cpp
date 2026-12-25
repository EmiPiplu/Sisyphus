#include "smp_memory.hpp"

#include <arch/x86_64/paging/paging.hpp>
#include <memory/physical.hpp>
#include <memory/heap.hpp>

namespace selftest::smp_memory {

    namespace paging = x86_64::paging;

    bool MemoryProbe::acquire(uint64_t value) {
    	tag = value;

    	for (unsigned i = 0; i < COUNT; ++i) {
    		if (!memory::physical::allocate_page(
    				pages[i]
    			)) {
    			return false;
    		}

    		auto* page =
    			reinterpret_cast<volatile uint64_t*>(
    				paging::DIRECT_MAP_OFFSET + pages[i]
    			);

    		page[0] = tag ^ i;
    		page[511] = ~(tag ^ i);

    		blocks[i] =
    			memory::heap::allocate(64 * (i + 1));

    		if (!blocks[i]) {
    			return false;
    		}

    		auto* block =
    			static_cast<volatile uint64_t*>(blocks[i]);

    		block[0] = ~(tag ^ i);
    		block[7] = tag ^ i;
    	}

    	return true;
    }

    bool MemoryProbe::finish() {
    	bool ok = true;

    	// Verify all allocations before releasing any.
    	for (unsigned i = 0; i < COUNT; ++i) {
    		if (pages[i]) {
    			auto* page =
    				reinterpret_cast<volatile uint64_t*>(
    					paging::DIRECT_MAP_OFFSET + pages[i]
    				);

    			if (page[0] != (tag ^ i) ||
    				page[511] != ~(tag ^ i)) {
    				ok = false;
    			}
    		}

    		if (blocks[i]) {
    			auto* block =
    				static_cast<volatile uint64_t*>(
    					blocks[i]
    				);

    			if (block[0] != ~(tag ^ i) ||
    				block[7] != (tag ^ i)) {
    				ok = false;
    			}
    		}
    	}

    	// Release everything, including partially acquired batches.
    	for (unsigned i = 0; i < COUNT; ++i) {
    		if (blocks[i] &&
    			!memory::heap::release(blocks[i])) {
    			ok = false;
    		}

    		if (pages[i] &&
    			!memory::physical::free_page(pages[i])) {
    			ok = false;
    		}
    	}

    	return ok;
    }

    bool run(uint32_t cpu) {
    	for (uint64_t round = 0; round < 32; ++round) {
    		MemoryProbe probe {};

    		const bool acquired = probe.acquire(
    			0xC0DE000000000000ull
    			| (uint64_t(cpu) << 32)
    			| (round << 8)
    		);

    		const bool intact = probe.finish();

    		if (!acquired || !intact) {
    			return false;
    		}
    	}

    	return true;
    }

}
