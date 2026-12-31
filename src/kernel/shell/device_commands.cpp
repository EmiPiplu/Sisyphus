#include "device_commands.hpp"

#include <drivers/pci/pci.hpp>
#include <drivers/usb/xhci/slots.hpp>
#include <fs/initrd.hpp>
#include <lib/printf.hpp>

namespace kernel::shell {

    namespace {

        namespace pci = drivers::pci;
        namespace xhci = drivers::usb::xhci;

        // ------------------------------------
        // Listing and pagination
        // ------------------------------------

        constexpr unsigned PAGE_ROWS = 16;

        struct Listing {
            unsigned page = 0;
            unsigned total = 0;

            bool include() {
                ++total;

                return !page
                    || (total - 1) / PAGE_ROWS + 1 == page;
            }

            void summary(const char* label) const {
                printf("%u %s\n", total, label);

                if (page) {
                    const unsigned pages =
                        total
                            ? (total - 1) / PAGE_ROWS + 1
                            : 0;

                    if (page > pages) {
                        printf(
                            "No entries on page %u (%u pages)\n",
                            page,
                            pages
                        );
                    } else {
                        printf(
                            "Page %u/%u\n",
                            page,
                            pages
                        );
                    }
                }
            }
        };

        bool parse_page(
            const char* args,
            Listing& listing
        ) {
            if (!*args) {
                return true;
            }

            unsigned page = 0;

            while (*args >= '0' && *args <= '9') {
                const unsigned digit =
                    unsigned(*args++ - '0');

                if (page > (UINT32_MAX - digit) / 10u) {
                    return false;
                }

                page = page * 10u + digit;
            }

            while (*args == ' ') {
                ++args;
            }

            if (*args || !page) {
                return false;
            }

            listing.page = page;

            return true;
        }

        // ------------------------------------
        // PCI / USB ID database parser
        // ------------------------------------

        struct IdDatabase {
            initrd::File file{};

            static int hex(uint8_t c) {
                if (c >= '0' && c <= '9') {
                    return c - '0';
                }

                if (c >= 'a' && c <= 'f') {
                    return c - 'a' + 10;
                }

                if (c >= 'A' && c <= 'F') {
                    return c - 'A' + 10;
                }

                return -1;
            }

            static bool read_id(
                const uint8_t* line,
                size_t length,
                uint16_t& id
            ) {
                if (length < 5
                    || (line[4] != ' '
                        && line[4] != '\t')) {

                    return false;
                }

                id = 0;

                for (unsigned i = 0; i < 4; ++i) {
                    const int digit = hex(line[i]);

                    if (digit < 0) {
                        return false;
                    }

                    id = uint16_t(
                        (id << 4) | unsigned(digit)
                    );
                }

                return true;
            }

            bool lookup(
                uint16_t vendor,
                uint16_t device,
                char (&name)[96]
            ) const {
                name[0] = '\0';

                bool in_vendor = false;

                size_t offset = 0;

                while (offset < file.size) {
                    const size_t begin = offset;

                    // Locate the end of this line.
                    while (offset < file.size
                        && file.data[offset] != '\n') {

                        ++offset;
                    }

                    const auto* line =
                        file.data + begin;

                    const size_t length =
                        offset - begin;

                    if (offset < file.size) {
                        ++offset;
                    }

                    // Ignore empty lines and comments.
                    if (!length
                        || line[0] == '#'
                        || line[0] == '\r') {

                        continue;
                    }

                    uint16_t id = 0;

                    if (line[0] != '\t') {
                        // A new vendor or another
                        // top-level section.

                        if (in_vendor) {
                            return false;
                        }

                        in_vendor =
                            read_id(line, length, id)
                            && id == vendor;

                        continue;
                    }

                    // One tab: device/product ID.
                    // Two tabs: subsystem/interface.

                    if (!in_vendor
                        || !read_id(
                            line + 1,
                            length - 1,
                            id
                        )
                        || id != device) {

                        continue;
                    }

                    // Initial tab and four hex digits.
                    size_t pos = 5;

                    while (pos < length
                        && (line[pos] == ' '
                            || line[pos] == '\t')) {

                        ++pos;
                    }

                    size_t n = 0;

                    while (pos < length
                        && n < sizeof(name) - 1) {

                        const auto c = line[pos++];

                        if (c == '\r') {
                            break;
                        }

                        // Our console currently uses
                        // printable ASCII.
                        name[n++] =
                            c >= 32 && c < 127
                                ? char(c)
                                : '?';
                    }

                    name[n] = '\0';

                    return n != 0;
                }

                return false;
            }
        };

        // ------------------------------------
        // PCI class descriptions
        // ------------------------------------

        const char* pci_class(
            const pci::Function& f
        ) {
            switch (f.class_code) {

                case 0x01:
                    if (f.subclass == 0x06) {
                        return "SATA controller";
                    }

                    if (f.subclass == 0x08) {
                        return "NVM controller";
                    }

                    return "Storage controller";

                case 0x02:
                    return "Network controller";

                case 0x03:
                    return "Display controller";

                case 0x04:
                    return "Multimedia controller";

                case 0x05:
                    return "Memory controller";

                case 0x06:
                    return "Bridge";

                case 0x07:
                    return "Communication controller";

                case 0x08:
                    return "System peripheral";

                case 0x09:
                    return "Input controller";

                case 0x0c:
                    if (f.subclass == 0x03) {
                        return f.programming_interface == 0x30
                            ? "xHCI controller"
                            : "USB controller";
                    }

                    if (f.subclass == 0x05) {
                        return "SMBus controller";
                    }

                    return "Serial bus controller";

                default:
                    return "Unknown PCI class";
            }
        }

