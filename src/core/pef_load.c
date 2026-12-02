/* PEF loading and relocation for the HLE kernel and BFS add-on. */

#include "core/pef_load.h"
#include "core/pef_unpack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *bebox_pef_load_text(pef_load_status st)
{
    switch (st) {
    case PEF_LOAD_OK:               return "ok";
    case PEF_LOAD_ERR_NO_CODE:      return "no code section";
    case PEF_LOAD_ERR_COMPRESSED:   return "cannot unpack section";
    case PEF_LOAD_ERR_RELOCATION:   return "invalid or unsupported relocation";
    case PEF_LOAD_ERR_IMPORT:       return "cannot resolve BFS kernel imports";
    case PEF_LOAD_ERR_MEMORY:       return "out of memory";
    case PEF_LOAD_ERR_RANGE:        return "section outside the file";
    default:                        return "unknown";
    }
}

static void set_err(pef_load_result *r, const char *msg)
{
    snprintf(r->err, sizeof(r->err), "%s", msg);
}

static uint16_t read_be16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] << 8 | bytes[1]);
}

static uint32_t read_be32(const uint8_t *bytes)
{
    return (uint32_t)read_be16(bytes) << 16 | read_be16(bytes + 2);
}

typedef struct {
    uint8_t *data;
    size_t size;
    size_t position;
    uint32_t section_c;
    uint32_t section_d;
    const uint32_t *imports;
    uint32_t import_count;
    uint32_t import_index;
} pef_relocation;

static int advance(pef_relocation *reloc, size_t count)
{
    if (count > reloc->size - reloc->position) return 0;
    reloc->position += count;
    return 1;
}

static int relocate_word(pef_relocation *reloc, uint32_t base)
{
    uint8_t *word = reloc->data + reloc->position;
    if (!advance(reloc, 4)) return 0;
    const uint32_t value = read_be32(word) + base;
    word[0] = (uint8_t)(value >> 24);
    word[1] = (uint8_t)(value >> 16);
    word[2] = (uint8_t)(value >> 8);
    word[3] = (uint8_t)value;
    return 1;
}

static int relocate_import(pef_relocation *reloc)
{
    if (reloc->import_index >= reloc->import_count) return 0;
    return relocate_word(reloc, reloc->imports[reloc->import_index++]);
}

/* Apple, Mac OS Runtime Architectures, PEF Relocation Instructions.
 * This loader accepts the opcodes needed by kernel_joe and bfs. */
