#include "vectors.hpp"
#include "interrupts.hpp"
#include "interrupt_guard.hpp"
#include <arch/x86_64/smp/panic_smp.hpp>

#include <kernel/panic/panic.hpp>

extern "C" [[noreturn]]
void sisyphus_exception_handler(
    const x86_64::ExceptionFrame* frame
);



namespace x86_64::interrupts {

    struct Binding {
		Handler handler;
		ControllerOps controller;
		ResumeSelector resume;
	};

    static Binding bindings[vectors::COUNT] {};

    bool install(
		uint8_t vector,
		Handler handler,
		ControllerOps controller,
		ResumeSelector resume
	) {
		if (vector < vectors::EXCEPTION_LIMIT ||
			!handler ||
			bindings[vector].handler) {
			return false;
		}

		bindings[vector] = {
			handler,
			controller,
			resume
		};

		return true;
	}

    bool remove(uint8_t vector) {
        if (vector < vectors::EXCEPTION_LIMIT ||
            !bindings[vector].handler) {
            return false;
        }

        bindings[vector] = {};

        return true;
    }

    ExceptionFrame* dispatch(ExceptionFrame* frame) {
        if (frame->vector == vectors::NMI && panic_smp::handle_nmi()) {
            return frame;
        }

		if (frame->vector < vectors::EXCEPTION_LIMIT) {
			sisyphus_exception_handler(frame);
		}

		if (frame->vector >= vectors::COUNT) {
			kernel::panic(
				"Invalid interrupt vector",
				kernel::PanicCode::ProcessorException,
				frame
			);
		}

		const uint8_t vector =
			static_cast<uint8_t>(frame->vector);

		const Binding binding = bindings[vector];

		if (!binding.handler) {
			kernel::panic(
				"Unhandled interrupt",
				kernel::PanicCode::ProcessorException,
				frame
			);
		}

		if (binding.controller.begin &&
			!binding.controller.begin(vector)) {
			return frame;
		}

		binding.handler(*frame);

		if (binding.controller.end) {
			binding.controller.end(vector);
		}

		// The interrupt has been serviced and acknowledged.
		// We may now choose a different execution context.
		if (binding.resume) {
			auto* next = binding.resume(frame);

			if (!next) {
				kernel::panic("Invalid resume frame");
			}

			return next;
		}

		// Resume the original thread.
		return frame;
	}


	bool attach_resume_selector(
		uint8_t vector,
		ResumeSelector resume
	) {
		InterruptGuard guard;

		if (vector < vectors::EXCEPTION_LIMIT ||
			!resume ||
			!bindings[vector].handler ||
			bindings[vector].resume) {

			return false;
		}

		bindings[vector].resume = resume;

		return true;
	}


}

extern "C"
x86_64::ExceptionFrame* sisyphus_interrupt_dispatch(
    x86_64::ExceptionFrame* frame
) {
    return x86_64::interrupts::dispatch(frame);
}