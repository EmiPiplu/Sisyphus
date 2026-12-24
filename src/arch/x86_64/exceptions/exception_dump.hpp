#pragma once

namespace x86_64 {

    struct ExceptionFrame;

    void dump_exception(
        const ExceptionFrame& frame
    );

}