static int relocate_blocks(pef_relocation *reloc, const uint32_t *section_bases,
                           const uint8_t *blocks, size_t count, int allow_repeat)
{
    uint32_t boundaries = 0;
    for (size_t i = 0; i < count; ) {
        const uint16_t instruction = read_be16(blocks + i * 2);
        size_t block_length = 1;
        if (instruction < 0x4000) {
            if (!advance(reloc, (instruction >> 6) * 4u)) return 0;
            for (unsigned n = instruction & 63u; n != 0; n--)
                if (!relocate_word(reloc, reloc->section_d)) return 0;
        } else if (instruction < 0x6000) {
            const unsigned op = (instruction >> 9) & 15u;
            if (op > 5) return 0;
            for (unsigned n = (instruction & 511u) + 1; n != 0; n--) {
                if (op == 5) {
                    if (!relocate_import(reloc)) return 0;
                    continue;
                }
                if (!relocate_word(reloc, (op == 1 || op == 4) ?
                                   reloc->section_d : reloc->section_c)) return 0;
                if ((op == 2 || op == 3) &&
                    !relocate_word(reloc, reloc->section_d)) return 0;
                if ((op == 2 || op == 4) && !advance(reloc, 4)) return 0;
            }
        } else if (instruction < 0x6200) {
            reloc->import_index = instruction & 511u;
            if (!relocate_import(reloc)) return 0;
        } else if (instruction < 0x8000) {
            const unsigned index = instruction & 511u;
            if (index >= PEF_MAX_SECTIONS || section_bases[index] == 0) return 0;
            switch (instruction >> 9) {
            case 0x31: reloc->section_c = section_bases[index]; break;
            case 0x32: reloc->section_d = section_bases[index]; break;
            case 0x33:
                if (!relocate_word(reloc, section_bases[index])) return 0;
                break;
            default: return 0;
            }
        } else if (instruction < 0x9000) {
            if (!advance(reloc, (instruction & 4095u) + 1)) return 0;
        } else if (instruction < 0xa000) {
            const unsigned span = ((instruction >> 8) & 15u) + 1;
            if (!allow_repeat || i < span || !(boundaries & (1u << (span - 1))))
                return 0;
            for (unsigned n = (instruction & 255u) + 1; n != 0; n--)
                if (!relocate_blocks(reloc, section_bases, blocks + (i - span) * 2,
                                     span, 0)) return 0;
        } else if (instruction < 0xa400) {
            if (count - i < 2) return 0;
            const uint32_t position = (uint32_t)(instruction & 1023u) << 16 |
                                      read_be16(blocks + (i + 1) * 2);
            if (position > reloc->size) return 0;
            reloc->position = position;
            block_length = 2;
        } else {
            return 0;
        }
        /* Bit zero records whether the immediately preceding block starts an
         * instruction. Repeat offsets count blocks, including operands. */
        boundaries = (boundaries << block_length) | (1u << (block_length - 1));
        i += block_length;
    }
    return 1;
}

static const uint8_t *loader_bytes(const pef_file *p)
{
    if (!p->have_loader || p->loader_offset > p->size ||
        p->loader_size > p->size - p->loader_offset || p->loader_size < 56)
        return NULL;
    return p->data + p->loader_offset;
}

static int relocate_data(const pef_file *p, int data_index, pef_relocation *reloc,
                         const uint32_t *section_bases, uint32_t library_count)
{
    const uint8_t *loader = loader_bytes(p);
    if (!loader || read_be32(loader + 24) != library_count ||
        read_be32(loader + 28) != reloc->import_count) return 0;
    const uint64_t headers = 56ull + 24ull * library_count + 4ull * reloc->import_count;
    const uint32_t header_count = read_be32(loader + 32);
    const uint32_t block_offset = read_be32(loader + 36);
    const uint32_t strings_offset = read_be32(loader + 40);
    if (strings_offset > p->loader_size || block_offset > strings_offset ||
        headers + 12ull * header_count > block_offset)
        return 0;

    int seen_data = 0;
    for (uint32_t i = 0; i < header_count; i++) {
        const uint8_t *header = loader + (size_t)headers + (size_t)i * 12;
        const uint32_t count = read_be32(header + 4);
        const uint32_t offset = read_be32(header + 8);
        if (read_be16(header) != data_index || read_be16(header + 2) != 0 ||
            seen_data || (offset & 1u) || offset > strings_offset - block_offset ||
            count > (strings_offset - block_offset - offset) / 2) return 0;
        if (!relocate_blocks(reloc, section_bases, loader + block_offset + offset,
                             count, 1)) return 0;
        seen_data = 1;
    }
    return 1;
}

/* Resolve the BFS loader's single _KERNEL_ library. The export key provides
 * the name length, so the export strings do not need NUL terminators. */
