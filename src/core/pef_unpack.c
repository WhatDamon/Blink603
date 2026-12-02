/* PEF pattern-initialized data, as specified in Apple's Mac OS Runtime
 * Architectures and implemented by the original emulator at 0x407e70. */

#include "core/pef_unpack.h"

#include <string.h>

/* PEF arguments store 7-bit groups most-significant first. */
static int read_arg(const uint8_t *s, size_t n, size_t *o, uint32_t *out)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < 5 && *o < n; i++) {
        const uint8_t c = s[(*o)++];
        v = (v << 7) | (uint32_t)(c & 0x7f);
        if (!(c & 0x80)) {
            *out = v;
            return 0;
        }
    }
    return -1;
}

pef_unpack_status bebox_pef_unpack(const uint8_t *src, size_t src_len,
                                   uint8_t *dst, size_t dst_cap,
                                   size_t want, size_t *produced)
{
    size_t o = 0, out = 0;

    if (produced) *produced = 0;
    if (!src || !dst) return PEF_UNPACK_ERR_SIZE;

    while (o < src_len) {
        const uint8_t b = src[o++];
        const unsigned op = b >> 5;
        uint32_t len = b & 0x1fu;

        if (op > 4) {
            if (produced) *produced = out;
            return PEF_UNPACK_ERR_BAD_OP;
        }
        if (len == 0 && read_arg(src, src_len, &o, &len))
            return PEF_UNPACK_ERR_TRUNCATED;

        switch (op) {
        case 0: {   /* memset 0 */
            if (len > dst_cap - out) return PEF_UNPACK_ERR_OVERRUN;
            memset(dst + out, 0, len);
            out += len;
            break;
        }
        case 1: {   /* Literal bytes. */
            if (len > src_len - o) return PEF_UNPACK_ERR_TRUNCATED;
            if (len > dst_cap - out) return PEF_UNPACK_ERR_OVERRUN;
            memcpy(dst + out, src + o, len);
            out += len;
            o += len;
            break;
        }
        case 2: {
            uint32_t repeats;
            if (read_arg(src, src_len, &o, &repeats)) return PEF_UNPACK_ERR_TRUNCATED;
            if (len > src_len - o) return PEF_UNPACK_ERR_TRUNCATED;
            if (len != 0) {
                const uint64_t copies = (uint64_t)repeats + 1;
                if (copies > (dst_cap - out) / len) return PEF_UNPACK_ERR_OVERRUN;
                for (uint64_t r = 0; r < copies; r++) {
                    memcpy(dst + out, src + o, len);
                    out += len;
                }
            }
            o += len;
            break;
        }
        case 3:
        case 4: {
            uint32_t custom_len, repeats;
            if (read_arg(src, src_len, &o, &custom_len) ||
                read_arg(src, src_len, &o, &repeats)) return PEF_UNPACK_ERR_TRUNCATED;

            const size_t common_src_len = op == 3 ? len : 0;
            if (common_src_len > src_len - o) return PEF_UNPACK_ERR_TRUNCATED;
            const uint8_t *common = src + o;
            o += common_src_len;
            if (custom_len && repeats > (src_len - o) / custom_len)
                return PEF_UNPACK_ERR_TRUNCATED;
            if (len > dst_cap - out) return PEF_UNPACK_ERR_OVERRUN;
            const uint64_t stride = (uint64_t)len + custom_len;
            if (stride && repeats > (dst_cap - out - len) / stride)
                return PEF_UNPACK_ERR_OVERRUN;
            if (!stride) break;

            /* Every custom block is preceded by a common block. The stream
             * ends this token with one more common block, even for zero repeats. */
            for (uint32_t r = 0; r < repeats; r++) {
                if (op == 3) memcpy(dst + out, common, len);
                else memset(dst + out, 0, len);
                out += len;
                memcpy(dst + out, src + o, custom_len);
                out += custom_len;
                o += custom_len;
            }
            if (op == 3) memcpy(dst + out, common, len);
            else memset(dst + out, 0, len);
            out += len;
            break;
        }
        }
    }

    if (produced) *produced = out;
    return (out == want) ? PEF_UNPACK_OK : PEF_UNPACK_ERR_SIZE;
}
