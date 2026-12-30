#pragma once

#include <stdint.h>

namespace memory::dma {

    inline constexpr uint64_t LIMIT_32BIT =
        1ull << 32;

    inline constexpr uint64_t LIMIT_64BIT =
        UINT64_MAX;

    struct Requester {
        uint16_t segment;
        uint16_t id;
    };

    enum class Backend : uint8_t {
        Unavailable,
        Direct
    };

    class Device;
    class Page;

    // BSP boot-time only, after ACPI and IOMMU discovery.
    void initialise();

    Device attach(
        Requester requester,
        unsigned address_bits
    );

    // Coherent, zeroed, single-page allocations.
    bool allocate_page(
        Page& page,
        const Device& device
    );

    // Only for memory never exposed to a running device.
    bool release_page(Page& page);

    bool self_test();

    class Device {
    public:
        bool ready() const {
            return backend_ != Backend::Unavailable;
        }

        const char* detail() const {
            return detail_;
        }

        Backend backend() const {
            return backend_;
        }

    private:
        friend Device attach(
            Requester,
            unsigned
        );

        friend bool allocate_page(
            Page&,
            const Device&
        );

        Requester requester_ {};

        Backend backend_ =
            Backend::Unavailable;

        const char* detail_ =
            "DMA device not attached";

        uint64_t limit_ = 0;
    };

    class Page {
    public:
        Page() = default;

        Page(const Page&) = delete;

        Page& operator=(const Page&) = delete;

        bool allocated() const {
            return physical_ != 0;
        }

        void* data() const {
            return cpu_;
        }

        // Zero denotes no usable DMA mapping.
        uint64_t device_address() const {
            return device_address_;
        }

    private:
        friend bool allocate_page(
            Page&,
            const Device&
        );

        friend bool release_page(Page&);

        uint64_t physical_ = 0;

        void* cpu_ = nullptr;

        uint64_t device_address_ = 0;

        Requester requester_ {};

        Backend backend_ =
            Backend::Unavailable;
    };

}