static int resolve_kernel_imports(const pef_file *bfs, const pef_file *kernel,
                                  uint32_t kernel_data, uint32_t *imports, uint32_t count)
{
    const uint8_t *in = loader_bytes(bfs);
    const uint8_t *out = loader_bytes(kernel);
    if (!in || !out || read_be32(in + 24) != 1 ||
        80ull + 4ull * count > bfs->loader_size) return 0;

    const uint32_t in_strings = read_be32(in + 40);
    const uint32_t out_strings = read_be32(out + 40);
    if (in_strings > bfs->loader_size || out_strings > kernel->loader_size)
        return 0;
    const uint32_t in_size = bfs->loader_size - in_strings;
    const uint32_t hash_offset = read_be32(out + 44);
    if (hash_offset < out_strings || hash_offset > kernel->loader_size) return 0;
    const uint32_t out_size = hash_offset - out_strings;
    const uint32_t library_name = read_be32(in + 56);
    static const char name[] = "_KERNEL_";
    if (library_name > in_size || sizeof name > in_size - library_name ||
        memcmp(in + in_strings + library_name, name, sizeof name) != 0 ||
        read_be32(in + 68) != count || read_be32(in + 72) != 0) return 0;

    const uint32_t hash_power = read_be32(out + 48);
    const uint32_t export_count = read_be32(out + 52);
    if (hash_power >= 30) return 0;
    const uint64_t keys = hash_offset + (4ull << hash_power);
    if (keys + 14ull * export_count > kernel->loader_size) return 0;
    const uint8_t *key = out + (size_t)keys;
    const uint8_t *exports = key + (size_t)export_count * 4;
    const int code_index = bebox_pef_find_section(kernel, PEF_KIND_CODE);
    const int data_index = bebox_pef_find_section(kernel, PEF_KIND_PACKED);

    for (uint32_t i = 0; i < count; i++) {
        const uint32_t entry = read_be32(in + 80 + (size_t)i * 4);
        const uint32_t offset = entry & 0xffffffu;
        if (offset >= in_size) return 0;
        const uint8_t *symbol = in + in_strings + offset;
        const uint8_t *end = memchr(symbol, 0, in_size - offset);
        if (!end) return 0;
        const size_t len = (size_t)(end - symbol);
        uint32_t index;
        for (index = 0; index < export_count; index++) {
            const uint8_t *record = exports + (size_t)index * 10;
            const uint32_t info = read_be32(record);
            const uint32_t name_offset = info & 0xffffffu;
            if (read_be16(key + (size_t)index * 4) != len ||
                name_offset > out_size || len > out_size - name_offset ||
                memcmp(symbol, out + out_strings + name_offset, len) != 0) continue;
            const int section = read_be16(record + 8);
            const uint32_t value = read_be32(record + 4);
            if ((entry & 0x7f000000u) != (info & 0xff000000u)) return 0;
            if (section == 0xfffe) {
                imports[i] = value;
            } else {
                if (section >= kernel->section_count ||
                    (section != code_index && section != data_index) ||
                    value >= kernel->section[section].total_size) return 0;
                imports[i] = value + (section == code_index ?
                                      PEF_LOAD_CODE_ADDR : kernel_data);
            }
            break;
        }
        if (index == export_count) {
            if (!(entry & 0x80000000u)) return 0;
            imports[i] = 0;
        }
    }
    return 1;
}

static pef_load_status load_packed_data(const pef_file *p, int index,
                                        uint32_t address, uint32_t limit,
                                        const uint32_t *section_bases,
                                        const uint32_t *imports, uint32_t import_count,
                                        uint32_t library_count, pef_mem_write write,
                                        void *user)
{
    const pef_section *section = &p->section[index];
    if (address > limit || section->container_offset > p->size ||
        section->packed_size > p->size - section->container_offset ||
        section->unpacked_size > section->total_size ||
        section->total_size > limit - address) return PEF_LOAD_ERR_RANGE;
    uint8_t *data = calloc(section->total_size ? section->total_size : 1, 1);
    if (!data) return PEF_LOAD_ERR_MEMORY;

    const pef_unpack_status unpack = bebox_pef_unpack(
        p->data + section->container_offset, section->packed_size, data,
        section->unpacked_size, section->unpacked_size, NULL);
    pef_relocation reloc = {
        .data = data, .size = section->total_size,
        .section_c = section_bases[0], .section_d = section_bases[1],
        .imports = imports, .import_count = import_count
    };
    pef_load_status status = PEF_LOAD_OK;
    if (unpack != PEF_UNPACK_OK) status = PEF_LOAD_ERR_COMPRESSED;
    else if (!relocate_data(p, index, &reloc, section_bases, library_count))
        status = PEF_LOAD_ERR_RELOCATION;
    else if (!write(user, address, data, section->total_size))
        status = PEF_LOAD_ERR_MEMORY;
    free(data);
    return status;
}

