#pragma once

namespace boot {
    struct BootSnapshot;
}

namespace drivers::usb::xhci {

    void publish_device_memory(
        const boot::BootSnapshot& snapshot
    );

}