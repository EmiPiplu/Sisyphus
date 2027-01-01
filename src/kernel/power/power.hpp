#pragma once

namespace kernel::power {

    // Return an error if preflight fails.
    // Once a terminal power transition begins,
    // neither function returns.

    const char* reboot();
    const char* shutdown();

    // Read-only AML diagnostic.
    void s5info();

}