pef_load_status bebox_pef_load_bfs_data(const pef_file *bfs, const pef_file *kernel,
                                        uint32_t kernel_data,
                                        uint32_t code_address, uint32_t data_address,
                                        uint32_t data_limit, pef_mem_write write, void *user)
{
    if (!write) return PEF_LOAD_ERR_MEMORY;
    const int ci = bebox_pef_find_section(bfs, PEF_KIND_CODE);
    const int di = bebox_pef_find_section(bfs, PEF_KIND_PACKED);
    if (ci < 0) return PEF_LOAD_ERR_NO_CODE;
    const uint8_t *loader = loader_bytes(bfs);
    if (di < 0 || !loader) return PEF_LOAD_ERR_RANGE;
    const uint32_t count = read_be32(loader + 28);
    if (80ull + 4ull * count > bfs->loader_size) return PEF_LOAD_ERR_RANGE;
    uint32_t *imports = calloc(count ? count : 1, sizeof *imports);
    if (!imports) return PEF_LOAD_ERR_MEMORY;

    uint32_t section_bases[PEF_MAX_SECTIONS] = {0};
    section_bases[ci] = code_address;
    section_bases[di] = data_address;
    pef_load_status status = PEF_LOAD_ERR_IMPORT;
    if (resolve_kernel_imports(bfs, kernel, kernel_data, imports, count))
        status = load_packed_data(bfs, di, data_address, data_limit, section_bases,
                                  imports, count, 1, write, user);
    free(imports);
    return status;
}

