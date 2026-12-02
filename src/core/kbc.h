#ifndef BEBUS_KBC_H
#define BEBUS_KBC_H

#include <stdint.h>

#define KBC_PORT_DATA   0x0060u
#define KBC_PORT_STATUS 0x0061u
#define KBC_PORT_CMD    0x0064u

#define KBC_STATUS_OBF  0x01u
#define KBC_STATUS_IBF  0x02u
#define KBC_STATUS_SYS  0x04u
#define KBC_STATUS_AUX  0x20u
#define KBC_STATUS_A2   0x08u     /* The last write was to the command port. */

#define KBC_RESET_STATUS   0x14u  /* = SYS | 0x10 */
#define KBC_RESET_CMD_BYTE 0x05u

typedef struct {
    uint8_t cmd_byte;
    uint8_t aux_enabled;
    uint8_t status;
    uint8_t pending_cmd;  /* Command waiting for its next data byte. */
    uint8_t nmi_status, output_port;
    uint8_t keyboard_parameter, aux_parameter, scan_set;
    int scanning, break_pending, reset_requested;
    unsigned writes;
#define KBC_QUEUE_MAX 256
    uint8_t queue[KBC_QUEUE_MAX];
    uint8_t source[KBC_QUEUE_MAX];
    int     q_head;
    int     q_count;
    unsigned injected;
    unsigned dropped;
    uint32_t clock_hz;
    uint32_t input_clocks, output_clocks;
    uint8_t input_port, input_value, last_output;
} kbc_dev;

void kbc_reset(kbc_dev *k);
/* Original firmware uses the 8042's input and output buffer timing. */
void kbc_tick(kbc_dev *k, uint32_t clocks);

int kbc_claims(uint16_t port);

/* Port accesses return 1 when claimed. */
int kbc_io_write(kbc_dev *k, uint16_t port, uint8_t val);
int kbc_io_read(kbc_dev *k, uint16_t port, uint8_t *out);

/* Queue one scancode byte. Reads pop FIFO order and update OBF.
 * Return 1 on success or 0 if the queue is full and the byte is dropped. */
int kbc_inject(kbc_dev *k, uint8_t scancode);
void kbc_boot_f1(kbc_dev *k, int release);
int kbc_ctrl_alt_delete(kbc_dev *k);

int kbc_pending(const kbc_dev *k);
int kbc_irq(const kbc_dev *k, int aux);
int kbc_mouse(kbc_dev *k, int dx, int dy, unsigned buttons);

#endif /* BEBUS_KBC_H */
