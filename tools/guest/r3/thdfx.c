/* Experimental SST-1 driver for the BeOS R3 PowerPC kernel. */
#include <Drivers.h>
#include <KernelExport.h>
#include <PCI.h>
#include <string.h>

enum {
    GET_BOARD = 0x64ff,
    READ_CONFIG = 0x6500,
    WRITE_CONFIG = 0x6501,
    PCI_COMMAND_REG = 4,
    MEMORY_ENABLE = 2,
    APERTURE_SIZE = 0x1000000
};

static const char *names[] = { "3dfx_0", NULL };
static pci_info board;
static long slot;
static area_id area = -1;
static int32 opened;
static long original_command;

static status_t open_card(const char *name, uint32 flags, void **cookie)
{
    if (atomic_or(&opened, 1)) return B_BUSY;
    *cookie = &board;
    return B_OK;
}

static status_t close_card(void *cookie)
{
    return B_OK;
}

static status_t free_card(void *cookie)
{
    /* Duplicated descriptors share the cookie until the final release. */
    atomic_and(&opened, 0);
    return B_OK;
}

static status_t lock_request(void *data, size_t size)
{
    area_info info;
    thread_info caller;
    area_id id;
    ulong offset;
    status_t result;
    if (!data || ((ulong)data & 3)) return B_BAD_VALUE;
    id = area_for(data);
    if (id < 0 || get_area_info(id, &info) != B_OK ||
        get_thread_info(find_thread(NULL), &caller) != B_OK ||
        info.team != caller.team || !(info.protection & B_WRITE_AREA))
        return B_BAD_VALUE;
    offset = (ulong)data - (ulong)info.address;
    if (offset >= info.size || size > info.size - offset) return B_BAD_VALUE;
    result = lock_memory(data, size, B_READ_DEVICE);
    if (result != B_OK) return result;
    if (area_for(data) != id) {
        unlock_memory(data, size, B_READ_DEVICE);
        return B_BAD_VALUE;
    }
    return B_OK;
}

static status_t config_request(uint32 op, uint32 *words)
{
    const uint32 offset = words[0];
    const uint32 size = words[1];
    if ((size != 1 && size != 2 && size != 4) ||
        (offset & (size - 1)) || offset > 256 - size)
        return B_BAD_VALUE;
    if (op == READ_CONFIG) {
        words[2] = read_pci_config(board.bus, board.device, board.function, offset, size);
        return B_OK;
    }
    /* The driver owns the command register. Glide can request memory decoding. */
    if (offset == PCI_COMMAND_REG && size == 2)
        return words[2] == (original_command | MEMORY_ENABLE) ? B_OK : B_BAD_VALUE;
    /* Glide also issues SST-1 video clock strobes at 0xc0 and 0xe0. */
    if (offset != 0xc0 && offset != 0xe0 && (offset < 0x40 || offset >= 0x4c))
        return B_BAD_VALUE;
    write_pci_config(board.bus, board.device, board.function, offset, size, words[2]);
    return B_OK;
}

static status_t control(void *cookie, uint32 op, void *data, size_t length)
{
    uint32 *words = data;
    size_t size;
    status_t result;
    switch (op) {
        case GET_BOARD: size = 140; break;
        case READ_CONFIG:
        case WRITE_CONFIG: size = 12; break;
        default: return B_BAD_VALUE;
    }
    /* R3 libroot passes zero for the size of private ioctls. */
    if (length && length < size) return B_BAD_VALUE;
    result = lock_request(data, size);
    if (result != B_OK) return result;
    if (op == GET_BOARD) {
        words[0] = 0x200;
        words[1] = slot;
        words[2] = area;
        words[3] = board.u.h0.base_registers[0];
        words[4] = board.u.h0.base_register_sizes[0];
        memset(words + 5, 0, 120);
        memcpy(words + 5, &board, sizeof(board) < 120 ? sizeof(board) : 120);
    } else {
        result = config_request(op, words);
    }
    unlock_memory(data, size, B_READ_DEVICE);
    return result;
}

static status_t no_read(void *cookie, off_t position, void *data, size_t *count)
{
    *count = 0;
    return B_ERROR;
}

static status_t no_write(void *cookie, off_t position, const void *data, size_t *count)
{
    *count = 0;
    return B_ERROR;
}

static device_hooks hooks = { open_card, close_card, free_card, control, no_read, no_write };

static void set_command(long command)
{
    write_pci_config(board.bus, board.device, board.function, PCI_COMMAND_REG, 2, command);
}

#pragma export on
status_t init_hardware(void)
{
    return B_OK;
}

status_t init_driver(void)
{
    void *mapped;
    for (slot = 0; slot < 256 && get_nth_pci_info(slot, &board) == B_OK; slot++) {
        if (board.vendor_id != 0x121a || board.device_id != 1) continue;
        if (!board.u.h0.base_registers[0] || board.u.h0.base_register_sizes[0] != APERTURE_SIZE)
            return B_ERROR;
        original_command = read_pci_config(board.bus, board.device, board.function,
                                           PCI_COMMAND_REG, 2);
        set_command(original_command | MEMORY_ENABLE);
        area = map_physical_memory("R3 Voodoo", (void *)board.u.h0.base_registers[0],
                                   APERTURE_SIZE, B_ANY_KERNEL_ADDRESS,
                                   B_READ_AREA | B_WRITE_AREA, &mapped);
        if (area < 0) {
            set_command(original_command);
            return area;
        }
        return B_OK;
    }
    return B_ERROR;
}

void uninit_driver(void)
{
    if (area >= 0) {
        delete_area(area);
        area = -1;
        set_command(original_command);
    }
}

const char **publish_devices(void)
{
    return names;
}

device_hooks *find_device(const char *name)
{
    return strcmp(name, names[0]) == 0 ? &hooks : NULL;
}
#pragma export reset
