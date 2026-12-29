#include "sleep_types.hpp"

#include <stddef.h>

namespace acpi {

    namespace {

        struct Cursor {
            const uint8_t* p;
            const uint8_t* end;

            size_t remaining() const {
                return size_t(end - p);
            }

            bool byte(uint8_t& v) {
                if (p == end) {
                    return false;
                }

                v = *p++;

                return true;
            }

            bool skip(size_t n) {
                if (n > remaining()) {
                    return false;
                }

                p += n;

                return true;
            }
        };

        // Decode an AML PkgLength and isolate
        // its contents in a separate cursor.
        bool package(Cursor& c, Cursor& body) {
            const auto* start = c.p;

            uint8_t lead;

            if (!c.byte(lead)) {
                return false;
            }

            const unsigned extra = lead >> 6;

            if (extra && (lead & 0x30)) {
                return false;
            }

            uint32_t length =
                lead & (extra ? 0x0F : 0x3F);

            for (unsigned i = 0; i < extra; ++i) {
                uint8_t b;

                if (!c.byte(b)) {
                    return false;
                }

                length |=
                    uint32_t(b) << (4 + 8 * i);
            }

            if (length < extra + 1 ||
                length > size_t(c.end - start)) {

                return false;
            }

            body = {
                c.p,
                start + length
            };

            c.p = body.end;

            return true;
        }

        // Decode constant AML integers.
        bool integer(
            Cursor& c,
            uint64_t& value
        ) {
            uint8_t op;

            if (!c.byte(op)) {
                return false;
            }

            value = 0;

            unsigned bytes = 0;

            switch (op) {
                case 0x00: // Zero
                    return true;

                case 0x01: // One
                    value = 1;
                    return true;

                case 0xFF: // Ones
                    value = UINT64_MAX;
                    return true;

                case 0x0A: // Byte
                    bytes = 1;
                    break;

                case 0x0B: // Word
                    bytes = 2;
                    break;

                case 0x0C: // Dword
                    bytes = 4;
                    break;

                case 0x0E: // Qword
                    bytes = 8;
                    break;

                default:
                    return false;
            }

            for (unsigned i = 0; i < bytes; ++i) {
                uint8_t b;

                if (!c.byte(b)) {
                    return false;
                }

                value |= uint64_t(b) << (8 * i);
            }

            return true;
        }

        bool lead_char(uint8_t b) {
            return b == '_' ||
                (b >= 'A' && b <= 'Z');
        }

        // Decode an AML NameString.
        //
        // This reader only walks root namespace
        // term lists.
        bool name(
            Cursor& c,
            bool& s5,
            bool& root
        ) {
            s5 = false;
            root = false;

            uint8_t b;

            if (!c.byte(b)) {
                return false;
            }

            const bool absolute = b == 0x5C;

            if (absolute && !c.byte(b)) {
                return false;
            }

            unsigned segments = 1;

            if (b == 0x00) {
                root = absolute;
                return true;

            } else if (b == 0x2E) {
                segments = 2;

            } else if (b == 0x2F) {
                if (!c.byte(b) || !b) {
                    return false;
                }

                segments = b;

            } else {
                --c.p;
            }

            if (c.remaining() < 4 * segments) {
                return false;
            }

            s5 =
                segments == 1 &&
                c.p[0] == '_' &&
                c.p[1] == 'S' &&
                c.p[2] == '5' &&
                c.p[3] == '_';

            for (unsigned i = 0;
                 i < segments;
                 ++i) {

                if (!lead_char(c.p[0])) {
                    return false;
                }

                for (unsigned j = 1; j < 4; ++j) {
                    const auto ch = c.p[j];

                    if (!lead_char(ch) &&
                        !(ch >= '0' && ch <= '9')) {

                        return false;
                    }
                }

                c.p += 4;
            }

            return true;
        }

        bool skip_name(Cursor& c) {
            bool s5;
            bool root;

            return name(c, s5, root);
        }

        // Skip a statically understood data object.
        bool skip_value(Cursor& c) {
            Cursor trial = c;

            uint64_t ignored;

            if (integer(trial, ignored)) {
                c = trial;
                return true;
            }

            uint8_t op;

            if (!c.byte(op)) {
                return false;
            }

            // Null-terminated AML string.
            if (op == 0x0D) {
                uint8_t b;

                while (c.byte(b)) {
                    if (b == 0) {
                        return true;
                    }
                }

                return false;
            }

            // Buffer, Package, VarPackage.
            Cursor body {};

            return (
                op == 0x11 ||
                op == 0x12 ||
                op == 0x13
            ) && package(c, body);
        }

