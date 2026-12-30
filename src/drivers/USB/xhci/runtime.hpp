#pragma once

namespace drivers::usb::xhci {

    // BSP idle context, after scheduler
    // preemption has been enabled.
    void start_service();

}