pef_load_status bebox_pef_load(const pef_file *p,
                               const uint8_t *data_image,
                               uint32_t data_image_len,
                               pef_mem_write mem_write,
                               pef_mem_read mem_read,
                               void *user,
                               pef_load_result *out)
{
    memset(out, 0, sizeof(*out));

    if (!mem_write) {
        set_err(out, "no memory writer");
        return PEF_LOAD_ERR_MEMORY;
    }

    const int ci = bebox_pef_find_section(p, PEF_KIND_CODE);
    if (ci < 0) {
        set_err(out, "no code section");
        return PEF_LOAD_ERR_NO_CODE;
    }

    const pef_section *cs = &p->section[ci];

    if (cs->packed_size != cs->unpacked_size) {
        set_err(out, "code section is compressed");
        return PEF_LOAD_ERR_COMPRESSED;
    }
    if (cs->container_offset > p->size ||
        cs->packed_size > p->size - cs->container_offset ||
        cs->total_size < cs->packed_size) {
        set_err(out, "code section outside the file or load window");
        return PEF_LOAD_ERR_RANGE;
    }

    const int di = bebox_pef_find_section(p, PEF_KIND_PACKED);
    const uint32_t data_total = di < 0 ? 0 : p->section[di].total_size;
    uint64_t data_address = ((uint64_t)PEF_LOAD_CODE_ADDR + cs->total_size + 0xfffu) & ~UINT64_C(0xfff);
    if (data_address < PEF_LOAD_DATA_ADDR) data_address = PEF_LOAD_DATA_ADDR;
    uint64_t resident = (data_address + data_total + 0xfffu) & ~UINT64_C(0xfff);
    if (resident < PEF_LOAD_DATA_LIMIT) resident = PEF_LOAD_DATA_LIMIT;
    if (resident + 0x90u + p->loader_size > PEF_LOAD_WINDOW_END) {
        set_err(out, "kernel PEF sections exceed the HLE load window");
        return PEF_LOAD_ERR_RANGE;
    }
    const uint32_t data_base = (uint32_t)data_address;
    out->data_total = data_total;
    out->resident = (uint32_t)resident;

    if (!mem_write(user, PEF_LOAD_CODE_ADDR,
                   p->data + cs->container_offset, cs->packed_size)) {
        set_err(out, "code section does not fit in memory");
        return PEF_LOAD_ERR_MEMORY;
    }

    out->code_addr = PEF_LOAD_CODE_ADDR;
    out->code_size = cs->packed_size;

    if (di >= 0) {
        const pef_section *ds = &p->section[di];

        if (ds->container_offset > p->size ||
            ds->packed_size > p->size - ds->container_offset ||
            ds->unpacked_size > ds->total_size) {
            set_err(out, "invalid data section size");
            return PEF_LOAD_ERR_RANGE;
        }

        if (data_image) {
            if (data_image_len != ds->unpacked_size) {
                set_err(out, "injected image size mismatch");
                return PEF_LOAD_ERR_COMPRESSED;
            }
            if (!mem_write(user, data_base, data_image, data_image_len)) {
                set_err(out, "data section does not fit in memory");
                return PEF_LOAD_ERR_MEMORY;
            }
            out->data_injected = 1;
        } else {
            uint32_t section_bases[PEF_MAX_SECTIONS] = {0};
            section_bases[ci] = PEF_LOAD_CODE_ADDR;
            section_bases[di] = data_base;
            const pef_load_status status = load_packed_data(
                p, di, data_base, out->resident, section_bases,
                NULL, 0, 0, mem_write, user);
            if (status != PEF_LOAD_OK) return status;
        }

        out->data_addr = data_base;
        out->data_size = ds->unpacked_size;
    }

    /* The loader's main section index and offset locate a {PC, TOC} descriptor
     * in guest RAM. For kernel_joe, section 1 starts at 0x80000 and offset
     * 0x45e8 locates the descriptor {0x00055278, 0x00088000} at 0x845e8. */
    if (p->have_loader) {
        const uint32_t main_off   = bebox_pef_loader_u32(p, 4);
        const uint32_t main_index = bebox_pef_loader_u32(p, 0);

        if (main_index < p->section_count) {
            const pef_section *sec = &p->section[main_index];
            const uint32_t base = (sec->section_kind == PEF_KIND_CODE)
                                      ? out->code_addr
                                      : out->data_addr;
            if ((uint64_t)main_off + base <= 0xffffffffu) {
                out->entry_ptr = main_off + base;

                if (mem_read) {
                    /* Decode the descriptor in guest byte order, independent of host endianness. */
                    uint8_t raw[4];
                    uint32_t v = 0;
                    if (mem_read(user, out->entry_ptr, raw, 4) == 0) {
                        v = ((uint32_t)raw[0] << 24) | ((uint32_t)raw[1] << 16) |
                            ((uint32_t)raw[2] << 8) | raw[3];
                        out->entry = v;
                        out->entry_valid = 1;
                    }
                    if (mem_read(user, out->entry_ptr + 4, raw, 4) == 0) {
                        v = ((uint32_t)raw[0] << 24) | ((uint32_t)raw[1] << 16) |
                            ((uint32_t)raw[2] << 8) | raw[3];
                        if (v >= out->data_addr &&
                            v < out->data_addr + out->data_size + 0x1000u)
                            out->toc = v;
                    }
                }
            }
        }
    }

    return PEF_LOAD_OK;
}

int bebox_pef_extract_loaded_segment(const uint8_t *dump, size_t dump_len,
                                     uint32_t addr, uint32_t len,
                                     uint8_t **out_image)
{
    *out_image = NULL;
    if (!dump) return -1;
    if ((size_t)addr + len > dump_len) return -1;

    uint8_t *img = malloc(len);
    if (!img) return -1;

    memcpy(img, dump + addr, len);
    *out_image = img;
    return 0;
}