        bool sleep_package(
            Cursor& c,
            SleepTypes& out
        ) {
            uint8_t op;
            uint8_t count;

            Cursor body {};

            if (!c.byte(op) ||
                op != 0x12 ||
                !package(c, body) ||
                !body.byte(count) ||
                (count != 2 && count != 4)) {

                return false;
            }

            uint64_t a;
            uint64_t b;

            if (!integer(body, a) ||
                !integer(body, b) ||
                a > 7 ||
                b > 7) {

                return false;
            }

            for (unsigned i = 2; i < count; ++i) {
                uint64_t ignored;

                if (!integer(body, ignored)) {
                    return false;
                }
            }

            if (body.remaining()) {
                return false;
            }

            out = {
                uint8_t(a),
                uint8_t(b)
            };

            return true;
        }

        enum class Result {
            NotFound,
            Found,
            Unsupported
        };

        Result scan(
            Cursor c,
            SleepTypes& out,
            unsigned depth
        ) {
            if (depth > 8) {
                return Result::Unsupported;
            }

            while (c.remaining()) {
                uint8_t op;

                if (!c.byte(op)) {
                    return Result::Unsupported;
                }

                Cursor body {};

                bool s5;
                bool root;

                switch (op) {

                    case 0x08: // Name

                        if (!name(c, s5, root)) {
                            return Result::Unsupported;
                        }

                        if (s5) {
                            return sleep_package(c, out)
                                ? Result::Found
                                : Result::Unsupported;
                        }

                        if (!skip_value(c)) {
                            return Result::Unsupported;
                        }

                        break;

                    case 0x10: // Scope

                        if (!package(c, body) ||
                            !name(body, s5, root)) {

                            return Result::Unsupported;
                        }

                        // Descend only into the
                        // explicitly named root scope.
                        if (root) {
                            const auto result =
                                scan(body, out, depth + 1);

                            if (result != Result::NotFound) {
                                return result;
                            }
                        }

                        break;

                    case 0x14: // Method

                        if (!package(c, body)) {
                            return Result::Unsupported;
                        }

                        break;

                    case 0x06: // Alias

                        if (!skip_name(c) ||
                            !skip_name(c)) {

                            return Result::Unsupported;
                        }

                        break;

                    case 0x15: // External

                        if (!skip_name(c) ||
                            !c.skip(2)) {

                            return Result::Unsupported;
                        }

                        break;

                    case 0x5B: { // Extended opcode

                        uint8_t ext;

                        if (!c.byte(ext)) {
                            return Result::Unsupported;
                        }

                        switch (ext) {
                            case 0x81: // Field
                            case 0x82: // Device
                            case 0x83: // Processor
                            case 0x84: // PowerResource
                            case 0x85: // ThermalZone
                            case 0x86: // IndexField
                            case 0x87: // BankField

                                if (!package(c, body)) {
                                    return Result::Unsupported;
                                }

                                break;

                            case 0x01: // Mutex

                                if (!skip_name(c) ||
                                    !c.skip(1)) {

                                    return Result::Unsupported;
                                }

                                break;

                            case 0x02: // Event

                                if (!skip_name(c)) {
                                    return Result::Unsupported;
                                }

                                break;

                            case 0x80: { // OperationRegion

                                uint64_t ignored;

                                // Only constant operands
                                // are understood.
                                if (!skip_name(c) ||
                                    !c.skip(1) ||
                                    !integer(c, ignored) ||
                                    !integer(c, ignored)) {

                                    return Result::Unsupported;
                                }

                                break;
                            }

                            default:
                                return Result::Unsupported;
                        }

                        break;
                    }

                    case 0xA3: // Noop
                        break;

                    default:
                        return Result::Unsupported;
                }
            }

            return Result::NotFound;
        }

    }

    const char* read_s5(
        const Table& dsdt,
        SleepTypes& out
    ) {
        if (!dsdt.bytes || dsdt.length < 36) {
            return "Invalid DSDT";
        }

        const Cursor aml {
            dsdt.bytes + 36,
            dsdt.bytes + dsdt.length
        };

        switch (scan(aml, out, 0)) {
            case Result::Found:
                return nullptr;

            case Result::NotFound:
                return "Static root S5 package not found";

            default:
                return "Unsupported AML before or inside S5";
        }
    }

}