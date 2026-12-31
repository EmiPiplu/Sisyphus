#pragma once

namespace vfs {

    // Boot-time only, after initrd::mount.
    bool mount_initrd();

}