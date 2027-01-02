#pragma once

namespace drivers::nvme {

    // BSP boot-time only.
    // Must execute before storage::block::seal().
    void register_block_devices();

}