/* Cascaded 8259A interrupt controllers. The guest accesses ISA ports
 * through the PCI I/O window at 0x80000000 plus the port number. */

#ifndef BEBOX_PIC_H
#define BEBOX_PIC_H

#include <stdint.h>

#define PIC0_CMD   0x20u
#define PIC0_DATA  0x21u
#define PIC1_CMD   0xa0u
#define PIC1_DATA  0xa1u

#define PIC_ICW1_TYPICAL 0x11u

#define PIC_OCW2_EOI     0x20u

typedef struct {
    uint8_t irr;
    uint8_t isr;
    uint8_t imr;     /* Set bits mask IRQ inputs. */
    uint8_t lines;   /* Current input levels. */
    uint8_t icw1, icw2, icw3, icw4;
    uint8_t elcr;    /* Edge/level control. */
    int     out;     /* Current INT output. */
    int     init;    /* Initialization step. Zero is normal operation. */

    uint8_t vector_base;
    int     single;      /* Set for single-controller initialization. */
    int     auto_eoi;
    uint8_t cascade;     /* Master ICW3 encodes the slave inputs as a bitmap. */
} pic8259;

typedef struct {
    pic8259 pic[2];
} pic_pair;

void pic_reset(pic_pair *p);

/* Port accesses return 1 when claimed. */
int  pic_io_write(pic_pair *p, uint16_t port, uint8_t val);

int  pic_io_read(pic_pair *p, uint16_t port, uint8_t *out);

/* Set the input level. ELCR determines edge or level triggering. */
void pic_raise(pic_pair *p, unsigned irq, int level);

/* Acknowledge the highest-priority IRQ or return -1 if none is pending.
 * Move the request into ISR unless auto-EOI is enabled. */
int  pic_acknowledge(pic_pair *p);

int  pic_pending(const pic_pair *p);

#endif /* BEBOX_PIC_H */
