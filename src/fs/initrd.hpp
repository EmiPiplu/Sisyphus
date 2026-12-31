#pragma once

#include <stddef.h>
#include <stdint.h>

namespace initrd {

    struct File {
        const uint8_t* data;
        size_t size;
    };

    struct EntryView {
        const char* path;
        File file;
        bool directory;
    };

    using Visitor = bool (*)(const EntryView&, void*);

    // Visit the already validated, immutable archive.
    // A false visitor result aborts the traversal.
    bool visit(Visitor visitor, void* context);

    bool mount(
        const void* data,
        size_t size
    );

    bool available();

    bool find(
        const char* path,
        File& out
    );

}