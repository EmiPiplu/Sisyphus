#include "selftest.hpp"
#include <fs/initrd.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>

namespace selftest {

void initrd() {
    ::initrd::File file {};

    if (::initrd::find("nonexistent.txt", file) ||
        ::initrd::find("fonts", file) ||
        ::initrd::find("fonts/font", file)) {
        kernel::panic(
            "Initrd lookup rejection test failed",
            kernel::PanicCode::InitrdInitialisation
        );
    }

    kernel::KLog(kernel::LogLevel::Ok, "Initrd self-test passed");
}

}
