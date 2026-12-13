#include "exception_info.hpp"

#include <stdint.h>

namespace x86_64 {

    const char* exception_name(uint64_t vector) {
        switch (vector) {
            case 0:  return "Divide error (#DE)";
            case 1:  return "Debug exception (#DB)";
            case 2:  return "Non-maskable interrupt";
            case 3:  return "Breakpoint (#BP)";
            case 4:  return "Overflow (#OF)";
            case 5:  return "Bound range exceeded (#BR)";
            case 6:  return "Invalid opcode (#UD)";
            case 7:  return "Device not available (#NM)";
            case 8:  return "Double fault (#DF)";
            case 10: return "Invalid TSS (#TS)";
            case 11: return "Segment not present (#NP)";
            case 12: return "Stack segment fault (#SS)";
            case 13: return "General protection fault (#GP)";
            case 14: return "Page fault (#PF)";
            case 16: return "x87 floating-point exception (#MF)";
            case 17: return "Alignment check (#AC)";
            case 18: return "Machine check (#MC)";
            case 19: return "SIMD floating-point exception (#XM)";
            case 20: return "Virtualisation exception (#VE)";
            case 21: return "Control protection exception (#CP)";
            case 28: return "Hypervisor injection exception (#HV)";
            case 29: return "VMM communication exception (#VC)";
            case 30: return "Security exception (#SX)";
        }

        if (vector < 32) {
            return "Reserved processor exception";
        }

        return "Unexpected interrupt";
    }

}