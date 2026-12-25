#pragma once

#include <stdint.h>

namespace x86_64::paging::test_access {

    bool environment_ready();

    // Boot self-tests only. The callback must not
    // attempt to acquire the paging lock again.
    using LockedProbe = void (*)(uint32_t, uint32_t);

    void while_locked(
        LockedProbe probe,
        uint32_t index,
        uint32_t apic_id
    );

}
