/* 8042 controller, keyboard and auxiliary device responses. */
#include "core/kbc.h"
#include <string.h>

void kbc_reset(kbc_dev *k)
{
    if (!k) return;
    memset(k, 0, sizeof *k);
    k->cmd_byte = KBC_RESET_CMD_BYTE;
    k->status = KBC_RESET_STATUS;
    k->scanning = 1;
    k->scan_set = 2;
    k->output_port = 1;
}

static void deliver_output(kbc_dev *k)
{
    k->status &= ~(KBC_STATUS_OBF | KBC_STATUS_AUX);
    if (k->q_count) {
        k->status |= KBC_STATUS_OBF;
        if (k->source[k->q_head] == 1) k->status |= KBC_STATUS_AUX;
    }
}

static void update_output(kbc_dev *k)
{
    if (!k->clock_hz) {
        deliver_output(k);
    } else if (k->q_count && !(k->status & KBC_STATUS_OBF) && !k->output_clocks) {
        k->output_clocks = (k->clock_hz + 9999) / 10000;
    }
}

static int queue_byte(kbc_dev *k, uint8_t value, uint8_t source)
{
    if (k->q_count == KBC_QUEUE_MAX) {
        k->dropped++;
        return 0;
    }
    const unsigned tail = (k->q_head + k->q_count) % KBC_QUEUE_MAX;
    k->queue[tail] = value;
    k->source[tail] = source;
    k->q_count++;
    update_output(k);
    return 1;
}

/* Host key identifiers use set 1, including the codes following E0.
 * In set 2 the overlapping base and extended keys share their low byte. */
static const uint8_t set2_from_host[128] = {
    [0x01] = 0x76, [0x02] = 0x16, [0x03] = 0x1e, [0x04] = 0x26,
    [0x05] = 0x25, [0x06] = 0x2e, [0x07] = 0x36, [0x08] = 0x3d,
    [0x09] = 0x3e, [0x0a] = 0x46, [0x0b] = 0x45, [0x0c] = 0x4e,
    [0x0d] = 0x55, [0x0e] = 0x66, [0x0f] = 0x0d, [0x10] = 0x15,
    [0x11] = 0x1d, [0x12] = 0x24, [0x13] = 0x2d, [0x14] = 0x2c,
    [0x15] = 0x35, [0x16] = 0x3c, [0x17] = 0x43, [0x18] = 0x44,
    [0x19] = 0x4d, [0x1a] = 0x54, [0x1b] = 0x5b, [0x1c] = 0x5a,
    [0x1d] = 0x14, [0x1e] = 0x1c, [0x1f] = 0x1b, [0x20] = 0x23,
    [0x21] = 0x2b, [0x22] = 0x34, [0x23] = 0x33, [0x24] = 0x3b,
    [0x25] = 0x42, [0x26] = 0x4b, [0x27] = 0x4c, [0x28] = 0x52,
    [0x29] = 0x0e, [0x2a] = 0x12, [0x2b] = 0x5d, [0x2c] = 0x1a,
    [0x2d] = 0x22, [0x2e] = 0x21, [0x2f] = 0x2a, [0x30] = 0x32,
    [0x31] = 0x31, [0x32] = 0x3a, [0x33] = 0x41, [0x34] = 0x49,
    [0x35] = 0x4a, [0x36] = 0x59, [0x37] = 0x7c, [0x38] = 0x11,
    [0x39] = 0x29, [0x3a] = 0x58, [0x3b] = 0x05, [0x3c] = 0x06,
    [0x3d] = 0x04, [0x3e] = 0x0c, [0x3f] = 0x03, [0x40] = 0x0b,
    [0x41] = 0x83, [0x42] = 0x0a, [0x43] = 0x01, [0x44] = 0x09,
    [0x45] = 0x77, [0x46] = 0x7e, [0x47] = 0x6c, [0x48] = 0x75,
    [0x49] = 0x7d, [0x4a] = 0x7b, [0x4b] = 0x6b, [0x4c] = 0x73,
    [0x4d] = 0x74, [0x4e] = 0x79, [0x4f] = 0x69, [0x50] = 0x72,
    [0x51] = 0x7a, [0x52] = 0x70, [0x53] = 0x71, [0x56] = 0x61,
    [0x57] = 0x78, [0x58] = 0x07, [0x5b] = 0x1f, [0x5c] = 0x27,
    [0x5d] = 0x2f,
};

