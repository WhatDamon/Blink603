/* PEF kind-2 pattern-initialized data.
 * Reference: Apple, Mac OS Runtime Architectures, Section Contents.
 * https://leopard-adc.pepas.com/documentation/mac/runtimehtml/RTArch-94.html
 */

#ifndef BEBOS_PEF_UNPACK_H
#define BEBOS_PEF_UNPACK_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    PEF_UNPACK_OK = 0,
    PEF_UNPACK_ERR_TRUNCATED,   /* The input ended before the command was complete. */
    PEF_UNPACK_ERR_BAD_OP,      /* op 5-7 */
    PEF_UNPACK_ERR_OVERRUN,     /* The command would exceed output capacity. */
    PEF_UNPACK_ERR_SIZE         /* The output length differs from the expected length. */
} pef_unpack_status;

/* Unpack the complete instruction stream to exactly want bytes before
 * relocation. Output writes are bounded by dst_cap. */
pef_unpack_status bebox_pef_unpack(const uint8_t *src, size_t src_len,
                                   uint8_t *dst, size_t dst_cap,
                                   size_t want, size_t *produced);

#endif /* BEBOS_PEF_UNPACK_H */
