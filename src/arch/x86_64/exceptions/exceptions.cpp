#include "exceptions.hpp"
#include "exception_frame.hpp"
#include "exception_info.hpp"
#include <kernel/panic/panic.hpp>

extern "C" [[noreturn]]
void sisyphus_exception_handler(
    const x86_64::ExceptionFrame* frame
) {
    kernel::panic(
        x86_64::exception_name(frame->vector),
        kernel::PanicCode::ProcessorException,
        frame
    );
}