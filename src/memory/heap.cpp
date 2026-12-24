
#include "heap.hpp"
#include "physical.hpp"
#include <kernel/sync/spinlock.hpp>
#include <arch/x86_64/paging/paging.hpp>
#include <kernel/panic/panic.hpp>

// Placement new for constructing objects in existing storage.
inline void* operator new(
    size_t,
    void* address
) noexcept {
    return address;
}

namespace memory::heap {

	static constinit kernel::sync::SpinLock heap_lock;

    static constexpr size_t ALIGNMENT = 16;
    static constexpr size_t PAGE_SIZE = 4096;

    static constexpr uint64_t HEAP_BASE =
        x86_64::paging::KERNEL_DYNAMIC_BASE
        + 0x200000ull;

    static constexpr size_t HEAP_CAPACITY =
        64 * 1024 * 1024;

    static constexpr uint64_t HEAP_LIMIT =
        HEAP_BASE + HEAP_CAPACITY;

    static constexpr size_t GROWTH_SIZE =
        4 * PAGE_SIZE;

    struct alignas(16) Block {
        size_t size;
        Block* next;
        bool free;
    };

    static_assert(sizeof(Block) == 32);

    static Block* head = nullptr;

    static uint64_t heap_end = HEAP_BASE;

    static bool ready = false;

    static void* payload(Block* block) {
        return reinterpret_cast<void*>(
            reinterpret_cast<uintptr_t>(block)
            + sizeof(Block)
        );
    }

    static void split(Block* block, size_t size) {
        if (block->size - size <
            sizeof(Block) + ALIGNMENT) {
            return;
        }

        auto* remainder = new (
            reinterpret_cast<void*>(
                reinterpret_cast<uintptr_t>(
                    payload(block)
                ) + size
            )
        ) Block {
            block->size - size - sizeof(Block),
            block->next,
            true
        };

        block->size = size;
        block->next = remainder;
    }

    static void merge_next(Block* block) {
        Block* next = block->next;

        if (block->free && next && next->free) {
            block->size += sizeof(Block) + next->size;
            block->next = next->next;
        }
    }

    static void rollback(uint64_t end) {
        while (end > heap_end) {
            end -= PAGE_SIZE;

            uint64_t physical = 0;

            if (!x86_64::paging::unmap_page(
                    end, physical
                )
                || !memory::physical::free_page(physical)) {

                kernel::panic(
                    "Heap expansion rollback failed",
                    kernel::PanicCode::HeapInitialisation
                );
            }
        }
    }

    static bool grow(size_t size) {
		if (!x86_64::paging::mutations_allowed()) {
			return false;
		}
        Block* last = head;

        while (last && last->next) {
            last = last->next;
        }

        size_t required = size + sizeof(Block);

        if (last && last->free) {
            if (last->size >= size) {
                return true;
            }

            required = size - last->size;
        }

        const size_t remaining =
            HEAP_LIMIT - heap_end;

        if (required > remaining) {
            return false;
        }

        size_t bytes =
            (required + PAGE_SIZE - 1)
            & ~(PAGE_SIZE - 1);

        if (bytes < GROWTH_SIZE) {
            bytes = GROWTH_SIZE;
        }

        if (bytes > remaining) {
            bytes = remaining;
        }
            uint64_t address = heap_end;

        const uint64_t end = heap_end + bytes;

        while (address < end) {
            uint64_t physical = 0;

            if (!memory::physical::allocate_page(
                physical
            )) {
                rollback(address);
                return false;
            }

            if (!x86_64::paging::map_page(
                address,
                physical
            )) {
                if (!memory::physical::free_page(
                    physical
                )) {
                    kernel::panic(
                        "Heap page release failed",
                        kernel::PanicCode::HeapInitialisation
                    );
                }

                rollback(address);
                return false;
            }

            address += PAGE_SIZE;
        }
        if (last && last->free) {
            last->size += bytes;
        } else {
            auto* block = new (
                reinterpret_cast<void*>(heap_end)
            ) Block {
                bytes - sizeof(Block),
                nullptr,
                true
            };

            if (last) {
                last->next = block;
            } else {
                head = block;
            }
        }

        heap_end = end;

        return true;
    }

    bool init() {
		kernel::sync::IrqSpinGuard guard(heap_lock);
        if (ready) {
            return false;
        }

        ready = grow(ALIGNMENT);

        return ready;
    }

	bool reserve_available(size_t size) {
		kernel::sync::IrqSpinGuard guard(heap_lock);

		if (!ready || !size ||
			size > HEAP_CAPACITY - sizeof(Block)) {
			return false;
		}

		size = (size + ALIGNMENT - 1)
			& ~(ALIGNMENT - 1);

		for (Block* block = head;
			block;
			block = block->next) {

			if (block->free && block->size >= size) {
				return true;
			}
		}

		return grow(size);
	}

    void* allocate(size_t size) {
		kernel::sync::IrqSpinGuard guard(heap_lock);
        if (!ready ||
            size == 0 ||
            size > HEAP_CAPACITY - sizeof(Block)) {
            return nullptr;
        }

        size = (size + ALIGNMENT - 1)
            & ~(ALIGNMENT - 1);

        for (;;) {
            for (Block* block = head;
                block;
                block = block->next) {

                if (!block->free ||
                    block->size < size) {
                    continue;
                }

                split(block, size);

                block->free = false;

                return payload(block);
            }

            if (!grow(size)) {
                return nullptr;
            }
        }
    }

    bool release(void* pointer) {
		kernel::sync::IrqSpinGuard guard(heap_lock);
        if (!pointer) {
            return true;
        }

        if (!ready) {
            return false;
        }

        Block* previous = nullptr;

        for (Block* block = head;
            block;
            block = block->next) {

            if (payload(block) == pointer) {
                if (block->free) {
                    return false;
                }

                block->free = true;

                merge_next(block);

                if (previous) {
                    merge_next(previous);
                }

                return true;
            }

            previous = block;
        }

        return false;
    }

    size_t mapped_bytes() {
		kernel::sync::IrqSpinGuard guard(heap_lock);
        return heap_end - HEAP_BASE;
    }

}