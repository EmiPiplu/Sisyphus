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

        bool encoded_length(
            Cursor& c,
            uint32_t& length
        ) {
            uint8_t lead;

            if (!c.byte(lead)) {
                return false;
            }

            const unsigned extra = lead >> 6;

            if (extra && (lead & 0x30)) {
                return false;
            }

            length =
                lead & (extra ? 0x0F : 0x3F);

            for (unsigned i = 0; i < extra; ++i) {
                uint8_t b;

                if (!c.byte(b)) {
                    return false;
                }

                length |=
                    uint32_t(b) << (4 + 8 * i);
            }

            return true;
        }

        bool package(
            Cursor& c,
            Cursor& body
        ) {
            const auto* start = c.p;

            uint32_t length;

            if (!encoded_length(c, length)
                || length < size_t(c.p - start)
                || length > size_t(c.end - start)) {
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
            bool& root,
            uint32_t* single = nullptr
        ) {
            if (single) {
                *single = 0;
            }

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
                segments == 1
                && c.p[0] == '_'
                && c.p[1] == 'S'
                && c.p[2] == '5'
                && c.p[3] == '_';

            for (
                unsigned i = 0;
                i < segments;
                ++i
            ) {
                if (!lead_char(c.p[0])) {
                    return false;
                }

                for (unsigned j = 1; j < 4; ++j) {
                    const auto ch = c.p[j];

                    if (!lead_char(ch)
                        && !(ch >= '0' && ch <= '9')) {
                        return false;
                    }
                }

                if (single && segments == 1) {
                    *single =
                        uint32_t(c.p[0])
                        | (uint32_t(c.p[1]) << 8)
                        | (uint32_t(c.p[2]) << 16)
                        | (uint32_t(c.p[3]) << 24);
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

		struct DataNames {
            uint32_t keys[2048]{};

            size_t count = 0;

            bool contains(uint32_t key) const {
                if (!key) {
                    return false;
                }

                for (size_t i = 0; i < count; ++i) {
                    if (keys[i] == key) {
                        return true;
                    }
                }

                return false;
            }

            bool add(uint32_t key) {
                if (!key || contains(key)) {
                    return true;
                }

                if (count == sizeof(keys) / sizeof(keys[0])) {
                    return false;
                }

                keys[count++] = key;

                return true;
            }
        };

        bool skip_integer_operand(
            Cursor& c,
            const DataNames& names
        ) {
            Cursor trial = c;

            uint64_t ignored;

            if (integer(trial, ignored)) {
                c = trial;
                return true;
            }

            trial = c;

            bool s5;
            bool root;

            uint32_t key;

            if (!name(trial, s5, root, &key)
                || !names.contains(key)) {
                return false;
            }

            c = trial;

            return true;
        }

		bool field_names(
            Cursor body,
            uint8_t ext,
            DataNames& names
        ) {
            // OperationRegion or index-register name.
            if (!skip_name(body)) {
                return false;
            }

            // IndexField and BankField have a second name.
            if (
                (ext == 0x86 || ext == 0x87)
                && !skip_name(body)
            ) {
                return false;
            }

            // BankField additionally has a bank-value operand.
            if (
                ext == 0x87
                && !skip_integer_operand(body, names)
            ) {
                return false;
            }

            // FieldFlags.
            if (!body.skip(1)) {
                return false;
            }

            while (body.remaining()) {
                uint8_t op;

                if (!body.byte(op)) {
                    return false;
                }

                uint32_t bits;

                switch (op) {

                    case 0x00: // ReservedField

                        if (!encoded_length(body, bits)) {
                            return false;
                        }

                        break;

                    case 0x01: // AccessField

                        if (!body.skip(2)) {
                            return false;
                        }

                        break;

                    case 0x02: // ConnectField

                        if (!body.remaining()) {
                            return false;
                        }

                        if (*body.p == 0x11) {
                            ++body.p;

                            Cursor buffer{};

                            if (!package(body, buffer)) {
                                return false;
                            }

                        } else if (!skip_name(body)) {
                            return false;
                        }

                        break;

                    case 0x03: // ExtendedAccessField

                        if (!body.skip(3)) {
                            return false;
                        }

                        break;

                    default: { // NamedField

                        if (!lead_char(op)) {
                            return false;
                        }

                        --body.p;

                        bool s5;
                        bool root;

                        uint32_t key;

                        if (!name(body, s5, root, &key)
                            || !key
                            || !encoded_length(body, bits)
                            || !names.add(key)) {

                            return false;
                        }

                        break;
                    }
                }
            }

            return true;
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
            unsigned depth,
            const uint8_t* base,
            SleepScanReport& report,
            DataNames& names
        ) {
            if (depth > 8) {
                report = {
                    uint32_t(c.p - base),
                    uint32_t(c.p - base),
                    "AML nesting limit reached"
                };

                return Result::Unsupported;
            }

            while (c.remaining()) {
                const auto* term = c.p;

                const auto fail = [&](
                    const char* reason,
                    const uint8_t* operand
                ) {
                    report = {
                        uint32_t(term - base),
                        uint32_t(operand - base),
                        reason
                    };

                    return Result::Unsupported;
                };

                uint8_t op;

                if (!c.byte(op)) {
                    return fail("Missing opcode", term);
                }

                Cursor body{};

                bool s5;
                bool root;

                switch (op) {

                    case 0x08: { // Name
                        const auto* operand = c.p;

                        uint32_t key;

                        if (!name(c, s5, root, &key)) {
                            return fail(
                                "Invalid NameString",
                                operand
                            );
                        }

                        operand = c.p;

                        if (s5) {
                            if (!sleep_package(c, out)) {
                                return fail(
                                    "Unsupported S5 package",
                                    operand
                                );
                            }

                            report = {
                                uint32_t(term - base),
                                uint32_t(operand - base),
                                "Static S5 package"
                            };

                            return Result::Found;
                        }

                        Cursor trial = c;

                        uint64_t ignored;

                        if (integer(trial, ignored)) {
                            if (!names.add(key)) {
                                return fail(
                                    "Data name inventory full",
                                    operand
                                );
                            }

                            c = trial;

                        } else if (!skip_value(c)) {
                            return fail(
                                "Unsupported Name initializer",
                                operand
                            );
                        }

                        break;
                    }

                    case 0x10: { // Scope
                        const auto* operand = c.p;

                        if (!package(c, body)) {
                            return fail(
                                "Invalid Scope length",
                                operand
                            );
                        }

                        operand = body.p;

                        if (!name(body, s5, root)) {
                            return fail(
                                "Invalid Scope name",
                                operand
                            );
                        }

                        if (root) {
                            const auto result = scan(
                                body,
                                out,
                                depth + 1,
                                base,
                                report,
                                names
                            );

                            if (result != Result::NotFound) {
                                return result;
                            }
                        }

                        break;
                    }

                    case 0x14: // Method

                        if (!package(c, body)) {
                            return fail(
                                "Invalid Method length",
                                term + 1
                            );
                        }

                        break;

                    case 0x06: { // Alias
                        const auto* operand = c.p;

                        if (!skip_name(c)) {
                            return fail(
                                "Invalid Alias source",
                                operand
                            );
                        }

                        operand = c.p;

                        if (!skip_name(c)) {
                            return fail(
                                "Invalid Alias target",
                                operand
                            );
                        }

                        break;
                    }

                    case 0x15: { // External
                        const auto* operand = c.p;

                        if (!skip_name(c)) {
                            return fail(
                                "Invalid External name",
                                operand
                            );
                        }

                        operand = c.p;

                        if (!c.skip(2)) {
                            return fail(
                                "Truncated External descriptor",
                                operand
                            );
                        }

                        break;
                    }

                    case 0xA0: { // If
                        const auto* operand = c.p;

                        if (!package(c, body)) {
                            return fail(
                                "Invalid If length",
                                operand
                            );
                        }

                        operand = body.p;

                        uint64_t predicate;

                        if (!integer(body, predicate)) {
                            return fail(
                                "Nonconstant If predicate",
                                operand
                            );
                        }

                        Cursor otherwise{};

                        bool has_else = false;

                        if (c.remaining() && *c.p == 0xA1) {
                            ++c.p;

                            operand = c.p;

                            if (!package(c, otherwise)) {
                                return fail(
                                    "Invalid Else length",
                                    operand
                                );
                            }

                            has_else = true;
                        }

                        if (predicate || has_else) {
                            const auto result = scan(
                                predicate ? body : otherwise,
                                out,
                                depth + 1,
                                base,
                                report,
                                names
                            );

                            if (result != Result::NotFound) {
                                return result;
                            }
                        }

                        break;
                    }

                    case 0x5B: { // Extended opcode
                        uint8_t ext;

                        if (!c.byte(ext)) {
                            return fail(
                                "Missing extended opcode",
                                c.p
                            );
                        }

                        const auto* operand = c.p;

                        switch (ext) {

                            case 0x81: // Field
                            case 0x86: // IndexField
                            case 0x87: // BankField

                                if (!package(c, body)
                                    || !field_names(
                                        body,
                                        ext,
                                        names
                                    )) {

                                    return fail(
                                        "Unsupported Field declaration",
                                        operand
                                    );
                                }

                                break;

                            case 0x82: // Device
                            case 0x83: // Processor
                            case 0x84: // PowerResource
                            case 0x85: // ThermalZone

                                if (!package(c, body)) {
                                    return fail(
                                        "Invalid extended package length",
                                        operand
                                    );
                                }

                                break;

                            case 0x01: // Mutex

                                if (!skip_name(c)
                                    || !c.skip(1)) {

                                    return fail(
                                        "Invalid Mutex descriptor",
                                        operand
                                    );
                                }

                                break;

                            case 0x02: // Event

                                if (!skip_name(c)) {
                                    return fail(
                                        "Invalid Event name",
                                        operand
                                    );
                                }

                                break;

                            case 0x80: { // OperationRegion

                                if (!skip_name(c)
                                    || !c.skip(1)) {

                                    return fail(
                                        "Invalid OperationRegion header",
                                        operand
                                    );
                                }

                                operand = c.p;

                                if (!skip_integer_operand(c, names)) {
                                    return fail(
                                        "Unsupported OperationRegion offset operand",
                                        operand
                                    );
                                }

                                operand = c.p;

                                if (!skip_integer_operand(c, names)) {
                                    return fail(
                                        "Unsupported OperationRegion length operand",
                                        operand
                                    );
                                }

                                break;
                            }

                            default:
                                return fail(
                                    "Unsupported extended opcode",
                                    term + 1
                                );
                        }

                        break;
                    }

                    case 0xA3: // Noop
                        break;

                    default:
                        return fail(
                            "Unsupported root-level opcode",
                            term
                        );
                }
            }

            return Result::NotFound;
        }

	}

    const char* read_s5(
        const Table& dsdt,
        SleepTypes& out,
        SleepScanReport* report
    ) {
        SleepScanReport local{};

        if (report) {
            *report = local;
        }

        if (!dsdt.bytes || dsdt.length < 36) {
            return "Invalid DSDT";
        }

        const Cursor aml{
            dsdt.bytes + 36,
            dsdt.bytes + dsdt.length
        };

        DataNames names{};

        const auto result = scan(
            aml,
            out,
            0,
            dsdt.bytes,
            local,
            names
        );

        if (report) {
            *report = local;
        }

        switch (result) {
            case Result::Found:
                return nullptr;

            case Result::NotFound:
                return "Static root S5 package not found";

            default:
                return "Unsupported AML before or inside S5";
        }
    }



}