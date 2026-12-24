#pragma once

#include <stdint.h>

#include <arch/x86_64/exceptions/exception_frame.hpp>

namespace x86_64::interrupts {

    using Handler = void (*)(const ExceptionFrame&);

	using ResumeSelector =
		ExceptionFrame* (*)(ExceptionFrame*);

    struct ControllerOps {

        bool (*begin)(uint8_t vector) = nullptr;

        void (*end)(uint8_t vector) = nullptr;

    };

    bool install(
		uint8_t vector,
		Handler handler,
		ControllerOps controller = {},
		ResumeSelector resume = nullptr
	);

    bool remove(uint8_t vector);

	bool attach_resume_selector(
		uint8_t vector,
		ResumeSelector resume
	);

    bool self_test();

}