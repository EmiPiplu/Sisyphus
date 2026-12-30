#pragma once

#include "device_memory.hpp"
#include "ports.hpp"

namespace drivers::usb::xhci {

    unsigned default_ep0_packet_size(
        const SupportedProtocol& protocol,
        unsigned speed_id
    );

    bool build_address_context(
        const Controller& c,
        unsigned port,
        unsigned speed_id,
        unsigned packet_size,
        memory::dma::Page& input,
        memory::dma::Page& ep0
    );

    bool verify_address_context(
        const Controller& c,
        const memory::dma::Page& output,
        const memory::dma::Page& ep0,
        unsigned port,
        unsigned speed_id,
        unsigned packet_size,
        unsigned& usb_address
    );

}