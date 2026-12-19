#include "core/machine.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "%d: %s\n", __LINE__, #expr); ++failures; } \
} while (0)

static void select_register(pci_bus *bus, unsigned devnum, unsigned reg)
{
    /* CF8 receives PCI's little-endian bus number, device number and register. */
    CHECK(pci_io_write(bus, 0xcf8, 4, (reg << 24) | (devnum << 16) | 0x80));
}

static uint32_t config_data(pci_bus *bus)
{
    uint32_t value = 0;
    CHECK(pci_io_read(bus, 0xcfc, 4, 0, &value));
    return value;
}

int main(void)
{
    static machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) return EXIT_FAILURE;
    pci_bus *bus = &m.pci;
    static const struct {
        unsigned devnum;
        uint32_t vendor_device;
    } board[] = {
        {0x00, 0x57100100}, /* MPC105 */
        {0x58, 0x86808404}, /* ISA bridge */
        {0x60, 0x00100100}, /* NCR53c810 */
        {0x68, 0x1310a800}, /* Cirrus */
        {0x70, UINT32_MAX},
        {0x80, UINT32_MAX},
    };
    for (size_t i = 0; i < sizeof board / sizeof *board; ++i) {
        select_register(bus, board[i].devnum, 0);
        CHECK(config_data(bus) == board[i].vendor_device);
    }

    select_register(bus, 0x68, 0x10);
    CHECK(pci_io_write(bus, 0xcfc, 4, UINT32_MAX));
    CHECK(config_data(bus) == 0x080000ff);
    CHECK(pci_select_s3(bus) == 0);
    select_register(bus, 0x68, 0);
    CHECK(config_data(bus) == 0x3353c088);
    select_register(bus, 0x68, 0x10);
    CHECK(pci_io_write(bus, 0xcfc, 4, UINT32_MAX));
    CHECK(config_data(bus) == 0x000080ff);

    CHECK(machine_enable_voodoo(&m, 2) == 0);
    CHECK(machine_enable_bbvideo(&m) == 0);
    select_register(bus, 0x70, 0);
    CHECK(config_data(bus) == 0x1a120100);
    select_register(bus, 0x70, 0x0c);
    CHECK((config_data(bus) & 0xffffu) == 0);
    select_register(bus, 0x80, 0);
    CHECK(config_data(bus) == 0xbebe0100);
    select_register(bus, 0x80, 0x0c);
    CHECK((config_data(bus) & 0x0000ffffu) == 0);
    select_register(bus, 0x70, 0x10);
    CHECK(pci_io_write(bus, 0xcfc, 4, UINT32_MAX));
    CHECK(config_data(bus) == 0x080000ff);

    select_register(bus, 0x70, 0x4c);
    CHECK(config_data(bus) == 0x7ff0ff0f);
    CHECK(pci_io_write(bus, 0xcfc, 4, UINT32_MAX));
    CHECK(config_data(bus) == 0x7ff0ff0f);
    voodoo_write(&m.voodoo, 0x128, 4, 0x01000000, 0, 2);
    CHECK(config_data(bus) == 0xfff3ff1f);

    uint8_t byte;
    CHECK(pci_cfg_read(bus, 0xc0000068, &byte) && byte == 0x33);
    CHECK(!pci_cfg_read(bus, 0xc0000070, &byte));
    CHECK(pci_io_write(bus, 0xcf8, 4, 0));
    CHECK(config_data(bus) == UINT32_MAX);

    machine_free(&m);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