int kbc_inject(kbc_dev *k, uint8_t scancode)
{
    if (!k || !k->scanning || (k->cmd_byte & 0x10)) return 0;
    if ((k->cmd_byte & 0x40) || (k->clock_hz && k->scan_set == 1)) {
        if (scancode == 0xf0) { k->break_pending = 1; return 1; }
        if (scancode != 0xe0 && k->break_pending) {
            scancode |= 0x80;
            k->break_pending = 0;
        }
    } else if (k->clock_hz && k->scan_set == 2 &&
               scancode < sizeof set2_from_host && set2_from_host[scancode]) {
        scancode = set2_from_host[scancode];
    }
    if (!queue_byte(k, scancode, 0)) return 0;
    k->injected++;
    return 1;
}

void kbc_boot_f1(kbc_dev *k, int release)
{
    if (!k->scanning || (k->cmd_byte & 0x10) || k->q_count > KBC_QUEUE_MAX - 2) return;
    if ((k->cmd_byte & 0x40) || (k->clock_hz && k->scan_set == 1))
        queue_byte(k, release ? 0xbb : 0x3b, 0);
    else {
        if (release) queue_byte(k, 0xf0, 0);
        queue_byte(k, 0x05, 0);
    }
}

int kbc_ctrl_alt_delete(kbc_dev *k)
{
    static const uint8_t set1[] = {0x1d, 0x38, 0xe0, 0x53, 0xe0, 0xd3, 0xb8, 0x9d};
    static const uint8_t set2[] = {0x14, 0x11, 0xe0, 0x71, 0xe0, 0xf0, 0x71,
                                    0xf0, 0x11, 0xf0, 0x14};
    const int translated = (k->cmd_byte & 0x40) || (k->clock_hz && k->scan_set == 1);
    const uint8_t *bytes = translated ? set1 : set2;
    const unsigned count = translated ? sizeof set1 : sizeof set2;
    if (!k->scanning || (k->cmd_byte & 0x10) || (unsigned)k->q_count + count > KBC_QUEUE_MAX)
        return 0;
    for (unsigned i = 0; i < count; ++i) queue_byte(k, bytes[i], 0);
    k->break_pending = 0;
    k->injected += count;
    return 1;
}

int kbc_mouse(kbc_dev *k, int dx, int dy, unsigned buttons)
{
    if (!k->aux_enabled || (k->cmd_byte & 0x20) || k->q_count > KBC_QUEUE_MAX - 3) return 0;
    const unsigned status = 8 | (buttons & 7) | (dx < 0 ? 0x10 : 0) | (dy < 0 ? 0x20 : 0);
    queue_byte(k, (uint8_t)status, 1);
    queue_byte(k, (uint8_t)dx, 1);
    queue_byte(k, (uint8_t)dy, 1);
    return 1;
}

int kbc_irq(const kbc_dev *k, int aux)
{
    if (!(k->status & KBC_STATUS_OBF) || !k->q_count || k->source[k->q_head] != aux)
        return 0;
    /* The BeBox firmware clears bit 1 even when IRQ12 is in use. */
    if (aux && k->clock_hz) return !(k->cmd_byte & 0x20);
    return (k->cmd_byte & (1u << aux)) != 0;
}

int kbc_pending(const kbc_dev *k)
{
    return k ? k->q_count : 0;
}

int kbc_claims(uint16_t port)
{
    return port == KBC_PORT_DATA || port == KBC_PORT_STATUS || port == KBC_PORT_CMD;
}

static void keyboard_command(kbc_dev *k, uint8_t value)
{
    if (k->keyboard_parameter) {
        const uint8_t command = k->keyboard_parameter;
        k->keyboard_parameter = 0;
        queue_byte(k, 0xfa, 0);
        if (command == 0xf0) {
            if (value) k->scan_set = value;
            else queue_byte(k, (k->cmd_byte & 0x40) && k->scan_set == 2 ? 0x41 : k->scan_set, 0);
        }
        return;
    }
    if (value == 0xee) { queue_byte(k, value, 0); return; }
    queue_byte(k, 0xfa, 0);
    switch (value) {
    case 0xed: case 0xf0: case 0xf3: k->keyboard_parameter = value; break;
    case 0xf2:
        queue_byte(k, 0xab, 0);
        queue_byte(k, (k->cmd_byte & 0x40) ? 0x41 : 0x83, 0);
        break;
    case 0xf4: case 0xf6: k->scanning = 1; break;
    case 0xf5: k->scanning = 0; break;
    case 0xff:
        k->scanning = 1;
        k->scan_set = 2;
        queue_byte(k, 0xaa, 0);
        break;
    }
}

