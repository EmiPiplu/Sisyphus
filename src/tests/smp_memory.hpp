#pragma once

#include <stdint.h>

namespace selftest::smp_memory {

	struct MemoryProbe {
		static constexpr unsigned COUNT = 4;

		uint64_t pages[COUNT] {};
		void* blocks[COUNT] {};

		uint64_t tag = 0;

		bool acquire(uint64_t value);
		bool finish();
	};

	bool run(uint32_t cpu);

}