        // ------------------------------------
        // USB class descriptions
        // ------------------------------------

        const char* usb_class(
            unsigned cls,
            unsigned sub,
            unsigned proto
        ) {
            switch (cls) {

                case 0x00:
                    return "Interface-defined USB device";

                case 0x01:
                    return "Audio";

                case 0x02:
                    return "Communications";

                case 0x03:
                    if (sub == 1 && proto == 1) {
                        return "Boot keyboard";
                    }

                    if (sub == 1 && proto == 2) {
                        return "Boot mouse";
                    }

                    return "HID";

                case 0x06:
                    return "Imaging";

                case 0x07:
                    return "Printer";

                case 0x08:
                    return "Mass storage";

                case 0x09:
                    return "Hub";

                case 0x0a:
                    return "CDC data";

                case 0x0e:
                    return "Video";

                case 0xef:
                    return "Miscellaneous USB device";

                case 0xff:
                    return "Vendor-specific USB device";

                default:
                    return "Unknown USB class";
            }
        }

        // ------------------------------------
        // PCI enumeration visitor
        // ------------------------------------

        struct PciListing {
            Listing listing{};
            IdDatabase ids{};
        };

        void print_pci(
            const pci::Function& f,
            void* context
        ) {
            auto& ctx =
                *static_cast<PciListing*>(context);

            if (!ctx.listing.include()) {
                return;
            }

            char name[96];

            const char* label =
                ctx.ids.lookup(
                    f.vendor_id,
                    f.device_id,
                    name
                )
                    ? name
                    : pci_class(f);

            const auto& a = f.address;

            printf(
                "%04x:%02x:%02x.%u "
                "%04x:%04x "
                "%02x%02x%02x %s\n",

                unsigned(a.segment),
                unsigned(a.bus),
                unsigned(a.device),
                unsigned(a.function),

                unsigned(f.vendor_id),
                unsigned(f.device_id),

                unsigned(f.class_code),
                unsigned(f.subclass),
                unsigned(f.programming_interface),

                label
            );
        }

    }

    // ----------------------------------------
    // lspci
    // ----------------------------------------

    void command_lspci(const char* args) {
        PciListing ctx{};

        if (!parse_page(args, ctx.listing)) {
            printf("Usage: lspci [page]\n");
            return;
        }

        initrd::find("pci.ids", ctx.ids.file);

        printf(
            "PCI segment 0 (pci.ids: %s)\n",

            ctx.ids.file.data
                ? "loaded"
                : "unavailable"
        );

        pci::enumerate(print_pci, &ctx);

        ctx.listing.summary("PCI functions");
    }

    // ----------------------------------------
    // lsusb
    // ----------------------------------------

    void command_lsusb(const char* args) {
        Listing listing{};
        IdDatabase ids{};

        if (!parse_page(args, listing)) {
            printf("Usage: lsusb [page]\n");
            return;
        }

        initrd::find("usb.ids", ids.file);

        printf(
            "USB root devices (usb.ids: %s)\n",

            ids.file.data
                ? "loaded"
                : "unavailable"
        );

        for (unsigned i = 0;
             i < xhci::count();
             ++i) {

            const auto* controller =
                xhci::controller_at(i);

            if (!controller) {
                continue;
            }

            for (unsigned p = 1;
                 p <= controller->max_ports;
                 ++p) {

                xhci::DeviceInfo d{};

                if (!xhci::device_info_at(i, p, d)) {
                    continue;
                }

                if (!listing.include()) {
                    continue;
                }

                const bool use_interface =
                    d.class_code == 0
                    && d.first_interface_known;

                const unsigned cls = use_interface
                    ? d.interface_class
                    : d.class_code;

                const unsigned sub = use_interface
                    ? d.interface_subclass
                    : d.subclass;

                const unsigned proto = use_interface
                    ? d.interface_protocol
                    : d.protocol;

                char name[96];

                const char* label =
                    ids.lookup(
                        d.vendor_id,
                        d.product_id,
                        name
                    )
                        ? name
                        : usb_class(cls, sub, proto);

                printf(
                    "C%u P%u A%u "
                    "%04x:%04x "
                    "%s=%02x/%02x/%02x "
                    "%s%s%s\n",

                    i,
                    p,
                    unsigned(d.address),

                    unsigned(d.vendor_id),
                    unsigned(d.product_id),

                    use_interface ? "IF" : "DC",

                    cls,
                    sub,
                    proto,

                    label,

                    d.keyboard_online
                        ? " [keyboard online]"
                        : "",

                    d.configuration_known
                        ? ""
                        : " [config unknown]"
                );
            }
        }

        listing.summary(
            "identified USB root devices"
        );
    }

}