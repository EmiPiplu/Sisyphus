#pragma once

#include <stdint.h>

namespace x86_64 {
    struct ExceptionFrame;
}

namespace kernel {

    enum class PanicCode : uint32_t {
        Unspecified                  = 0x00000000,
        GdtInitialisation            = 0x00000001,
        IdtInitialisation            = 0x00000002,
        InvalidBootProtocol          = 0x00000003,
        UnexpectedKernelReturn       = 0x00000004,
        ProcessorException           = 0x00000005,
        TssInitialisation            = 0x00000006,
        PagingInitialisation         = 0x00000007,
        PhysicalMemoryInitialisation = 0x00000008,
        HeapInitialisation           = 0x00000009,
        InitrdInitialisation         = 0x0000000A,
		ApicInitialisation 			 = 0x0000000B,
		PicInitialisation 			 = 0x0000000C,
		IoApicInitialisation 		 = 0x0000000D,
    };

    [[noreturn]]
    void panic(
        const char* message,
        PanicCode code = PanicCode::Unspecified,
        const x86_64::ExceptionFrame* frame = nullptr,
        const char* file = __builtin_FILE(),
        unsigned line = __builtin_LINE(),
        const char* function = __builtin_FUNCTION()
    );

}