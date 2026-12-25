#include <arch/x86_64/interrupts/vectors.hpp>
#include "exception_info.hpp"

#include <stdint.h>

namespace x86_64 {

    const char* exception_name(uint64_t vector) {
        switch (vector) {
            case vectors::DIVIDE_ERROR:  return "Divide error (#DE)";
            case vectors::DEBUG:  return "Debug exception (#DB)";
            case vectors::NMI:  return "Non-maskable interrupt";
            case vectors::BREAKPOINT:  return "Breakpoint (#BP)";
            case vectors::OVERFLOW:  return "Overflow (#OF)";
            case vectors::BOUND_RANGE:  return "Bound range exceeded (#BR)";
            case vectors::INVALID_OPCODE:  return "Invalid opcode (#UD)";
            case vectors::DEVICE_UNAVAILABLE:  return "Device not available (#NM)";
            case vectors::DOUBLE_FAULT:  return "Double fault (#DF)";
            case vectors::INVALID_TSS: return "Invalid TSS (#TS)";
            case vectors::SEGMENT_NOT_PRESENT: return "Segment not present (#NP)";
            case vectors::STACK_FAULT: return "Stack segment fault (#SS)";
            case vectors::GENERAL_PROTECTION: return "General protection fault (#GP)";
            case vectors::PAGE_FAULT: return "Page fault (#PF)";
            case vectors::X87_FAULT: return "x87 floating-point exception (#MF)";
            case vectors::ALIGNMENT_CHECK: return "Alignment check (#AC)";
            case vectors::MACHINE_CHECK: return "Machine check (#MC)";
            case vectors::SIMD_FAULT: return "SIMD floating-point exception (#XM)";
            case vectors::VIRTUALISATION: return "Virtualisation exception (#VE)";
            case vectors::CONTROL_PROTECTION: return "Control protection exception (#CP)";
            case vectors::HYPERVISOR_INJECTION: return "Hypervisor injection exception (#HV)";
            case vectors::VMM_COMMUNICATION: return "VMM communication exception (#VC)";
            case vectors::SECURITY: return "Security exception (#SX)";
        }

        if (vector < vectors::EXCEPTION_LIMIT) {
            return "Reserved processor exception";
        }

        return "Unexpected interrupt";
    }

}