static void auxiliary_command(kbc_dev *k, uint8_t value)
{
    queue_byte(k, 0xfa, 1);
    if (k->aux_parameter) { k->aux_parameter = 0; return; }
    switch (value) {
    case 0xe8: case 0xf3: k->aux_parameter = 1; break;
    case 0xe9:
        queue_byte(k, k->aux_enabled ? 0x20 : 0, 1);
        queue_byte(k, 2, 1);
        queue_byte(k, 100, 1);
        break;
    case 0xeb:
        queue_byte(k, 8, 1);
        queue_byte(k, 0, 1);
        queue_byte(k, 0, 1);
        break;
    case 0xf2: queue_byte(k, 0, 1); break;
    case 0xf4: k->aux_enabled = 1; break;
    case 0xf5: case 0xf6: k->aux_enabled = 0; break;
    case 0xff:
        k->aux_enabled = 0;
        queue_byte(k, 0xaa, 1);
        queue_byte(k, 0, 1);
        break;
    }
}

static void process_input(kbc_dev *k, uint16_t port, uint8_t val)
{
    k->writes++;
    if (port == KBC_PORT_STATUS) { k->nmi_status = val; return; }
    if (port == KBC_PORT_CMD) {
        k->status |= KBC_STATUS_A2;
        k->pending_cmd = 0;
        switch (val) {
        case 0x20: queue_byte(k, k->cmd_byte, 2); break;
        case 0x60: case 0xd1: case 0xd2: case 0xd3: case 0xd4: k->pending_cmd = val; break;
        case 0xa7: k->cmd_byte |= 0x20; break;
        case 0xa8: k->cmd_byte &= ~0x20; break;
        case 0xa9: case 0xab: case 0xe0: queue_byte(k, 0, 2); break;
        case 0xaa: k->status |= KBC_STATUS_SYS; queue_byte(k, 0x55, 2); break;
        case 0xad: k->cmd_byte |= 0x10; break;
        case 0xae: k->cmd_byte &= ~0x10; break;
        case 0xc0: queue_byte(k, 0, 2); break;
        case 0xd0: queue_byte(k, k->output_port, 2); break;
        default:
            if ((val & 0xf1u) == 0xf0u) k->reset_requested = 1;
            break;
        }
        return;
    }
    k->status &= ~KBC_STATUS_A2;
    const uint8_t cmd = k->pending_cmd;
    k->pending_cmd = 0;
    switch (cmd) {
    case 0x60: k->cmd_byte = val; break;
    case 0xd1:
        k->output_port = val;
        if (!(val & 1u)) k->reset_requested = 1;
        break;
    case 0xd2: queue_byte(k, val, 0); break;
    case 0xd3: queue_byte(k, val, 1); break;
    case 0xd4: auxiliary_command(k, val); break;
    default: keyboard_command(k, val); break;
    }
}

int kbc_io_write(kbc_dev *k, uint16_t port, uint8_t val)
{
    if (!k || !kbc_claims(port)) return 0;
    if (port == KBC_PORT_STATUS || !k->clock_hz) {
        process_input(k, port, val);
        return 1;
    }
    if (k->input_clocks) process_input(k, k->input_port, k->input_value);
    k->status |= KBC_STATUS_IBF;
    if (port == KBC_PORT_CMD) k->status |= KBC_STATUS_A2;
    else k->status &= ~KBC_STATUS_A2;
    k->input_port = (uint8_t)port;
    k->input_value = val;
    k->input_clocks = (k->clock_hz + 19999) / 20000;
    return 1;
}

void kbc_tick(kbc_dev *k, uint32_t clocks)
{
    while (clocks && (k->input_clocks || k->output_clocks)) {
        uint32_t step = clocks;
        if (k->input_clocks && k->input_clocks < step) step = k->input_clocks;
        if (k->output_clocks && k->output_clocks < step) step = k->output_clocks;
        if (k->output_clocks) {
            k->output_clocks -= step;
            if (!k->output_clocks) deliver_output(k);
        }
        if (k->input_clocks) {
            k->input_clocks -= step;
            if (!k->input_clocks) {
                k->status &= ~KBC_STATUS_IBF;
                process_input(k, k->input_port, k->input_value);
            }
        }
        clocks -= step;
    }
}

int kbc_io_read(kbc_dev *k, uint16_t port, uint8_t *out)
{
    if (!k || !out || !kbc_claims(port)) return 0;
    if (port == KBC_PORT_CMD) { *out = k->status; return 1; }
    if (port == KBC_PORT_STATUS) { *out = k->nmi_status; return 1; }
    if ((k->status & KBC_STATUS_OBF) && k->q_count) {
        *out = k->last_output = k->queue[k->q_head];
        k->q_head = (k->q_head + 1) % KBC_QUEUE_MAX;
        k->q_count--;
        k->status &= ~(KBC_STATUS_OBF | KBC_STATUS_AUX);
        update_output(k);
    } else {
        *out = k->clock_hz ? k->last_output : k->cmd_byte;
    }
    return 1;
}
