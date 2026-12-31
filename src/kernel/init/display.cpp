#include "init.hpp"
#include <arch/x86_64/interrupts/vectors.hpp>
#include <config.hpp>
#include <tests/selftest.hpp>
#include <boot/sentinel/boot_snapshot.hpp>
#include <boot/sentinel/framebuffer.hpp>
#include <boot/sentinel/modules.hpp>
#include <fs/initrd.hpp>
#include <fs/initrd_fs.hpp>
#include <drivers/video/framebuffer.hpp>
#include <graphics/font.hpp>
#include <graphics/console.hpp>
#include <kernel/panic/panic.hpp>
#include <kernel/log/log.hpp>
#include <graphics/statusbar.hpp>

namespace kernel::init {

void resources(const boot::BootSnapshot& snapshot) {
    boot::Module module {};
    if (!boot::find_module(snapshot, 1, module)) {
        panic("Required initrd missing", PanicCode::InitrdInitialisation);
    }
    KLog(LogLevel::Debug, "Initrd: physical=%016llx virtual=%016llx size=%llu",
         static_cast<unsigned long long>(module.physical_start),
         static_cast<unsigned long long>(module.virtual_start),
         static_cast<unsigned long long>(module.size));

    if (!::initrd::mount(reinterpret_cast<const void*>(module.virtual_start),
                         module.size)) {
        panic("Failed to mount initrd", PanicCode::InitrdInitialisation);
    }
    KLog(LogLevel::Ok, "Initrd mounted");

	if (vfs::mount_initrd()) {
        KLog(
            LogLevel::Ok,
            "VFS: mounted /initrd"
        );
    } else {
        KLog(
            LogLevel::Warn,
            "VFS: initrd index or mount failed"
        );
    }

    ::initrd::File font {};
    if (!::initrd::find("fonts/font.psf", font)) {
        panic("Font missing from initrd", PanicCode::InitrdInitialisation);
    }
    KLog(LogLevel::Debug, "Font at %p (%zu bytes)",
         const_cast<void*>(static_cast<const void*>(font.data)), font.size);
    if (!graphics::font::load(font.data, font.size)) {
        panic("Failed to load PSF font", PanicCode::InitrdInitialisation);
    }
    KLog(LogLevel::Ok, "PSF font loaded (%ux%u)",
         graphics::font::width(), graphics::font::height());

    if constexpr (config::RUN_SELF_TESTS) {
        selftest::initrd();
    }
}

void display(const boot::BootSnapshot& snapshot) {
    if (!snapshot.framebuffer.payload) {
        KLog(LogLevel::Warn, "No framebuffer; continuing headless");
        return;
    }

    boot::FramebufferInfo fb {};
    if (!boot::decode_framebuffer(snapshot.framebuffer.payload,
                                  snapshot.framebuffer.length, fb) ||
        !graphics::init(fb)) {
        panic("Framebuffer initialisation failed", PanicCode::Unspecified);
    }
    KLog(LogLevel::Ok, "Framebuffer initialised (%ux%u, pitch %u)",
         fb.width, fb.height, fb.pitch);
    KLog(LogLevel::Debug, "Framebuffer virtual base: %016llx",
         static_cast<unsigned long long>(fb.virtual_base));

    if constexpr (config::RUN_GRAPHICS_DEMO) {
        selftest::graphics_demo();
    }

    const uint32_t bar_height =
        graphics::statusbar::preferred_height();

    if (!graphics::console::init(bar_height)) {
        KLog(LogLevel::Warn, "Console unavailable; continuing serial-only");
        return;
    }
    if (bar_height &&
        !graphics::statusbar::initialise()) {

        KLog(
            LogLevel::Warn,
            "Status bar unavailable"
        );
    }
    KLog(LogLevel::Ok, "Framebuffer console online (%ux%u cells)",
         graphics::console::columns(), graphics::console::rows());
}

}
