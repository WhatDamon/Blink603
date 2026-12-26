#include "core/machine.h"
#include "core/pef.h"
#include "core/pef_load.h"
#include "disk/bfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Read verbose at log time. The caller sets it after IRQ initialization. */
static void mach_irq_log(void *user, int line, int level, uint32_t lines)
{
    machine *m = (machine *)user;
    if (!m || !m->verbose) return;
    printf("irq: bit %d %s -> %08x\n",
           line, level ? "on" : "off", lines);
}

static void mach_crossproc_log(void *user, int cpu, const char *what,
                               const char *kind)
{
    machine *m = (machine *)user;
    if (!m || !m->verbose) return;
    printf("crossproc: cpu%d %s %s\n", cpu, what, kind ? kind : "");
}

static void mach_kbc_irq(machine *m, int drain)
{
    static const unsigned lines[] = {16, 8};
    static const int pic_inputs[] = {1, 12};
    for (int aux = 0; aux < 2; aux++) {
        const int level = !drain && kbc_irq(&m->kbc, aux);
        if (level != m->kbc_irq_level[aux]) {
            m->kbc_irq_level[aux] = level;
            irq_line_routed(&m->irq, lines[aux], pic_inputs[aux], level);
        }
    }
}

static void mach_rtc_irq(machine *m)
{
    const int level = rtc_irq(&m->rtc);
    if (((m->irq.lines >> 15) & 1u) != (unsigned)level)
        irq_line_routed(&m->irq, 15, 8, level);
}

static void mach_rtc_advance(machine *m, uint32_t clocks)
{
    if (m->dev_disable & MACH_DEV_RTC) return;
    /* Keep the per-instruction path to a counter increment. */
    if (clocks < RTC_TICK_CLOCKS - m->rtc.clock_remainder) {
        m->rtc.clock_remainder += clocks;
        return;
    }
    rtc_advance(&m->rtc, clocks, m->clock_hz);
    mach_rtc_irq(m);
}

static void mach_codec_irq(machine *m)
{
    const int level = m->cs4231.irq != 0;
    if (level != m->codec_irq_level) {
        m->codec_irq_level = level;
        irq_line(&m->irq, 17, level);
    }
}

static void mach_ide_irq(machine *m)
{
    const int first = m->ide[0].irq_pending != 0;
    const int second = m->ide[1].irq_pending != 0;
    const int old = m->ide_irq_level[0] || m->ide_irq_level[1];
    m->ide_irq_level[0] = first;
    m->ide_irq_level[1] = second;
    if (old != (first || second)) irq_line_routed(&m->irq, BEBUS_IRQ_LINE_IDE, 14, first || second);
}

static int mach_uart_slot(uint16_t port)
{
    switch (port & 0xfff8u) {
    case 0x03f8: return 0; /* COM1 */
    case 0x02f8: return 1; /* COM2 */
    case 0x0388: return 2; /* COM3 */
    case 0x0380: return 3; /* COM4（0x380-0x387） */
    default:     return -1;
    }
}

static void mach_uart_irq(machine *m, unsigned slot)
{
    static const unsigned lines[] = {27, 26, 24, 25};
    static const int pic_inputs[] = {4, 3, -1, -1};
    const unsigned line = lines[slot];
    const int level = !(m->dev_disable & MACH_DEV_UART) && uart_irq_pending(&m->uart[slot]);
    if (((m->irq.lines >> line) & 1u) != (unsigned)level)
        irq_line_routed(&m->irq, line, pic_inputs[slot], level);
}

void machine_uart_set_rx_script(machine *m, unsigned slot, const uint8_t *data, int len)
{
    if (slot >= sizeof m->uart / sizeof m->uart[0]) return;
    uart_set_rx_script(&m->uart[slot], data, len);
    mach_uart_irq(m, slot);
}

void machine_uart_poll_host(machine *m)
{
    if (m->dev_disable & MACH_DEV_UART) return;
    for (unsigned slot = 0; slot < sizeof m->uart / sizeof m->uart[0]; ++slot) {
        uart_dev *uart = &m->uart[slot];
        if (!uart->present || !uart->host_rx) continue;
        uart_poll_host(uart);
        mach_uart_irq(m, slot);
    }
}

static void mach_net_irq(machine *m)
{
    const unsigned line = BEBUS_IRQ_LINE_NET;
    const unsigned level = !(m->dev_disable & MACH_DEV_NE2000) && ne2000_irq_pending(&m->ne2000);
    if (((m->irq.lines >> line) & 1u) != level)
        irq_line_routed(&m->irq, line, -1, (int)level);
}

int machine_receive_network_frame(machine *m, const void *data, size_t length)
{
    if (!m->ne2000.present || (m->dev_disable & MACH_DEV_NE2000)) return -1;
    const int result = ne2000_push_rx(&m->ne2000, data, length);
    mach_net_irq(m);
    return result;
}

static int mach_net_port(const machine *m, uint16_t port)
{
    return !(m->dev_disable & MACH_DEV_NE2000) && m->ne2000.present &&
           m->net_io_base && (uint32_t)port - m->net_io_base < NE2000_IO_SIZE;
}

static void mach_fdc_advance(machine *m, uint32_t clocks);
static int mach_dma_read(void *user, uint32_t phys, uint8_t *out);
static int mach_dma_write(void *user, uint32_t phys, uint8_t byte);

int machine_io_write(machine *m, uint16_t port, uint8_t val, uint32_t pc)
{
    m->io_stats.io_writes++;
    if (port == 0x0c00) {
        m->panel_leds = val;
        m->panel_leds_written = 1;
        return 1;
    }
    if (m->gameport_enabled && gameport_write(&m->gameport, port, val, m->clock_hz)) return 1;
    if (mach_net_port(m, port)) {
        ne2000_io_write(&m->ne2000, (uint16_t)(port - m->net_io_base), val);
        mach_net_irq(m);
        return 1;
    }

    const uint32_t dd = m->dev_disable;

    if (!(dd & MACH_DEV_DMA) && dma_claims(port)) {
        const int handled = dma_pair_write(&m->dma, port, val);
        if (m->floppy_media.fh) mach_fdc_advance(m, 0);
        return handled;
    }

    if (!(dd & MACH_DEV_IDE) && port == IDE_DEVCTL_PORT) {
        const int releasing_reset = (m->ide[0].devctl & 4) && !(val & 4);
        for (unsigned i = 0; i < 2; ++i)
            ide_io_write(&m->ide[i], port, val, pc);
        if (releasing_reset) m->ide_selected = 0;
        mach_ide_irq(m);
        return 1;
    }
    if (port == IDE_DEVCTL_PORT2) {
        ide_io_write(&m->ide[m->ide_selected], port, val, pc);
        mach_ide_irq(m);
        return 1;
    }

    if (!(dd & MACH_DEV_FDC) && fdc_io_write(&m->fdc, port, val)) {
        mach_fdc_advance(m, 0);
        return 1;
    }

    if (!(dd & MACH_DEV_SCSI) && scsi_claims_bus(&m->scsi, port))
        return scsi_io_write(&m->scsi, port, val);

    /* PIC（0x20/0x21/0xa0/0xa1） */
    if (!(dd & MACH_DEV_PIC) && pic_io_write(&m->pic, port, val)) {
        irq_sync_pic(&m->irq);
        return 1;
    }

    if (!(dd & MACH_DEV_PIT) && pit_io_write(&m->pit, port, val)) return 1;

    if (!(dd & MACH_DEV_RTC) && rtc_claims(port)) {
        rtc_io_write(&m->rtc, port, val);
        mach_rtc_irq(m);
        return 1;
    }
    if (!(dd & MACH_DEV_KBC) && kbc_claims(port)) {
        kbc_io_write(&m->kbc, port, val);
        if (port == KBC_PORT_STATUS && !(dd & MACH_DEV_PIT))
            pit_set_gate2(&m->pit, val & 1);
        mach_kbc_irq(m, 0);
        return 1;
    }
    if (!(dd & MACH_DEV_CS4231) && cs4231_claims(port)) {
        cs4231_io_write(&m->cs4231, port, val);
        mach_codec_irq(m);
        return 1;
    }

    {
        const int slot = (m->dev_disable & MACH_DEV_UART) ? -1 : mach_uart_slot(port);
        if (slot >= 0) {
            uart_write(&m->uart[slot], (unsigned)(port & 7u), val);
            mach_uart_irq(m, (unsigned)slot);
            return 1;
        }
    }

    if (m->bbvideo.present && bbvideo_io_write(&m->bbvideo, port, val)) return 1;
    if (!(m->dev_disable & MACH_DEV_VGA)) {
        if (m->s3_enabled && s3_io_write(&m->s3, &m->vga, port, val)) return 1;
        if (vga_io_write(&m->vga, port, val)) return 1;
    }
    if (!(dd & MACH_DEV_IDE) && ide_claims(port)) {
        if ((port & 7u) == IDE_REG_DRIVE) m->ide_selected = (val >> 4) & 1u;
        const int handled = ide_io_write(&m->ide[m->ide_selected], port, val, pc);
        mach_ide_irq(m);
        return handled;
    }
    m->io_stats.io_unmapped_writes++;
    m->io_stats.last_port        = port;
    m->io_stats.last_value       = val;
    m->io_stats.last_pc          = pc;
    m->io_stats.last_was_write   = 1;

    /* Match the original silent ranges for unmapped writes. Reads use a
     * separate filter. */
    /* Treat the unimplemented Cirrus extension ports as claimed for logging. */
    const int write_silent =
        (port >= 0x360u && port <= 0x36au) ||
        (port >= 0x390u && port <= 0x397u) ||
        port == 0x0398u || port == 0x0399u ||
        port == 0x46e8u || port == 0x46e9u ||
        port == 0x0102u;
    if (m->verbose && !write_silent)
        printf("io: unmapped write %04x = %02x (pc %08x)\n", port, val, pc);

    return 0;
}

int machine_io_read(machine *m, uint16_t port, uint8_t *out, uint32_t pc)
{
    m->io_stats.io_reads++;
    if (port == 0x0c00) {
        *out = m->panel_leds;
        return 1;
    }
    if (m->gameport_enabled && gameport_read(&m->gameport, port, out)) return 1;
    if (mach_net_port(m, port)) {
        ne2000_io_read(&m->ne2000, (uint16_t)(port - m->net_io_base), out);
        mach_net_irq(m);
        return 1;
    }

    if (!(m->dev_disable & MACH_DEV_DMA) && dma_claims(port))
        return dma_pair_read(&m->dma, port, out);

    const uint8_t absent_ide_status = (m->bus.rom_present || m->ide[0].present ||
                                       m->ide[1].present) ? 0 : 0xff;
    if (!(m->dev_disable & MACH_DEV_IDE) && port == IDE_DEVCTL_PORT) {
        const ide_dev *disk = &m->ide[m->ide_selected];
        *out = disk->present ? disk->status : absent_ide_status;
        return 1;
    }

    if (!(m->dev_disable & MACH_DEV_FDC) && fdc_io_read(&m->fdc, port, out)) {
        mach_fdc_advance(m, 0);
        return 1;
    }

    if (!(m->dev_disable & MACH_DEV_SCSI) && scsi_claims_bus(&m->scsi, port))
        return scsi_io_read(&m->scsi, port, out);

    if (!(m->dev_disable & MACH_DEV_PIC) && pic_io_read(&m->pic, port, out)) return 1;
    if (!(m->dev_disable & MACH_DEV_PIT) && pit_io_read(&m->pit, port, out)) return 1;

    if (!(m->dev_disable & MACH_DEV_RTC) && rtc_claims(port)) {
        rtc_io_read(&m->rtc, port, out);
        mach_rtc_irq(m);
        return 1;
    }
    if (!(m->dev_disable & MACH_DEV_KBC) && kbc_claims(port)) {
        if (port == KBC_PORT_DATA) mach_kbc_irq(m, 1);
        if (port == KBC_PORT_STATUS) {
            m->kbc.nmi_status ^= 0x10;
            *out = m->kbc.nmi_status & 0x1f;
            if (!(m->dev_disable & MACH_DEV_PIT) && m->pit.ch[2].output) *out |= 0x20;
            return 1;
        }
        return kbc_io_read(&m->kbc, port, out);
    }
    if (!(m->dev_disable & MACH_DEV_CS4231) && cs4231_claims(port)) { cs4231_io_read(&m->cs4231, port, out); return 1; }

    {
        const int slot = (m->dev_disable & MACH_DEV_UART) ? -1 : mach_uart_slot(port);
        if (slot >= 0) {
            uart_read(&m->uart[slot], (unsigned)(port & 7u), out);
            mach_uart_irq(m, (unsigned)slot);
            return 1;
        }
    }

    if (m->bbvideo.present && bbvideo_io_read(&m->bbvideo, port, out)) return 1;
    if (!(m->dev_disable & MACH_DEV_VGA)) {
        if (m->s3_enabled && s3_io_read(&m->s3, &m->vga, port, out)) return 1;
        const unsigned video_clocks = m->video_tick_clocks + m->video_slice_clocks;
        if (vga_io_read_timed(&m->vga, port, out, video_clocks, m->clock_hz)) return 1;
    }

    if (!(m->dev_disable & MACH_DEV_IDE) && ide_claims(port)) {
        ide_dev *disk = &m->ide[m->ide_selected];
        if (port == IDE_PORT_BASE + IDE_REG_COMMAND && !disk->present) {
            *out = absent_ide_status;
            return 1;
        }
        const int handled = ide_io_read(disk, port, out, pc);
        mach_ide_irq(m);
        return handled;
    }

    m->io_stats.io_unmapped_reads++;
    m->io_stats.last_port      = port;
    m->io_stats.last_pc        = pc;
    m->io_stats.last_was_write = 0;

    /* Unmapped port reads return open-bus 0xff. */
    *out = 0xff;

    /* Suppress diagnostics for unmapped ports polled during boot. */
    const int read_silent =
        (port >= 0x0200u && port <= 0x0207u) ||
        port == 0x0160u || port == 0x0164u || port == 0x03a6u;
    if (m->verbose && !read_silent)
        printf("io: unmapped read %04x (pc %08x)\n", port, pc);

    return 0;
}

/* Intercept the 64 KiB I/O window above the RAM/ROM bus and dispatch by port. */
static void mach_start_cpu1(machine *m);

static uint32_t mach_cur_pc(const machine *m)
{
    return m->cur_cpu ? m->cpu1.pc : m->cpu.pc;
}

/* Back device windows using the ranges observed in the guest's region table.
 * Actual MMIO handlers take precedence over this storage. */
static const struct { uint32_t base, span; } k_devwin_spec[] = {
    { 0x08000000u, 0x00010000u },   /* 64 KB  */
    { 0x10000000u, 0x00200000u },   /* 2 MB   */
    /* The guest's hashed page table probes beyond the nominal 16 KiB region.
     * Back it with 512 KiB to cover those reads. */
    { 0x12000000u, 0x00080000u },   /* 512 KB */
    { 0x12040000u, 0x00010000u },   /* 64 KB  */
    { 0x12041000u, 0x00100000u },   /* 1 MB   */
    { 0x12051000u, 0x00100000u },
    { 0x12151000u, 0x00010000u },   /* 64 KB  */
    { 0x12152000u, 0x00010000u },   /* 64 KB  */
    /* Exception return reads saved registers from the stack in this window.
     * Storage exceptions come from address translation, not these backing ranges. */
    { 0xfc000000u, 0x01000000u },   /* 16 MB  */
};

static mach_devwin_s *mach_devwin_at(machine *m, uint32_t ea,
                                     uint32_t size, uint32_t *off)
{
    if (!m->devwin || m->devwin_count <= 0) return NULL;

    for (int i = 0; i < m->devwin_count; i++) {
        mach_devwin_s *w = &m->devwin[i];
        if (!w->mem) continue;
        if (ea < w->base) continue;
        if (ea + size > w->base + w->span) continue;
        *off = ea - w->base;
        return w;
    }
    return NULL;
}

/* If backing allocation fails, accesses fall back to unmapped behavior. */
static void mach_devwin_alloc(machine *m)
{
    const int n = (int)(sizeof(k_devwin_spec) / sizeof(k_devwin_spec[0]));

    m->devwin = calloc((size_t)n, sizeof(mach_devwin_s));
    if (!m->devwin) return;
    m->devwin_count = n;

    for (int i = 0; i < n; i++) {
        m->devwin[i].base = k_devwin_spec[i].base;
        m->devwin[i].span = k_devwin_spec[i].span;
        m->devwin[i].size = k_devwin_spec[i].span;
        m->devwin[i].mem  = calloc(1, m->devwin[i].size);
    }
}

static void mach_devwin_free(machine *m)
{
    if (!m->devwin) return;
    for (int i = 0; i < m->devwin_count; i++)
        free(m->devwin[i].mem);
    free(m->devwin);
    m->devwin = NULL;
    m->devwin_count = 0;
}

/* The guest turns device table entries into BAR-relative port accesses.
 * Forward the first 4 KiB to the I/O dispatch and keep backing memory
 * for the rest of the aperture. */
#define MACH_BAR_BASE   0x12152000u
#define MACH_BAR_SPAN   0x00010000u

void machine_pci_sync_devices(machine *m)
{
    m->net_io_base = 0;
    for (int i = 0; i < m->pci.count; i++) {
        if (!m->pci.fn[i].present) continue;
        const char *name = m->pci.fn[i].name;
        const int scsi = strcmp(name, "ncr53c810") == 0;
        const int vga = m->pci.fn[i].is_s3 || strcmp(name, "cirrus") == 0;
        const int net = strcmp(name, "ne2000") == 0;
        if (!scsi && !vga && !net) continue;
        const uint8_t *c = m->pci.fn[i].cfg;
        const uint32_t bar0 = ((uint32_t)c[0x10] << 24) | ((uint32_t)c[0x11] << 16)
                            | ((uint32_t)c[0x12] << 8)  |  (uint32_t)c[0x13];
        const uint16_t cmd  = (uint16_t)(((uint16_t)c[0x04] << 8) | c[0x05]);
        if (scsi) {
            scsi_set_io_bar(&m->scsi, bar0, cmd);
            const uint32_t bar1 = ((uint32_t)c[0x14] << 24) | ((uint32_t)c[0x15] << 16) |
                                  ((uint32_t)c[0x16] << 8) | c[0x17];
            m->scsi.ctrl.mem_base = (cmd & 2) ? bar1 & ~15u : 0;
        }
        else if (net) {
            m->net_io_base = (cmd & 1) ? bar0 & ~3u : 0;
        } else {
            m->vga.bar0 = bar0 & ~15u;
            m->vga.pci_cmd = cmd;
        }
    }
}

static int mach_bar_port(uint32_t ea, uint16_t *port)
{
    if (ea < MACH_BAR_BASE || ea >= MACH_BAR_BASE + MACH_BAR_SPAN)
        return 0;
    *port = (uint16_t)(ea - MACH_BAR_BASE);
    return *port < 0x1000u;
}

/* The guest polls BAR offset 0x363 as a shadow of the COM3 line status. */
#define MACH_BAR_UART_LSR  0x363u

static int mach_bar_uart_lsr(machine *m, uint16_t port, uint8_t *out)
{
    const int slot = 2;
    uint8_t lsr = 0;

    if (port != MACH_BAR_UART_LSR)
        return 0;

    uart_read(&m->uart[slot], 5, &lsr);

    /* Force data ready on this alias so the guest's boot poll can complete. */
    if (!(lsr & 0x01u))
        lsr |= 0x01u;

    *out = lsr;
    return 1;
}

static const pci_func *mach_voodoo_decode(const machine *m, uint32_t ea,
                                          uint32_t *offset)
{
    if (!m->voodoo_tmu_count || ea < 0xc0000000u || ea >= 0xff000000u)
        return NULL;
    const pci_func *f = &m->pci.fn[m->voodoo_slot];
    if (!(f->cfg[4] & 2) || !f->cfg[0x13]) return NULL;
    const uint32_t rel = ea - 0xc0000000u - ((uint32_t)f->cfg[0x13] << 24);
    if (rel >= VOODOO_BAR_SIZE) return NULL;
    *offset = rel;
    return f;
}

static uint8_t *mach_bbvideo_decode(machine *m, uint32_t ea, unsigned size)
{
    if (!m->bbvideo.present || ea < 0xc0000000u || ea >= 0xff000000u ||
        !size || size > m->bbvideo.vram_size) return NULL;
    const uint8_t *cfg = m->pci.fn[m->bbvideo_slot].cfg;
    if (!(cfg[4] & 2) || !cfg[0x13]) return NULL;
    const uint32_t rel = ea - 0xc0000000u - ((uint32_t)cfg[0x13] << 24);
    return rel <= m->bbvideo.vram_size - size ? m->bbvideo.vram + rel : NULL;
}

static int mach_vga_decode(const machine *m, uint32_t ea, unsigned size,
                           uint32_t *offset, int *linear)
{
    if ((m->dev_disable & MACH_DEV_VGA) || ea < 0xc0000000u || ea >= 0xff000000u) return 0;
    if (m->s3_enabled && ea >= 0xc00a0000u && (uint64_t)ea + size <= 0xc00c0000u) {
        *offset = ea - 0xc00a0000u;
        *linear = 0;
        return 1;
    }
    if (!(m->vga.pci_cmd & 2) || !m->vga.bar0) return 0;
    const uint32_t relative = ea - 0xc0000000u - m->vga.bar0;
    if ((uint64_t)relative + size > (m->s3_enabled ? S3_BAR_SIZE : VGA_BAR_SIZE)) return 0;
    *offset = relative;
    *linear = 1;
    return 1;
}

static int mach_ncr_decode(const machine *m, uint32_t address, unsigned size, uint32_t *offset)
{
    const uint32_t base = m->scsi.ctrl.mem_base;
    if ((m->dev_disable & MACH_DEV_SCSI) || !base || address < 0xc0000000u ||
        address >= 0xff000000u) return 0;
    const uint32_t relative = address - 0xc0000000u - base;
    if ((uint64_t)relative + size > SCSI_REG_COUNT) return 0;
    *offset = relative;
    return 1;
}

static int mach_ncr_high_io_decode(const machine *m, uint32_t address,
                                  unsigned size, uint32_t *offset)
{
    const uint32_t base = m->scsi.ctrl.io_base & ~3u;
    if ((m->dev_disable & MACH_DEV_SCSI) || !m->scsi.ctrl.io_enabled ||
        address < 0x81000000u || address >= 0xbf800000u || base < 0x1000000u)
        return 0;
    const uint32_t relative = address - MACH_IO_BASE - base;
    if ((uint64_t)relative + size > SCSI_REG_COUNT) return 0;
    *offset = relative;
    return 1;
}

static uint8_t mach_ncr_io_read(void *user, uint32_t port)
{
    machine *m = user;
    uint32_t offset;
    if (port < 0x3f800000u && mach_ncr_high_io_decode(m, MACH_IO_BASE + port, 1, &offset))
        return scsi_reg_read(&m->scsi, offset);
    uint8_t value = 0xff;
    if (port <= UINT16_MAX) machine_io_read(m, (uint16_t)port, &value, 0);
    return value;
}

static void mach_ncr_io_write(void *user, uint32_t port, uint8_t value)
{
    machine *m = user;
    uint32_t offset;
    if (port < 0x3f800000u && mach_ncr_high_io_decode(m, MACH_IO_BASE + port, 1, &offset))
        scsi_reg_write(&m->scsi, offset, value);
    else if (port <= UINT16_MAX)
        machine_io_write(m, (uint16_t)port, value, 0);
}

static void mach_ncr_irq(machine *m)
{
    const int level = m->scsi.ctrl.irq_pending != 0;
    if (level != m->scsi_irq_level) {
        m->scsi_irq_level = level;
        irq_line(&m->irq, 21, level);
    }
}

static int mach_read(void *user, uint32_t ea, unsigned size, uint32_t *out)
{
    machine *m = (machine *)user;

    /* RAM ends below the first MMIO aperture even at the maximum RAM size.
     * A complete RAM access also takes precedence over device backing memory. */
    if ((uint64_t)ea + size <= m->bus.ram_size) {
        const uint8_t *bytes = m->bus.ram + ea;
        switch (size) {
        case 4:
            *out = (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
                   (uint32_t)bytes[2] << 8 | bytes[3];
            return 0;
        case 2:
            *out = (uint32_t)bytes[0] << 8 | bytes[1];
            return 0;
        case 1:
            *out = bytes[0];
            return 0;
        }
    }

    /* PowerPC external exception delivery and the ISA IACK bus cycle are separate. */
    if (!(m->dev_disable & MACH_DEV_PIC) && ea >= 0xbffffff0u && ea < 0xc0000000u &&
        (size == 1 || size == 2 || size == 4)) {
        const int vector = pic_acknowledge(&m->pic);
        const uint32_t byte = (uint32_t)(vector >= 0 ? vector : m->pic.pic[0].vector_base | 7);
        /* The 8-bit ISA vector occupies the first byte of the big-endian read. */
        *out = byte << (8 * (size - 1));
        irq_sync_pic(&m->irq);
        return 0;
    }

    uint32_t ncr_offset;
    if (mach_ncr_decode(m, ea, size, &ncr_offset) ||
        mach_ncr_high_io_decode(m, ea, size, &ncr_offset)) {
        *out = 0;
        for (unsigned i = 0; i < size; i++)
            *out = (*out << 8) | scsi_reg_read(&m->scsi, ncr_offset + i);
        mach_ncr_irq(m);
        return 0;
    }

    uint32_t voodoo_offset = 0;
    const pci_func *voodoo = mach_voodoo_decode(m, ea, &voodoo_offset);
    if (voodoo) {
        if (voodoo_read_pending(&m->voodoo, voodoo_offset, size)) return PPC_BUS_RETRY;
        *out = voodoo_read(&m->voodoo, voodoo_offset, size, voodoo->cfg[0x40]);
        return 0;
    }
    const uint8_t *video = mach_bbvideo_decode(m, ea, size);
    if (video) {
        uint32_t result = 0;
        for (unsigned i = 0; i < size; i++) result = (result << 8) | video[i];
        *out = result;
        return 0;
    }
    uint32_t vga_offset;
    int linear;
    if (mach_vga_decode(m, ea, size, &vga_offset, &linear)) {
        *out = 0;
        for (unsigned i = 0; i < size; i++) {
            uint8_t byte = 0xff;
            if (m->s3_enabled) s3_vram_read(&m->s3, &m->vga, vga_offset + i, linear, &byte);
            else vga_vram_read(&m->vga, vga_offset + i, &byte);
            *out = (*out << 8) | byte;
        }
        return 0;
    }
    if (ea >= MACH_IO_BASE && ea < MACH_IO_BASE + MACH_IO_SIZE &&
        pci_io_read(&m->pci, (uint16_t)(ea - MACH_IO_BASE), size, m->cur_cpu, out))
        return 0;

    if (pci_claims(ea)) {
        uint32_t v = 0;
        for (unsigned i = 0; i < size; i++) {
            uint8_t b = 0xff;
            pci_cfg_read(&m->pci, ea + i, &b);
            v = (v << 8) | b;
        }
        *out = v;
        return 0;
    }

    {
        uint16_t port = 0;
        if (mach_bar_port(ea, &port)) {
            if (pci_io_read(&m->pci, port, size, m->cur_cpu, out)) return 0;
            uint8_t lsr = 0;
            if (size == 1 && mach_bar_uart_lsr(m, port, &lsr)) {
                *out = lsr;
                return 0;
            }
            uint32_t v = 0;
            for (unsigned i = 0; i < size; i++) {
                uint8_t b = 0;
                machine_io_read(m, port == IDE_PORT_BASE ? port : (uint16_t)(port + i),
                                &b, mach_cur_pc(m));
                v = (v << 8) | b;
            }
            *out = v;
            return 0;
        }
    }

    if (ea >= MACH_MB_BASE && (uint64_t)ea + size <= MACH_MB_END) {
        const uint32_t offset = ea - MACH_MB_BASE;
        uint32_t value;
        switch (offset & ~7u) {
        case MACH_MB_CPU0_IMASK: value = m->irq.imask[0]; break;
        case MACH_MB_CPU1_IMASK: value = m->irq.imask[1]; break;
        case 0x2f0: value = m->irq.lines; break;
        case MACH_MB_WAKEUP:
            value = (m->irq.smi_bits & ~0x02000000u) |
                    (m->cur_cpu == 1 ? 0x02000000u : 0);
            break;
        default: value = 0; break;
        }
        *out = 0;
        for (unsigned i = 0; i < size; i++)
            *out = (*out << 8) | ((value >> (8 * (3 - ((offset + i) & 3u)))) & 0xffu);
        return 0;
    }

    if (ea >= MACH_IO_BASE && ea < MACH_IO_BASE + MACH_IO_SIZE) {
        const uint16_t port = (uint16_t)(ea - MACH_IO_BASE);

        if (size == 1) {
            uint8_t v = 0xff;
            machine_io_read(m, port, &v, mach_cur_pc(m));
            *out = v;
            return 0;
        }

        /* Assemble byte-port reads into a big-endian guest value. */
        uint32_t v = 0;
        for (unsigned i = 0; i < size; i++) {
            uint8_t b = 0xff;
            machine_io_read(m, port == IDE_PORT_BASE ? port : (uint16_t)(port + i),
                                &b, mach_cur_pc(m));
            v = (v << 8) | b;
        }
        *out = v;
        return 0;
    }

    /* Other mapped regions keep priority over the fallback. Count each
     * unmapped transaction once, including when the fallback supplies data. */
    if (bebus_read(&m->bus, ea, size, out) == BEBUS_UNMAPPED) {
        uint32_t off = 0;
        mach_devwin_s *w = mach_devwin_at(m, ea, size, &off);
        if (w) {
            uint32_t value = 0;
            for (unsigned i = 0; i < size; i++) value = (value << 8) | w->mem[off + i];
            *out = value;
        }
    }

    return 0;
}

static int mach_dma_read(void *user, uint32_t phys, uint8_t *out)
{
    uint32_t v = 0;
    if (mach_read(user, phys, 1, &v) != 0) return -1;
    *out = (uint8_t)(v & 0xffu);
    return 0;
}

static void mach_invalidate_reservation(ppc_state *cpu, uint32_t address, unsigned size)
{
    if (cpu->reserve_ea == UINT32_MAX) return;
    const uint32_t block = cpu->reserve_ea & ~31u;
    if (address <= block + 31u && (uint64_t)address + size > block)
        cpu->reserve_ea = UINT32_MAX;
}

static int mach_bus_write(machine *m, uint32_t ea, unsigned size, uint32_t val, int from_dma)
{
    uint32_t ncr_offset;
    if (mach_ncr_decode(m, ea, size, &ncr_offset) ||
        mach_ncr_high_io_decode(m, ea, size, &ncr_offset)) {
        for (unsigned i = 0; i < size; i++)
            scsi_reg_write(&m->scsi, ncr_offset + i, (uint8_t)(val >> (8 * (size - 1 - i))));
        mach_ncr_irq(m);
        return 0;
    }

    uint32_t voodoo_offset = 0;
    const pci_func *voodoo = mach_voodoo_decode(m, ea, &voodoo_offset);
    if (voodoo) {
        return voodoo_write(&m->voodoo, voodoo_offset, size, val, voodoo->cfg[0x40],
                            m->voodoo_tmu_count);
    }
    uint8_t *video = mach_bbvideo_decode(m, ea, size);
    if (video) {
        for (unsigned i = 0; i < size; i++)
            video[i] = (uint8_t)(val >> (8 * (size - 1 - i)));
        return 0;
    }
    uint32_t vga_offset;
    int linear;
    if (mach_vga_decode(m, ea, size, &vga_offset, &linear)) {
        for (unsigned i = 0; i < size; i++) {
            const uint8_t byte = (uint8_t)(val >> (8 * (size - 1 - i)));
            if (m->s3_enabled) s3_vram_write(&m->s3, &m->vga, vga_offset + i, linear, byte);
            else vga_vram_write(&m->vga, vga_offset + i, byte);
        }
        return 0;
    }
    if (ea >= MACH_IO_BASE && ea < MACH_IO_BASE + MACH_IO_SIZE &&
        pci_io_write(&m->pci, (uint16_t)(ea - MACH_IO_BASE), size, val)) {
        if (ea >= MACH_IO_BASE + 0xcfcu) machine_pci_sync_devices(m);
        return 0;
    }

    /* Keep the access intact so a multibyte PCI write produces one log entry
     * with the original access width. */
    if (pci_claims(ea)) {
        pci_cfg_write(&m->pci, ea, val, size);
        machine_pci_sync_devices(m);
        return 0;
    }

    {
        uint16_t port = 0;
        if (mach_bar_port(ea, &port)) {
            if (pci_io_write(&m->pci, port, size, val)) {
                if (port >= 0xcfcu) machine_pci_sync_devices(m);
                return 0;
            }
            for (unsigned i = 0; i < size; i++)
                machine_io_write(m, port == IDE_PORT_BASE ? port : (uint16_t)(port + i),
                    (uint8_t)((val >> (8 * (size - 1 - i))) & 0xff),
                    mach_cur_pc(m));
            return 0;
        }
    }

    if (ea >= MACH_IO_BASE && ea < MACH_IO_BASE + MACH_IO_SIZE) {
        const uint16_t port = (uint16_t)(ea - MACH_IO_BASE);

        if (size == 1) {
            machine_io_write(m, port, (uint8_t)val, mach_cur_pc(m));
            return 0;
        }

        for (unsigned i = 0; i < size; i++) {
            const uint8_t b = (uint8_t)(val >> (8 * (size - 1 - i)));
            machine_io_write(m, port == IDE_PORT_BASE ? port : (uint16_t)(port + i), b, mach_cur_pc(m));
        }
        return 0;
    }

    if (ea >= MACH_MB_BASE && (uint64_t)ea + size <= MACH_MB_END) {
        const uint32_t bank = (ea - MACH_MB_BASE) & ~7u;
        const uint32_t mask = val & 0x7fffffffu;
        switch (bank) {
        case MACH_MB_CPU0_IMASK:
        case MACH_MB_CPU1_IMASK: {
            const unsigned cpu = bank == MACH_MB_CPU0_IMASK ? 0 : 1;
            const uint32_t before = m->irq.imask[cpu];
            const uint32_t after = (val & 0x80000000u) ? before | mask : before & ~mask;
            irq_set_imask(&m->irq, cpu, after);
            if (m->verbose) printf("mb: cpu%u imask = %08x\n", cpu, after);
            break;
        }
        case MACH_MB_WAKEUP:
            irq_crossproc(&m->irq, val);
            break;
        case MACH_MB_CPU1_RESET:
            if (val & 0x20000000u) {
                if (m->verbose)
                    printf("mb: cpu1 reset %s\n", (val & 0x80000000u) ? "released" : "asserted");
                if (val & 0x80000000u) mach_start_cpu1(m);
                else m->cpu1_started = 0;
            }
            break;
        }
        return 0;
    }

    if (bebus_write(&m->bus, ea, size, val) == BEBUS_OK) {
        /* A write from another bus initiator invalidates any reservation
         * within the same 32-byte block (MPC603e User's Manual §2.3.4.7). */
        if (from_dma || m->cur_cpu == 1) mach_invalidate_reservation(&m->cpu, ea, size);
        if (from_dma || m->cur_cpu == 0) mach_invalidate_reservation(&m->cpu1, ea, size);
    }

    /* Persist writes to device memory. The guest's allocator stores block
     * allocation bitmaps in these windows. */
    {
        uint32_t off = 0;
        mach_devwin_s *w = mach_devwin_at(m, ea, size, &off);
        if (w) {
            for (unsigned i = 0; i < size; i++)
                w->mem[off + i] = (uint8_t)(val >> (8 * (size - 1 - i)));
        }
    }

    return 0;
}

static int mach_write(void *user, uint32_t ea, unsigned size, uint32_t val)
{
    return mach_bus_write(user, ea, size, val, 0);
}

/* Parse a comma- or space-separated list of devices to disable. */
static uint32_t mach_parse_nodev(const char *spec)
{
    static const struct { const char *name; uint32_t bit; } tab[] = {
        { "fdc",    MACH_DEV_FDC    },
        { "rtc",    MACH_DEV_RTC    },
        { "kbc",    MACH_DEV_KBC    },
        { "uart",   MACH_DEV_UART   },
        { "serial", MACH_DEV_UART   },
        { "dma",    MACH_DEV_DMA    },
        { "pic",    MACH_DEV_PIC    },
        { "pit",    MACH_DEV_PIT    },
        { "vga",    MACH_DEV_VGA    },
        { "cirrus", MACH_DEV_VGA    },
        { "ide",    MACH_DEV_IDE    },
        { "scsi",   MACH_DEV_SCSI   },
        { "cs4231", MACH_DEV_CS4231 },
        { "audio",  MACH_DEV_CS4231 },
        { "ne2000", MACH_DEV_NE2000 },
        { "net",    MACH_DEV_NE2000 },
    };
    uint32_t mask = 0;
    const char *p = spec;

    while (*p) {
        while (*p == ',' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
        const size_t len = (size_t)(p - start);
        if (len == 0) continue;

        for (size_t i = 0; i < sizeof(tab)/sizeof(tab[0]); i++) {
            if (strlen(tab[i].name) == len && strncmp(tab[i].name, start, len) == 0) {
                mask |= tab[i].bit;
                break;
            }
        }
    }
    return mask;
}

void machine_set_cpu_model(machine *m, int cpu_603e)
{
    m->clock_hz = cpu_603e ? BEBUS_CLOCK_HZ_603E : BEBUS_CLOCK_HZ_603;
    m->cpu.pvr = m->cpu1.pvr = cpu_603e ? PPC_PVR_603E : PPC_PVR_603;
}

int machine_init(machine *m, unsigned ram_mb, const void *rom, size_t rom_len)
{
    memset(m, 0, sizeof(*m));
    m->hle_layout.kernel_data = MACH_PEF_DATA_ADDR;
    m->hle_layout.kernel_resident = MACH_PEF_RESIDENT_KERNEL;
    m->hle_layout.kernel_entry_ptr = 0x000845e8u;
    m->hle_layout.code_size = 0x0007c03cu;
    m->hle_layout.data_size = 0x00046030u;
    m->hle_layout.bfs_code = MACH_PEF_BFS_CODE_ADDR;
    m->hle_layout.bfs_data = MACH_PEF_BFS_DATA_ADDR;
    m->hle_layout.bfs_resident = MACH_PEF_RESIDENT_BFS;
    m->hle_layout.heap = MACH_PEF_RESIDENT_BFS + 0x1000u;

    m->ram_mb    = bebus_round_ram(ram_mb);
    m->cpu_count = 2;

    {
        const char *nodev = getenv("BEBOX_NODEV");
        m->dev_disable = (nodev && *nodev) ? mach_parse_nodev(nodev) : 0u;
        if (m->dev_disable)
            printf("bebox: devices disabled by BEBOX_NODEV: %08x\n", m->dev_disable);
    }

    if (bebus_init(&m->bus, m->ram_mb) != 0) return -1;

    /* These noncontiguous windows need individual backing buffers. Without
     * backing, all-ones reads make the guest's block allocator see every bit
     * as occupied. */
    mach_devwin_alloc(m);

    if (rom && rom_len && bebus_set_rom(&m->bus, rom, rom_len) != 0) {
        bebus_free(&m->bus);
        return -1;
    }

    pic_reset(&m->pic);
    pit_reset(&m->pit);
    dma_pair_reset(&m->dma);
    fdc_reset(&m->fdc);
    gameport_reset(&m->gameport);
    rtc_reset(&m->rtc);
    kbc_reset(&m->kbc);
    cs4231_reset(&m->cs4231);
    /* The NIC starts disabled. Enabling it adds the PCI function and claims
     * its I/O ports. */
    memset(&m->ne2000, 0, sizeof m->ne2000);
    pci_reset(&m->pci);
    scsi_reset(&m->scsi);
    scsi_set_dma_ram(&m->scsi, m->bus.ram, m->bus.ram_size);
    m->scsi.dma_io_user = m;
    m->scsi.dma_io_read = mach_ncr_io_read;
    m->scsi.dma_io_write = mach_ncr_io_write;
    /* PCI device numbers are the hardware slot multiplied by eight. */
    pci_add(&m->pci, "mpc105",     0x1057, 0x0001, 0x01, 0x06, 0x00, 0x00u);
    /* Use subclass 1 so the guest finds the PIIX ISA bridge. */
    pci_add(&m->pci, "sio",        0x8086, 0x0484, 0x03, 0x06, 0x01, 0x58u);
    pci_add(&m->pci, "ncr53c810",  0x1000, 0x0001, 0x01, 0x01, 0x00, 0x60u);
    pci_add(&m->pci, "cirrus",     0x1013, 0x00a8, 0x00, 0x03, 0x00, 0x68u);
    ide_reset(&m->ide[0]);
    ide_reset(&m->ide[1]);

    for (int i = 0; i < 4; i++) uart_attach(&m->uart[i], 1);

    vga_reset(&m->vga);
    if (vga_alloc_vram(&m->vga) != 0) {
        fprintf(stderr, "not enough memory for the video card\n");
        bebus_free(&m->bus);
        return -1;
    }

    bbvideo_reset(&m->bbvideo);
    if (m->bbvideo.present) {
        if (bbvideo_alloc_vram(&m->bbvideo) != 0) {
            fprintf(stderr, "not enough memory for bbvideo\n");
            bebus_free(&m->bus);
            return -1;
        }
    }

    ppc_reset(&m->cpu);
    ppc_reset(&m->cpu1);
    machine_set_cpu_model(m, 0);
    irq_init(&m->irq, &m->pic, &m->cpu, &m->cpu1);
    m->irq.log_user       = m;
    m->irq.irq_log        = mach_irq_log;
    m->irq.crossproc_log  = mach_crossproc_log;
    /* Both CPUs share memory and devices and synchronize through the mailbox. */
    m->cpu.bus.user      = m;
    m->cpu.bus.read      = mach_read;
    m->cpu.bus.write     = mach_write;
    m->cpu.bus.translate = NULL;

    m->cpu1.bus.user      = m;
    m->cpu1.bus.read      = mach_read;
    m->cpu1.bus.write     = mach_write;
    m->cpu1.bus.translate = NULL;

    return 0;
}

/* Expose the CD image as a read-only IDE master. The offset is in 512-byte
 * sectors and must be within the image. */
void machine_set_floppy_media(machine *m, bebox_disk *media)
{
    bebox_disk_close(&m->floppy_media);
    m->floppy_media = *media;
    *media = (bebox_disk){0};
    fdc_attach(&m->fdc, m->floppy_media.fh ? &m->floppy_media : NULL);
    mach_fdc_advance(m, 0);
}

int machine_attach_floppy(machine *m, const char *path)
{
    bebox_disk media = {0};
    if (path && *path) {
        const bebox_disk *mounted = &m->floppy_media;
        bebox_disk_reuse current = {&mounted, 1};
        if (strlen(path) >= sizeof media.path ||
            bebox_disk_open_reusing(&media, path, m->startup_media ? m->startup_media : &current) != 0 ||
            !fdc_accepts_media(&media)) {
            bebox_disk_close(&media);
            return media.in_use ? MACHINE_MEDIA_IN_USE : -1;
        }
    }
    machine_set_floppy_media(m, &media);
    return 0;
}

static int mach_attach_ide_view(machine *m, int idx, const char *path)
{
    bebox_disk *dk = &m->ide_media[idx];
    if (dk->blocks > (UINT64_C(1) << 28)) {
        fprintf(stderr, "ide: %s exceeds the 128 GiB LBA28 limit\n", path);
        bebox_disk_close(dk);
        return MACHINE_IDE_TOO_LARGE;
    }
    ide_reset(&m->ide[idx]);
    ide_attach(&m->ide[idx], dk);
    m->ide_selected = !m->ide[0].present && m->ide[1].present;
    return 0;
}

int machine_attach_ide_cd(machine *m, int idx, const char *path,
                          uint64_t cd_offset)
{
    if (idx < 0 || idx > 1) return -1;
    if (!path || !*path) return 0;

    bebox_disk *dk = &m->ide_media[idx];
    if (bebox_disk_open_cd(dk, path) != 0) {
        fprintf(stderr, "ide: cannot open CD image %s\n", path);
        return -1;
    }

    /* Log the CD image before checking the offset, including on failure. */
    fprintf(stderr, "cd: %s: %llu blocks of %u bytes (%u byte sectors, data at +%u)\n",
            path, (unsigned long long)dk->blocks, dk->block_size, dk->sector_bytes, dk->data_offset);

    if (bebox_disk_set_ide_view(dk, cd_offset) != 0) {
        fprintf(stderr, "ide: CD offset %llu beyond the end of %s\n",
                (unsigned long long)cd_offset, path);
        bebox_disk_close(dk);
        return -1;
    }
    fprintf(stderr, "ide: drive %d: CD image %s as read-only disk, %llu sectors from sector %llu\n",
            idx, path, (unsigned long long)dk->blocks, (unsigned long long)cd_offset);

    return mach_attach_ide_view(m, idx, path);
}

int machine_attach_ide(machine *m, int idx, const char *path)
{
    if (idx < 0 || idx > 1) return -1;
    if (!path || !*path) return 0;

    bebox_disk *dk = &m->ide_media[idx];
    if (bebox_disk_open_reusing(dk, path, m->startup_media) != 0) {
        fprintf(stderr, "ide: %s\n", dk->err);
        return dk->in_use ? MACHINE_MEDIA_IN_USE : -1;
    }

    fprintf(stderr, "ide: drive %d: %s, %llu sectors (%u MB)\n", idx, path,
            (unsigned long long)dk->blocks,
            (unsigned)((dk->size_bytes / (1024 * 1024))));

    return mach_attach_ide_view(m, idx, path);
}

int machine_enable_net(machine *m)
{
    if (!m) return -1;
    if (m->ne2000.present) return 0;

    ne2000_reset(&m->ne2000);

    pci_add(&m->pci, "ne2000", 0x10ec, 0x8029, 0x00, 0x02, 0x00, 0x78u);
    return 0;
}

int machine_enable_bbvideo(machine *m)
{
    if (!m) return -1;
    if (m->bbvideo.present) return 0;
    if (bbvideo_alloc_vram(&m->bbvideo) != 0) return -1;
    const int slot = pci_add_bbvideo(&m->pci);
    if (slot < 0) {
        bbvideo_free(&m->bbvideo);
        return -1;
    }
    m->bbvideo_slot = (unsigned)slot;
    m->bbvideo.present = 1;
    return 0;
}

int machine_enable_s3(machine *m)
{
    if (!m || pci_select_s3(&m->pci) != 0) return -1;
    if (!m->s3_enabled) s3_reset(&m->s3);
    m->s3_enabled = 1;
    machine_pci_sync_devices(m);
    return 0;
}

static void scsi_cd_view(bebox_disk *disk)
{
    if (disk->kind != BEBOX_MEDIA_CDROM) return;
    bfs_volume volume;
    if (bfs_open_volume(&volume, disk, 0) != BFS_OK || !volume.found_by_optical_scan ||
        volume.volume_offset % disk->block_size != 0) return;

    /* A discovered PowerPC volume on a hybrid disc is presented at LBA 0.
     * Partitioned discs keep their partition map and its original LBAs. */
    disk->logical_offset = volume.volume_offset;
    disk->blocks -= volume.volume_offset / disk->block_size;
    fprintf(stderr, "scsi: CD volume '%s' at %llu MB, shown from there\n", volume.sb.name,
            (unsigned long long)(volume.volume_offset >> 20));
}

int machine_attach_scsi(machine *m, int id, const char *path)
{
    if (id < 0 || id >= SCSI_MAX_ID || m->scsi.tgt[id].present) return -1;
    if (!path || !*path) return 0;
    if (!strcmp(path, BEBOX_EMPTY_SCSI_CD)) return machine_attach_empty_cd(m, id, 2048);

    bebox_disk *dk = &m->scsi_media[id];
    if (bebox_disk_open_reusing(dk, path, m->startup_media) != 0) {
        if (dk->in_use) {
            fprintf(stderr, "scsi: %s\n", dk->err);
            return MACHINE_MEDIA_IN_USE;
        }
        /* Match the original open error wording for each media type. */
        if (bebox_path_is_cd(path))
            fprintf(stderr, "scsi: cannot open the CD image %s\n", path);
        else
            fprintf(stderr, "scsi: cannot open %s\n", path);
        return -1;
    }

    scsi_cd_view(dk);
    const int optical = dk->kind == BEBOX_MEDIA_CDROM;
    const char *kind = optical ? "CD-ROM" : "disk";
    fprintf(stderr, "scsi: ID %d: %s, %s, %llu blocks of %u bytes (%u MB)%s\n",
            id, path, kind,
            (unsigned long long)dk->blocks,
            (unsigned)dk->block_size,
            (unsigned)((optical ? bebox_disk_logical_size(dk) : dk->size_bytes) >> 20),
            dk->read_only ? ", read-only" : "");

    scsi_attach(&m->scsi, id, dk);
    return 0;
}

int machine_change_scsi_cd(machine *m, int id, const char *path)
{
    if (id < 0 || id >= SCSI_MAX_ID) return -1;
    bebox_disk *slot = &m->scsi_media[id];
    const unsigned block_size = slot->block_size == 512 ? 512 : 2048;
    bebox_disk replacement;
    if (path) {
        if (strlen(path) >= sizeof m->scsi.tgt[id].replacement_cd) return -1;
        if (!bebox_path_is_cd(path) || bebox_disk_open(&replacement, path) != 0) return -1;
        scsi_cd_view(&replacement);
        replacement.block_size = block_size;
        replacement.blocks = bebox_disk_logical_size(&replacement) / block_size;
    }
    if (scsi_change_cd(&m->scsi, id, path ? &replacement : NULL) != 0) {
        if (path) bebox_disk_close(&replacement);
        return -1;
    }

    if (m->scsi.ctrl.transfer_disk == slot) m->scsi.ctrl.transfer_disk = NULL;
    bebox_disk_close(slot);
    snprintf(m->scsi.tgt[id].replacement_cd, sizeof m->scsi.tgt[id].replacement_cd,
             "%s", path ? path : "");
    if (path) {
        *slot = replacement;
        m->scsi.tgt[id].disk = slot;
        printf("scsi: CD %s inserted, %u MB\n", path,
               (unsigned)(bebox_disk_logical_size(slot) >> 20));
    } else {
        *slot = (bebox_disk){.kind = BEBOX_MEDIA_CDROM, .read_only = 1, .block_size = block_size};
        m->scsi.tgt[id].disk = slot;
        puts("scsi: CD ejected");
    }
    return 0;
}

int machine_attach_empty_cd(machine *m, int id, unsigned block_size)
{
    if (id < 0 || id >= SCSI_MAX_ID || m->scsi.tgt[id].present ||
        (block_size != 512 && block_size != 2048)) return -1;
    bebox_disk *slot = &m->scsi_media[id];
    *slot = (bebox_disk){.kind = BEBOX_MEDIA_CDROM, .read_only = 1, .block_size = block_size};
    scsi_attach(&m->scsi, id, slot);
    m->scsi.tgt[id].media_present = 0;
    return 0;
}

void machine_detach_scsi_media(machine *m, machine_scsi_media *media)
{
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i) {
        media->disk[i] = m->scsi_media[i];
        media->target[i] = m->scsi.tgt[i];
        m->scsi_media[i] = (bebox_disk){0};
        m->scsi.tgt[i] = (scsi_target){0};
    }
    m->scsi.ctrl.transfer_disk = NULL;
}

void machine_reattach_scsi_media(machine *m, machine_scsi_media *media)
{
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i) {
        m->scsi_media[i] = media->disk[i];
        m->scsi.tgt[i] = media->target[i];
        m->scsi.tgt[i].disk = m->scsi.tgt[i].present ? &m->scsi_media[i] : NULL;
        media->disk[i] = (bebox_disk){0};
        media->target[i] = (scsi_target){0};
    }
}

void machine_close_scsi_media(machine_scsi_media *media)
{
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i) bebox_disk_close(&media->disk[i]);
}

uint8_t machine_sample_panel_leds(machine *m)
{
    if (m->panel_leds_written || m->panel_leds) return m->panel_leds;

    const uint64_t previous = m->panel_activity.clocks;
    const uint64_t elapsed = previous && m->run_clocks >= previous ? m->run_clocks - previous : 0;
    if (previous && m->run_clocks >= previous && elapsed < m->clock_hz / 4u)
        return m->panel_activity.levels;

    /* Some guests leave the latch alone. Estimate their load over a quarter
     * second of guest time, including idle clocks advanced by the scheduler. */
    const ppc_state *const cpus[] = {&m->cpu, &m->cpu1};
    uint8_t levels = 0;
    for (unsigned i = 0; i < 2; ++i) {
        const ppc_state *cpu = cpus[i];
        const uint64_t total = m->panel_activity.total[i];
        const uint64_t idle = m->panel_activity.idle[i];
        if (elapsed && (i == 0 || m->cpu1_started) &&
            cpu->insn_count >= total && cpu->idle_insns >= idle) {
            const uint64_t clocks = cpu->insn_count - total;
            const uint64_t idle_clocks = cpu->idle_insns - idle;
            const uint64_t busy = clocks > idle_clocks ? clocks - idle_clocks : 0;
            const unsigned level = busy >= elapsed ? 15u : (unsigned)(15.0 * busy / elapsed + 0.5);
            levels |= (uint8_t)(level << (i == 0 ? 4 : 0));
        }
        m->panel_activity.total[i] = cpu->insn_count;
        m->panel_activity.idle[i] = cpu->idle_insns;
    }
    m->panel_activity.clocks = m->run_clocks;
    m->panel_activity.levels = levels;
    return levels;
}

void machine_reset(machine *m)
{
    gameport_reset(&m->gameport);
    const uint32_t kbc_clock = m->kbc.clock_hz;
    kbc_reset(&m->kbc);
    m->kbc.clock_hz = kbc_clock;
    memset(m->kbc_irq_level, 0, sizeof m->kbc_irq_level);
    pic_reset(&m->pic);
    pit_reset(&m->pit);
    m->pit_phase = 0;
    vga_reset(&m->vga);
    if (m->s3_enabled) s3_reset(&m->s3);
    voodoo_reset(&m->voodoo);
    m->ide_selected = !m->ide[0].present && m->ide[1].present;
    m->video_tick_clocks = 0;
    bbvideo_reset(&m->bbvideo);   /* Keep VRAM contents across reset. */
    const uint32_t pvr = m->cpu.pvr;
    ppc_reset(&m->cpu);
    m->cpu.pvr = pvr;
    irq_init(&m->irq, &m->pic, &m->cpu, &m->cpu1);
    m->irq.log_user       = m;
    m->irq.irq_log        = mach_irq_log;
    m->irq.crossproc_log  = mach_crossproc_log;
    m->cpu.bus.user      = m;
    m->cpu.bus.read      = mach_read;
    m->cpu.bus.write     = mach_write;
    m->stop = 0;
}

void machine_set_entry(machine *m, uint32_t pc)
{
    m->cpu.pc = pc;
}

enum { HLE_RESET_OFFSET = 0x100, HLE_RESET_CALL = 0x04000001 };

static int hle_firmware_call(void *user, uint32_t physical, uint32_t instruction)
{
    machine *m = user;
    if (physical != BEBUS_ROM_BASE + HLE_RESET_OFFSET || instruction != HLE_RESET_CALL)
        return 0;
    if (m->cur_cpu != 0) return -1;
    m->restart_requested = 1;
    m->stop = 1;
    return 1;
}

void machine_install_hle_firmware(machine *m)
{
    /* The HLE boot nub uses a reserved instruction at the reset vector. */
    const uint8_t reset[] = {0x04, 0, 0, 1};
    memcpy(m->bus.rom + HLE_RESET_OFFSET, reset, sizeof reset);
    m->cpu.bus.firmware_call = hle_firmware_call;
    m->cpu1.bus.firmware_call = hle_firmware_call;
}

static void mach_cpu_soft_reset(ppc_state *cpu, unsigned id)
{
    const ppc_bus bus = cpu->bus;
    const int mmu = cpu->mmu_603;
    const uint32_t pvr = cpu->pvr;
    const uint64_t timebase = cpu->tb_ticks, instructions = cpu->insn_count;
    const uint64_t idle = cpu->idle_insns;
    const uint32_t remainder = cpu->tb_clock_remainder;
    int (*exception)(ppc_state *, unsigned) = cpu->exception;
    ppc_reset(cpu);
    cpu->bus = bus;
    cpu->exception = exception;
    cpu->mmu_603 = mmu;
    cpu->pvr = pvr;
    cpu->msr = PPC_MSR_IP;
    cpu->cpu_id = (int)id;
    cpu->tb_ticks = timebase;
    cpu->tb_clock_remainder = remainder;
    cpu->insn_count = instructions;
    cpu->idle_insns = idle;
}

static void mach_start_cpu1(machine *m)
{
    if (m->cpu1_started || m->cpu_count < 2) return;

    /* Both firmware modes enter the reset vector on mailbox release.
     * The HLE loader sets up its secondary trampoline during cold boot. */
    mach_cpu_soft_reset(&m->cpu1, 1);
    m->cpu1_started = 1;
}

static void mach_cpu_clock(machine *m, ppc_state *cpu, unsigned index)
{
    /* The clock divider keeps TB and DEC at 8,333,333 Hz on both CPUs. */
    const uint32_t divisor = m->clock_hz == BEBUS_CLOCK_HZ_603E ? 16u : 8u;
    if (++cpu->tb_clock_remainder < divisor) return;
    cpu->tb_clock_remainder = 0;
    cpu->tb_ticks++;
    if (ppc_dec_tick(cpu, 1)) m->dec_irqs[index]++;
}

/* A full SST-1 FIFO holds the shared bus until the display catches up.
 * Keep time bases and decrementers running during these wait states. */
static int mach_video_wait(const machine *m)
{
    return m->voodoo_tmu_count && m->voodoo.queue_count &&
           voodoo_fifo_full(&m->voodoo);
}

static void mach_kbc_reset_cpu(machine *m)
{
    if (!m->kbc.reset_requested) return;
    m->kbc.reset_requested = 0;
    ++m->kbc_reset_count;
    mach_cpu_soft_reset(&m->cpu, 0);
    fputs("kbc: system reset requested\n", stderr);
}

enum { DR6_KERNEL_ENTRY = 0x42cc, DR6_ENTRY_DESCRIPTOR = 0x36ed0,
       DR6_PCI_KEY = 0x38cf0 };

static uint32_t boot_item_word(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int boot_item_overlap(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size)
{
    return (uint64_t)a + a_size > b && (uint64_t)b + b_size > a;
}

static void mach_dr6_pci_handoff(machine *m)
{
    static const char v2_key[] = "pci_table_v2", v5_key[] = "pci_table_v5";
    /* 1.1d6 PEF entry stub and its PCI lookup key identify the loaded
     * kernel before it copies the firmware boot items onto its heap. */
    static const uint8_t entry_stub[] = {
        0x48, 0x00, 0x00, 0x0d, 0, 0, 0, 0, 0, 0, 0, 0,
        0x7c, 0x68, 0x02, 0xa6, 0xc8, 0x03, 0, 0,
        0xfd, 0xfe, 0x05, 0x8e, 0x48, 0x00, 0x65, 0xa8
    };
    uint8_t *ram = m->bus.ram;
    const uint32_t limit = m->bus.ram_size;
    if (limit < DR6_PCI_KEY + sizeof v2_key ||
        boot_item_word(ram + 0x3014) != 0xfeedbabe ||
        boot_item_word(ram + 0x3018) != DR6_ENTRY_DESCRIPTOR ||
        boot_item_word(ram + DR6_ENTRY_DESCRIPTOR) != DR6_KERNEL_ENTRY ||
        memcmp(ram + DR6_KERNEL_ENTRY, entry_stub, sizeof entry_stub) ||
        memcmp(ram + DR6_PCI_KEY, v2_key, sizeof v2_key))
        return;

    enum { V5_SIZE = 120, V2_SIZE = 112, MAX_ROWS = 64, HEADER_SIZE = 16 };
    uint32_t table = 0, table_name = 0, table_data = 0, table_size = 0;
    uint32_t item = boot_item_word(ram + 0x301c);
    for (unsigned count = 0; item && count < 256; count++) {
        if ((item & 3) || item > limit - HEADER_SIZE) return;
        const uint8_t *node = ram + item;
        const uint32_t name = boot_item_word(node + 4);
        if (name >= limit) return;
        if (name <= limit - sizeof v2_key && !memcmp(ram + name, v2_key, sizeof v2_key))
            return;
        if (name <= limit - sizeof v5_key && !memcmp(ram + name, v5_key, sizeof v5_key)) {
            if (table) return;
            table = item;
            table_name = name;
            table_size = boot_item_word(node + 8);
            table_data = boot_item_word(node + 12);
        }
        item = boot_item_word(node);
    }
    if (item || !table || !table_size || table_size > MAX_ROWS * V5_SIZE ||
        table_size % V5_SIZE || table_data < DR6_PCI_KEY + sizeof v2_key ||
        table_data > limit - table_size ||
        boot_item_overlap(table_data, table_size, table, HEADER_SIZE) ||
        boot_item_overlap(table_data, table_size, table_name, sizeof v5_key) ||
        boot_item_overlap(table_name, sizeof v5_key, table, HEADER_SIZE))
        return;

    /* DR7's inverse conversion documents the v2 layout. BAR values and
     * sizes are already big endian, so preserve their byte representation. */
    static const struct { uint8_t dst, src, len; } fields[] = {
        {0, 4, 3}, {3, 15, 1}, {4, 0, 4}, {8, 7, 1}, {9, 8, 7},
        {16, 24, 12}, {28, 36, 24}, {52, 60, 24}, {76, 84, 24},
        {100, 108, 6}, {106, 114, 4}
    };
    const unsigned rows = table_size / V5_SIZE;
    for (unsigned i = 0; i < rows; i++) {
        const uint8_t *src = ram + table_data + i * V5_SIZE;
        uint8_t row[V2_SIZE] = {0};
        for (unsigned f = 0; f < sizeof fields / sizeof fields[0]; f++)
            memcpy(row + fields[f].dst, src + fields[f].src, fields[f].len);
        memcpy(ram + table_data + i * V2_SIZE, row, sizeof row);
    }
    const unsigned size = rows * V2_SIZE;
    ram[table + 8] = ram[table + 9] = 0;
    ram[table + 10] = (uint8_t)(size >> 8);
    ram[table + 11] = (uint8_t)size;
    memcpy(ram + table_name, v2_key, sizeof v2_key);
    fprintf(stderr, "rom: converted %u PCI boot records for BeOS DR6 (v5 to v2)\n", rows);
}

static int mach_execute_instruction(machine *m, ppc_state *cpu, unsigned index)
{
    if (cpu->pc == DR6_KERNEL_ENTRY && index == 0 && m->bus.rom_present &&
        !(cpu->msr & PPC_MSR_IR))
        mach_dr6_pci_handoff(m);
    if (m->hook_enabled && cpu->pc == m->hook_pc)
        cpu->gpr[m->hook_register] = m->hook_value;
    if (m->dump_instruction && cpu->pc == m->dump_pc) {
        m->dump_instruction(m, index);
        m->dump_instruction = NULL;
    }
    const uint32_t pc = cpu->pc;
    const int result = ppc_step(cpu);
    if (result < 0 && index == 1) {
        m->cpu1_started = 0;
        if (m->stop_on_cpu1_fault) m->stop = 1;
        if (m->cpu1_illegal++ == 0) {
            m->cpu1_illegal_pc = pc;
            fprintf(stderr, "cpu1 stopped: pc=%08x instruction=%08x msr=%08x (unimplemented instruction)\n",
                    m->cpu1_illegal_pc, cpu->illegal_instruction, cpu->msr);
        }
    }
    return result;
}

/* Recognize the BeOS IDE loop by its instructions and relative calls.
 * Resolve calls against the current load address.
 * Verify the resolved wrappers too, since their descriptors are writable. */
static const uint32_t ide_read_loop[] = {
    0x8082b19c, 0x387f0000, 0x81840018, 0, 0x80410014,
    0xb07e0000, 0x3bde0002, 0x7c1ee840, 0x4180ffe0
};
static const uint32_t ide_write_loop[] = {
    0x80a2b19c, 0x387f0000, 0xa09e0000, 0x3bde0002, 0x8185001c,
    0, 0x80410014, 0x7c1ee840, 0x4180ffe0
};
static const uint32_t ide_pef_glue[] = {
    0x800c0000, 0x90410014, 0x7c0903a6, 0x804c0004, 0x4e800420
};
static const uint32_t ide_read_leaf[] = {
    0x7c0802a6, 0x93e1fffc, 0x90010008, 0x9421ffc0, 0x3be30000, 0,
    0x2c030000, 0x4080000c, 0x38600000, 0x48000020, 0x808282f8,
    0x54632036, 0x57e0043e, 0x80840000, 0x7c64182e, 0x7c63022e,
    0x7c0006ac, 0x80010048, 0x38210040, 0x7c0803a6, 0x83e1fffc, 0x4e800020
};
static const uint32_t ide_write_leaf[] = {
    0x7c0802a6, 0xbfc1fff8, 0x90010008, 0x9421ffc0, 0x3bc30000, 0x3be40000,
    0, 0x2c030000, 0x41800020, 0x808282f8, 0x54632036, 0x57c0043e,
    0x80840000, 0x7c64182e, 0x7fe3032e, 0x7c0006ac, 0x80010048, 0x38210040,
    0x7c0803a6, 0xbbc1fff8, 0x4e800020
};
static const uint32_t ide_bus_zero[] = { 0x38600000, 0x4e800020 }; /* li r3,0; blr */

typedef struct {
    machine *m;
    const ppc_state *cpu;
    uint32_t buffer, bytes, stack;
} mach_ide_probe;

/* The linkage and wrapper can touch offsets -64 through +20 from r1. */
enum { IDE_PEF_STACK_BELOW = 64, IDE_PEF_STACK_BYTES = 88 };

static int mach_ide_ram(const mach_ide_probe *probe, uint32_t ea, unsigned size,
                        int fetch, int store, uint32_t *pa)
{
    /* Each probe covers one resident page. RAM/MMIO is resolved before any
     * FIFO read. Falling back on a miss lets PPC raise its usual exception. */
    return size <= 0x1000u - (ea & 0xfffu) &&
           ppc_address_resident(probe->cpu, ea, fetch, store, pa) &&
           (uint64_t)*pa + size <= probe->m->bus.ram_size;
}

static int mach_ranges_overlap(uint32_t a, unsigned a_size, uint32_t b, unsigned b_size)
{
    return (uint64_t)a + a_size > b && (uint64_t)b + b_size > a;
}

static int mach_ide_match(const mach_ide_probe *probe, uint32_t ea,
                          const uint32_t *signature, unsigned count, uint32_t *callee)
{
    uint32_t pa;
    const unsigned size = 4 * count;
    if ((ea & 3) || !mach_ide_ram(probe, ea, size, 1, 0, &pa) ||
        mach_ranges_overlap(pa, size, probe->buffer, probe->bytes) ||
        mach_ranges_overlap(pa, size, probe->stack, IDE_PEF_STACK_BYTES)) return 0;
    for (unsigned i = 0; i < count; i++) {
        uint32_t word;
        mach_read(probe->m, pa + 4 * i, 4, &word);
        if (signature[i]) {
            if (word != signature[i]) return 0;
        } else {
            if (!callee || (word & 0xfc000003u) != 0x48000001u) return 0; /* relative BL */
            const uint32_t delta = (word & 0x03fffffcu) -
                                   ((word & 0x02000000u) ? 0x04000000u : 0);
            *callee = ea + 4 * i + delta;
        }
    }
    return 1;
}

static int mach_ide_peek(const mach_ide_probe *probe, uint32_t ea, uint32_t *value)
{
    uint32_t pa;
    return !(ea & 3) && mach_ide_ram(probe, ea, 4, 0, 0, &pa) &&
           !mach_ranges_overlap(pa, 4, probe->buffer, probe->bytes) &&
           !mach_ranges_overlap(pa, 4, probe->stack, IDE_PEF_STACK_BYTES) &&
           mach_read(probe->m, pa, 4, value) == 0;
}

static unsigned mach_try_ide_slice(machine *m, ppc_state *cpu, unsigned budget)
{
    if (budget < 2 || cpu->gpr[31] != IDE_PORT_BASE || m->disable_ide_shortcut || m->tracing ||
        m->hook_enabled ||
        m->dump_instruction || cpu->bus.instruction_trace || cpu->exit_code ||
        (cpu->msr & (PPC_MSR_PR | PPC_MSR_LE | PPC_MSR_TGPR | PPC_MSR_SE | PPC_MSR_BE)) ||
        cpu->bus.user != m || cpu->bus.read != mach_read || cpu->bus.write != mach_write ||
        cpu->bus.translate || (m->dev_disable & MACH_DEV_IDE) ||
        m->ide[0].slowide || m->ide[1].slowide ||
        (!(m->dev_disable & MACH_DEV_SCSI) && scsi_claims_bus(&m->scsi, IDE_PORT_BASE)))
        return 0;

    const ide_dev *ide = &m->ide[m->ide_selected];
    const int writing = ide->cmd == IDE_CMD_WRITE || ide->cmd == 0x31;
    if (!ide->present || (ide->status & (IDE_STATUS_DRQ | IDE_STATUS_ERR)) != IDE_STATUS_DRQ ||
        (ide->devctl & 4) || ide->buf_len != IDE_SECTOR_BYTES || ide->buf_pos >= ide->buf_len ||
        (ide->buf_pos & 1) ||
        (writing ? ide->remaining <= 0 : ide->cmd != IDE_CMD_READ &&
                   ide->cmd != 0x21 && ide->cmd != IDE_CMD_IDENTIFY)) return 0;

    const uint32_t start = cpu->gpr[30], end = cpu->gpr[29], sp = cpu->gpr[1];
    if (start >= end || ((start | end) & 1) || end - start > ide->buf_len - ide->buf_pos ||
        sp < IDE_PEF_STACK_BELOW || sp > UINT32_MAX - (IDE_PEF_STACK_BYTES - IDE_PEF_STACK_BELOW) ||
        (sp & 3)) return 0;
    const unsigned charge = (end - start) / 2 + 1;
    if (charge > budget) return 0;

    /* All other devices are serviced at the slice boundary. A DEC interrupt
     * may be due sooner, and IDE may raise one on the last word of this batch. */
    const unsigned divisor = m->clock_hz == BEBUS_CLOCK_HZ_603E ? 16u : 8u;
    if ((cpu->msr & PPC_MSR_EE) &&
        (cpu->dec_pending || irq_ready_cpu(&m->irq, (unsigned)m->cur_cpu) ||
         (uint64_t)charge + cpu->tb_clock_remainder > ((uint64_t)cpu->dec + 1) * divisor))
        return 0;

    mach_ide_probe probe = { .m = m, .cpu = cpu, .bytes = end - start };
    uint32_t glue, table, descriptor, leaf, toc, bus_zero, io_global, io_bases, io_base, port;
    if (!mach_ide_ram(&probe, start, probe.bytes, 0, !writing, &probe.buffer) ||
        !mach_ide_ram(&probe, sp - IDE_PEF_STACK_BELOW, IDE_PEF_STACK_BYTES, 0, 1, &probe.stack) ||
        mach_ranges_overlap(probe.stack, IDE_PEF_STACK_BYTES, probe.buffer, probe.bytes) ||
        !mach_ide_match(&probe, cpu->pc, writing ? ide_write_loop : ide_read_loop, 9, &glue) ||
        !mach_ide_match(&probe, glue, ide_pef_glue, sizeof ide_pef_glue / 4, NULL) ||
        !mach_ide_peek(&probe, cpu->gpr[2] - 20068, &table) ||
        !mach_ide_peek(&probe, table + (writing ? 28 : 24), &descriptor) ||
        !mach_ide_peek(&probe, descriptor, &leaf) ||
        !mach_ide_peek(&probe, descriptor + 4, &toc) ||
        !mach_ide_match(&probe, leaf, writing ? ide_write_leaf : ide_read_leaf,
                        writing ? sizeof ide_write_leaf / 4 : sizeof ide_read_leaf / 4, &bus_zero) ||
        !mach_ide_match(&probe, bus_zero, ide_bus_zero, sizeof ide_bus_zero / 4, NULL) ||
        !mach_ide_peek(&probe, toc - 32008, &io_global) ||
        !mach_ide_peek(&probe, io_global, &io_bases) ||
        !mach_ide_peek(&probe, io_bases, &io_base) ||
        !ppc_address_resident(cpu, io_base + IDE_PORT_BASE, 0, writing, &port) ||
        (port != MACH_IO_BASE + IDE_PORT_BASE && port != MACH_BAR_BASE + IDE_PORT_BASE))
        return 0;

    for (unsigned i = 0; i < probe.bytes; i += 2) {
        uint32_t word;
        /* The machine bus packs the two data-port byte lanes in PPC order. */
        if (writing) {
            mach_read(m, probe.buffer + i, 2, &word);
            mach_write(m, port, 2, word);
        } else {
            mach_read(m, port, 2, &word);
            mach_write(m, probe.buffer + i, 2, word);
        }
        cpu->gpr[writing ? 4 : 3] = word;
    }
    cpu->gpr[30] = end;
    cpu->cr = ppc_cr_field_set(cpu->cr, 0, 2u | ((cpu->xer & PPC_XER_SO) != 0));
    cpu->pc += sizeof ide_read_loop;
    cpu->idle_branch = 0;
    cpu->insn_count += charge;
    return charge;
}

static int mach_idle_branch(const machine *m, const ppc_state *cpu);
static uint64_t mach_idle_dec_deadline(const ppc_state *cpu, uint32_t divisor);
static void mach_idle_cpu_advance(machine *m, ppc_state *cpu, unsigned index,
                                  uint32_t divisor, uint32_t clocks);

static void mach_deliver_interrupt(machine *m, ppc_state *cpu, unsigned index)
{
    /* MPC603e Table 4-3 ranks SMI and external interrupts above DEC. */
    if (!(cpu->msr & PPC_MSR_EE)) return;
    if ((m->irq.pending[index] || m->irq.smi[index]) && irq_deliver(&m->irq, index)) return;
    if (cpu->dec_pending) {
        ppc_raise(cpu, PPC_VEC_DECREMENTER);
        cpu->dec_pending = 0;
    }
}

static int mach_run_slice(machine *m, ppc_state *s, uint32_t clocks, int cpu_index)
{
    uint32_t budget;
    int total = 0;

    if (clocks == 0) return 0;
    budget = clocks / (MACH_TB_PER_INSN ? MACH_TB_PER_INSN : 1u);
    if (budget == 0) budget = 1;
    const uint32_t divisor = m->clock_hz == BEBUS_CLOCK_HZ_603E ? 16u : 8u;
    mach_kbc_reset_cpu(m);

    while (budget > 0) {
        if (m->stop || s->exit_code) break;

        if (mach_video_wait(m)) {
            for (unsigned i = 0; i < budget; ++i)
                mach_cpu_clock(m, s, (unsigned)cpu_index);
            total += (int)budget;
            break;
        }

        mach_deliver_interrupt(m, s, (unsigned)cpu_index);

        /* The peer and devices run at slice boundaries. Only DEC can
         * interrupt a verified idle branch before the end of this turn. */
        if (s->idle_branch && budget >= 16 && !m->tracing && !m->hook_enabled &&
            !m->dump_instruction && !s->bus.instruction_trace && mach_idle_branch(m, s)) {
            const uint64_t deadline = mach_idle_dec_deadline(s, divisor);
            const uint32_t idle = deadline < budget ? (uint32_t)deadline : budget;
            mach_idle_cpu_advance(m, s, (unsigned)cpu_index, divisor, idle);
            if (cpu_index == 0) m->idle_batch_clocks += idle;
            budget -= idle;
            total += (int)idle;
            continue;
        }

        m->cur_cpu = cpu_index;
        m->video_slice_clocks = (unsigned)total;
        const unsigned fast_charge = mach_try_ide_slice(m, s, budget);
        const unsigned charge = fast_charge ? fast_charge : 1;
        const int r = fast_charge ? 1 : mach_execute_instruction(m, s, (unsigned)cpu_index);
        m->cur_cpu = 0;
        m->video_slice_clocks = 0;

        if (fast_charge) {
            s->spin_pc = 0;
            s->spin_count = 0;
        }

        if (r < 0) return total > 0 ? total : -1;
        budget -= charge;
        for (unsigned i = 0; i < charge; i++) mach_cpu_clock(m, s, (unsigned)cpu_index);
        mach_kbc_reset_cpu(m);
        total += (int)(charge * MACH_TB_PER_INSN);
    }
    return total;
}

/* Device time advances once for the whole machine, including with two CPUs. */
static void mach_video_advance(machine *m, unsigned clocks)
{
    const unsigned interval = 1000;
    while (clocks >= interval - m->video_tick_clocks) {
        clocks -= interval - m->video_tick_clocks;
        m->video_tick_clocks = 0;
        vga_retrace_tick(&m->vga, interval, m->clock_hz);
        if (m->voodoo_tmu_count)
            voodoo_tick(&m->voodoo, interval, m->clock_hz,
                        m->pci.fn[m->voodoo_slot].cfg[0x40], m->voodoo_tmu_count);
    }
    m->video_tick_clocks += clocks;
}

static void mach_fdc_advance(machine *m, uint32_t clocks)
{
    fdc_tick(&m->fdc, clocks);
    if (m->gameport_enabled) gameport_tick(&m->gameport, clocks);
    if (m->floppy_media.fh && !(m->dev_disable & (MACH_DEV_FDC | MACH_DEV_DMA)))
        fdc_run_dma(&m->fdc, &m->dma.master, mach_dma_read, mach_dma_write, m);
    const int level = m->fdc.irq_pending && (m->fdc.dor & 8);
    if (level != m->fdc_irq_level) {
        m->fdc_irq_level = level;
        irq_line_routed(&m->irq, 13, 6, level);
    }
}

static int mach_dma_write(void *user, uint32_t phys, uint8_t byte)
{
    return mach_bus_write(user, phys, 1, byte, 1);
}

static void mach_pit_advance(machine *m, uint32_t clocks)
{
    const uint64_t phase = m->pit_phase + (uint64_t)clocks * MACH_PIT_HZ;
    if (phase < m->clock_hz) {
        m->pit_phase = (uint32_t)phase;
        return;
    }
    const uint32_t ticks = (uint32_t)(phase / m->clock_hz);
    m->pit_phase = (uint32_t)(phase % m->clock_hz);
    if (pit_tick(&m->pit, ticks)) {
        pic_raise(&m->pic, 0, 1);
        irq_sync_pic(&m->irq);
    }
}

static unsigned mach_audio_enabled(const machine *m)
{
    if (m->dev_disable & MACH_DEV_CS4231) return 0;
    const unsigned control = m->cs4231.regs[9];
    return (control & 3u) & ~(control >> 6);
}

static void mach_capture_frame(machine *m)
{
    cs4231_dev *codec = &m->cs4231;
    uint8_t silence;
    const unsigned frame_bytes = cs4231_capture_silence(codec, &silence);
    for (unsigned written = 0; written < frame_bytes;) {
        const unsigned bytes = dma_channel_write_fill(&m->dma.slave, 7, mach_dma_write,
                                                      m, silence);
        if (!bytes) return;
        written += bytes;
    }
    cs4231_capture_frame_done(codec);
    mach_codec_irq(m);
}

static void mach_audio_advance(machine *m, uint32_t clocks)
{
    cs4231_dev *codec = &m->cs4231;
    if (!(m->dev_disable & MACH_DEV_CS4231) && cs4231_timer_advance(codec, clocks, m->clock_hz))
        mach_codec_irq(m);
    const unsigned enabled = mach_audio_enabled(m);
    if (!enabled) {
        /* Clear the sample clock and queue while both DMA paths are off. */
        codec->clk_accum = 0;
        codec->queued = 0;
        return;
    }
    /* DMA can become readable again while the sample queue is full. */
    cs4231_tick(codec, clocks, m->clock_hz);
    if (!codec->queued) return;

    const unsigned frame_bytes = cs4231_frame_bytes(codec);
    while (codec->queued) {
        if (enabled & 2) mach_capture_frame(m);
        if (enabled & 1) {
            while (codec->pcm_count < frame_bytes) {
                const unsigned bytes = dma_channel_read_transfer(&m->dma.slave, 6, mach_dma_read,
                                                                 m, codec->pcm + codec->pcm_count);
                if (!bytes) return;
                codec->pcm_count += bytes;
            }
            cs4231_play_frame(codec);
            mach_codec_irq(m);
        } else {
            codec->queued--;
        }
        if (codec->irq) break;
    }
    if (!(enabled & 1)) codec->queued = 0;
}

int machine_step_sliced(machine *m, uint32_t clocks)
{
    if (m->stop) return 0;
    /* Run CPU0, then CPU1, then advance shared devices. */
    const int elapsed = mach_run_slice(m, &m->cpu, clocks, 0);
    if (elapsed <= 0) return elapsed;
    if (m->cpu1_started) mach_run_slice(m, &m->cpu1, (uint32_t)elapsed, 1);
    mach_pit_advance(m, (uint32_t)elapsed);
    mach_video_advance(m, (uint32_t)elapsed);
    kbc_tick(&m->kbc, (uint32_t)elapsed);
    mach_kbc_irq(m, 0);
    mach_fdc_advance(m, (uint32_t)elapsed);
    mach_rtc_advance(m, (uint32_t)elapsed);
    mach_audio_advance(m, (uint32_t)elapsed);
    scsi_run(&m->scsi);
    mach_ncr_irq(m);
    return elapsed;
}

int machine_step(machine *m)
{
    if (m->stop) return 0;
    mach_kbc_reset_cpu(m);

    const int waiting = mach_video_wait(m);
    if (!waiting) {
        mach_deliver_interrupt(m, &m->cpu, 0);
        if (m->cpu1_started) mach_deliver_interrupt(m, &m->cpu1, 1);
    }

    if (m->cpu1_started && waiting) {
        mach_cpu_clock(m, &m->cpu1, 1);
    } else if (m->cpu1_started) {
        m->cur_cpu = 1;
        const uint32_t c1_prev = m->cpu1.pc;
        mach_execute_instruction(m, &m->cpu1, 1);
        mach_cpu_clock(m, &m->cpu1, 1);
        m->cur_cpu = 0;
        if (m->cpu1.pc == c1_prev) {
            if (m->cpu1_spin_pc == c1_prev) {
                m->cpu1_spin_steps++;
            } else {
                m->cpu1_spin_pc = c1_prev;
                m->cpu1_spin_steps = 1;
            }
        } else {
            m->cpu1_spin_pc = 0;
            m->cpu1_spin_steps = 0;
        }
    }

    mach_kbc_reset_cpu(m);
    const int cycles = mach_video_wait(m) ? 1 : mach_execute_instruction(m, &m->cpu, 0);

    mach_cpu_clock(m, &m->cpu, 0);
    mach_kbc_reset_cpu(m);
    mach_video_advance(m, MACH_TB_PER_INSN);

    mach_pit_advance(m, MACH_TB_PER_INSN);

    mach_audio_advance(m, MACH_TB_PER_INSN);

    mach_ide_irq(m);

    kbc_tick(&m->kbc, MACH_TB_PER_INSN);
    if (m->kbc.q_count) mach_kbc_irq(m, 0);
    mach_fdc_advance(m, MACH_TB_PER_INSN);
    mach_rtc_advance(m, MACH_TB_PER_INSN);

    scsi_run(&m->scsi);
    mach_ncr_irq(m);

    return cycles;
}

static int mach_idle_branch(const machine *m, const ppc_state *cpu)
{
    if (!cpu->idle_branch || cpu->spin_count < 16 || cpu->pc != cpu->spin_pc ||
        cpu->bus.read != mach_read || cpu->bus.user != m || cpu->bus.translate ||
        cpu->exit_code) return 0;
    const uint32_t pa = cpu->idle_branch_pa;
    const uint8_t *bytes;
    if ((uint64_t)pa + 4 <= m->bus.ram_size) {
        bytes = m->bus.ram + pa;
    } else if (pa >= BEBUS_ROM_BASE &&
               (uint64_t)pa + 4 <= (uint64_t)BEBUS_ROM_BASE + BEBUS_ROM_SIZE) {
        bytes = m->bus.rom + (pa - BEBUS_ROM_BASE);
    } else {
        return 0;
    }
    /* CPU1, DMA or a host hook may have overwritten the branch since fetch. */
    return bytes[0] == 0x48 && bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 0;
}

static uint64_t mach_idle_dec_deadline(const ppc_state *cpu, uint32_t divisor)
{
    if (!(cpu->msr & PPC_MSR_EE)) return UINT64_MAX;
    if (cpu->dec_pending) return 1;
    return ((uint64_t)cpu->dec + 1) * divisor - cpu->tb_clock_remainder;
}

static void mach_idle_cpu_advance(machine *m, ppc_state *cpu, unsigned index,
                                  uint32_t divisor, uint32_t clocks)
{
    const uint32_t elapsed = clocks + cpu->tb_clock_remainder;
    const uint32_t ticks = elapsed / divisor;
    cpu->tb_clock_remainder = elapsed % divisor;
    cpu->tb_ticks += ticks;
    if (ppc_dec_tick(cpu, ticks)) m->dec_irqs[index]++;
    cpu->insn_count += clocks;
    cpu->idle_insns += clocks;
    if (clocks > UINT32_MAX - cpu->spin_count) cpu->spin_count = UINT32_MAX;
    else cpu->spin_count += clocks;
}

/* Only collapse verified, side-effect-free branches. Stop before an event
 * that can wake a CPU, and run that clock through the normal scheduler. */
static uint32_t mach_idle_batch(machine *m, uint64_t budget)
{
    if (m->tracing || m->hook_enabled || m->dump_instruction || m->cpu.bus.instruction_trace ||
        (m->cpu1_started && m->cpu1.bus.instruction_trace)) return 0;
    if (budget < 16 || m->scsi.ctrl.running || m->kbc.q_count || m->kbc.input_clocks ||
        m->scsi_irq_level != (m->scsi.ctrl.irq_pending != 0) ||
        m->fdc_irq_level != (m->fdc.irq_pending && (m->fdc.dor & 8)) ||
        !mach_idle_branch(m, &m->cpu) || irq_ready_cpu(&m->irq, 0)) return 0;
    if (m->cpu1_started && (!mach_idle_branch(m, &m->cpu1) || irq_ready_cpu(&m->irq, 1)))
        return 0;
    for (unsigned i = 0; i < 2; i++)
        if (m->ide_irq_level[i] != (m->ide[i].irq_pending != 0)) return 0;

    const uint32_t divisor = m->clock_hz == BEBUS_CLOCK_HZ_603E ? 16 : 8;
    uint64_t deadline = mach_idle_dec_deadline(&m->cpu, divisor);
    if (m->cpu1_started) {
        const uint64_t second = mach_idle_dec_deadline(&m->cpu1, divisor);
        if (second < deadline) deadline = second;
    }
    if (m->fdc.irq_delay && m->fdc.irq_delay < deadline) deadline = m->fdc.irq_delay;
    const pit_channel *ch = &m->pit.ch[0];
    if (ch->running && ch->reload_ticks && ch->counter && !ch->terminal) {
        const uint64_t remaining = (uint64_t)ch->counter * m->clock_hz - m->pit_phase;
        const uint64_t pit_event = (remaining + MACH_PIT_HZ - 1) / MACH_PIT_HZ;
        if (pit_event < deadline) deadline = pit_event;
    }
    cs4231_dev *codec = &m->cs4231;
    if (!(m->dev_disable & MACH_DEV_CS4231)) {
        const uint32_t timer_event = cs4231_timer_deadline(codec, m->clock_hz);
        if (timer_event < deadline) deadline = timer_event;
    }
    const unsigned audio = mach_audio_enabled(m);
    const uint32_t rate = audio ? atomic_load_explicit(&codec->rate, memory_order_relaxed) : 0;
    if (rate) {
        if (codec->clk_accum >= m->clock_hz) return 0;
        const uint64_t audio_event = (m->clock_hz - codec->clk_accum + rate - 1) / rate;
        if (audio_event < deadline) deadline = audio_event;
    }
    if (!(m->dev_disable & MACH_DEV_RTC) && (m->rtc.reg[RTC_REG_STAT_B] & 0x50) &&
        !rtc_irq(&m->rtc)) {
        const uint32_t rtc_deadline = RTC_TICK_CLOCKS - m->rtc.clock_remainder;
        if (rtc_deadline < deadline) deadline = rtc_deadline;
    }
    if (deadline <= budget) budget = deadline - 1;
    if (budget < 16) return 0;
    /* Also bounds the bookkeeping additions and the cast to device clocks. */
    const uint32_t clocks = budget > (1u << 20) ? 1u << 20 : (uint32_t)budget;

    mach_idle_cpu_advance(m, &m->cpu, 0, divisor, clocks);
    if (m->cpu1_started) {
        mach_idle_cpu_advance(m, &m->cpu1, 1, divisor, clocks);
        m->cpu1_spin_steps += clocks;
    }
    mach_video_advance(m, clocks);
    mach_pit_advance(m, clocks);
    fdc_tick(&m->fdc, clocks);
    if (m->gameport_enabled) gameport_tick(&m->gameport, clocks);
    mach_rtc_advance(m, clocks);
    if (!(m->dev_disable & MACH_DEV_CS4231)) cs4231_timer_advance(codec, clocks, m->clock_hz);
    if (rate) codec->clk_accum += clocks * (uint64_t)rate;
    else if (!audio) {
        codec->clk_accum = 0;
        codec->queued = 0;
    }
    m->idle_batch_clocks += clocks;
    return clocks;
}

uint64_t machine_run(machine *m, uint64_t max_insns)
{
    uint64_t n = 0;
    const uint64_t start = m->run_clocks;
    const uint64_t frame_period = m->clock_hz / 60u;
    uint64_t frame_due = 0;

    /* The audio cadence is independent of UI service. Use rational deadlines
     * so a clock not divisible by audio_tick_hz does not drift. */
    const unsigned audio_hz = m->audio_tick ? m->audio_tick_hz : 0;
    const uint64_t audio_start = m->audio_session_clocks;
    uint64_t audio_tick = audio_hz ? audio_start * audio_hz / m->clock_hz + 1 : 0;
    uint64_t audio_due = audio_hz ?
                         (audio_tick * m->clock_hz + audio_hz - 1) / audio_hz - audio_start :
                         UINT64_MAX;
    uint64_t f1_tick = m->hold_f1_clocks ? start * 100u / m->clock_hz + 1 : 0;
    uint64_t f1_due = f1_tick ? (f1_tick * m->clock_hz + 99u) / 100u - start : UINT64_MAX;
    uint64_t service_due = 0;
    const uint32_t slice = m->slice_clocks;

    while (n < max_insns && !m->stop) {
        int partial_slice = 0;
        if (slice) {
            uint32_t clocks = max_insns - n < slice ? (uint32_t)(max_insns - n) : slice;
            if (mach_video_wait(m) && clocks > 1000 - m->video_tick_clocks)
                clocks = 1000 - m->video_tick_clocks;
            const int elapsed = machine_step_sliced(m, clocks);
            if (elapsed <= 0) break;
            n += (uint32_t)elapsed;
            partial_slice = (uint32_t)elapsed < clocks;
        } else {
            uint32_t batched = 0;
            if (m->cpu.idle_branch && n < service_due) {
                const uint64_t limit = max_insns < service_due ? max_insns : service_due;
                batched = mach_idle_batch(m, limit - n);
            }
            if (batched) n += batched;
            else {
                if (machine_step(m) < 0) break;
                n++;
            }
        }
        if (m->cpu.exit_code) break;
        if (n >= service_due) {
            m->run_clocks = start + n;
            if (n >= frame_due) {
                frame_due = n + frame_period;
                if (m->poll_input) m->poll_input(m);
                if (m->present_frame) m->present_frame(m);
                if (m->net_pump) m->net_pump(m);
                /* Hooks may change RAM or CPU state. Fetch again before batching. */
                if (m->poll_input || m->present_frame || m->net_pump) {
                    m->cpu.idle_branch = 0;
                    m->cpu1.idle_branch = 0;
                }
            }
            while (n >= audio_due) {
                m->audio_tick(m, audio_start + audio_due);
                audio_tick++;
                audio_due = (audio_tick * m->clock_hz + audio_hz - 1) / audio_hz - audio_start;
            }
            while (n >= f1_due) {
                const int release = start + f1_due >= m->hold_f1_clocks;
                kbc_boot_f1(&m->kbc, release);
                if (release) {
                    m->hold_f1_clocks = 0;
                    f1_due = UINT64_MAX;
                } else {
                    ++f1_tick;
                    f1_due = (f1_tick * m->clock_hz + 99u) / 100u - start;
                }
            }
            service_due = frame_due < audio_due ? frame_due : audio_due;
            if (f1_due < service_due) service_due = f1_due;
        }
        if (partial_slice) break;
    }
    m->run_clocks = start + n;
    if (audio_hz) m->audio_session_clocks = audio_start + n;
    return n;
}

void machine_dump_state(machine *m)
{
    if (!m) return;

    printf("mpc105 80-a3:");
    /* Read the host bridge's extended config bytes directly. The MMIO
     * aperture would select another slot at these offsets. */
    {
        const pci_func *host = (m->pci.count > 0) ? &m->pci.fn[0] : NULL;
        for (uint32_t a = 0x80; a <= 0xa3; a++) {
            const uint8_t b = (host && host->present && a < PCI_CFG_SIZE)
                              ? host->cfg[a] : 0u;
            printf("%s%02x", (a & 0xf) == 0 ? "\n  " : " ", (unsigned)b);
        }
    }
    printf("\n");

    ppc_state *cpus[2] = { &m->cpu, &m->cpu1 };
    for (int c = 0; c < 2; c++) {
        ppc_state *s = cpus[c];
        printf("cpu%d: pc=%08x msr=%08x lr=%08x ctr=%08x cr=%08x xer=%08x %s\n",
               c, s->pc, s->msr, s->lr, s->ctr, s->cr, s->xer,
               c == 0 ? "" : "");
        for (int r = 0; r < 32; r += 4) {
            printf("  r%-2d %08x %08x %08x %08x\n", r,
                   s->gpr[r], s->gpr[r + 1], s->gpr[r + 2], s->gpr[r + 3]);
        }
        printf("  srr0=%08x srr1=%08x dar=%08x dsisr=%08x sdr1=%08x hid0=%08x\n",
               s->srr0, s->srr1, s->dar, s->dsisr,
               s->spr[PPC_SPR_SDR1], s->spr[1008]);
    }

    /* Print the global IRQ line bitmap, not the count of delivered exceptions. */
    printf("interrupts=%08x imask0=%08x imask1=%08x\n",
           m->irq.lines, m->irq.imask[0], m->irq.imask[1]);

    for (int i = 0; i < 2; i++) {
        const pic8259 *p = &m->pic.pic[i];
        printf("pic%d: irr=%02x isr=%02x imr=%02x lines=%02x icw1=%02x "
               "icw2=%02x icw3=%02x icw4=%02x elcr=%02x out=%d init=%d\n",
               i, p->irr, p->isr, p->imr, p->lines, p->icw1, p->icw2,
               p->icw3, p->icw4, p->elcr, p->out, p->init);
    }

    /* Omit PIT state to match the original -v output. */

    /* Only the selected IDE drive contributes a register dump. */
    {
        const ide_dev *d = &m->ide[m->ide_selected];
        printf("ide: status=%02x error=%02x cmd=%02x irq=%d devctl=%02x "
               "cur=%d remaining=%u buf %d/%d\n",
               d->status, d->error, d->cmd, d->irq_pending ? 1 : 0,
               d->devctl, d->count, (unsigned)d->remaining,
               (int)d->buf_pos, (int)d->buf_len);
    }

    printf("kbc: cmd_byte=%02x aux_enabled=%d\n",
           m->kbc.cmd_byte, m->kbc.aux_enabled ? 1 : 0);

    printf("cs4231: index=%02x rate=%u play_count=%u frames=%u "
           "underruns=%u irq=%d\n  i:",
           m->cs4231.index, (unsigned)m->cs4231.rate,
           (unsigned)m->cs4231.play_count, (unsigned)m->cs4231.frames,
           (unsigned)m->cs4231.underruns, m->cs4231.irq);
    for (unsigned i = 0; i < CS4231_REG_COUNT; i++)
        printf(" %02x", m->cs4231.regs[i]);
    printf("\n");

    printf("dma: mask0=%x mask1=%x status0=%02x status1=%02x\n",
           m->dma.master.mask, m->dma.slave.mask,
           m->dma.master.status, m->dma.slave.status);

    if (m->bbvideo.present) {
        const bbvideo_dev *b = &m->bbvideo;
        bbvideo_mode mode;
        if (bbvideo_mode_of(b, &mode) == 0)
            printf("bbvideo: %ux%u %u bpp", mode.width, mode.height, mode.depth);
        else printf("bbvideo: inactive");
        printf(", fills=%u blits=%u lines=%u inverts=%u cursor_shapes=%u unhandled=%u\n",
               b->stat_fill, b->stat_blit, b->stat_line, b->stat_invert,
               b->stat_cursor_shape, b->unhandled);
    }
    printf("vga: misc=%02x bar0=%08x cmd=%04x\n",
           m->vga.misc, m->vga.bar0, m->vga.pci_cmd);
    printf("  sr:");
    for (unsigned i = 0; i < VGA_SR_COUNT; i++) printf(" %02x", m->vga.sr[i]);
    printf("\n  cr:");
    for (int i = 0; i < 40; i++) printf(" %02x", m->vga.cr[i]);
    printf("\n  gr:");
    for (unsigned i = 0; i < VGA_GR_COUNT; i++) printf(" %02x", m->vga.gr[i]);
    printf("\n  ar:");
    for (unsigned i = 0; i < VGA_AR_COUNT; i++) printf(" %02x", m->vga.ar[i]);
    printf("\n  hdr=%02x pal0=%02x%02x%02x pal1=%02x%02x%02x pal255=%02x%02x%02x\n",
           0u, m->vga.palette[0][0], m->vga.palette[0][1], m->vga.palette[0][2],
           m->vga.palette[1][0], m->vga.palette[1][1], m->vga.palette[1][2],
           m->vga.palette[255][0], m->vga.palette[255][1],
           m->vga.palette[255][2]);

    if (m->vga.vram) {
        uint32_t nz = 0;
        for (uint32_t i = 0; i < m->vga.vram_size; i++)
            if (m->vga.vram[i]) nz++;
        printf("  vram non-zero bytes: %u\n", nz);
    }
}

void machine_free(machine *m)
{
    scsi_free(&m->scsi);
    bebox_disk_close(&m->floppy_media);
    for (int i = 0; i < 2; ++i) bebox_disk_close(&m->ide_media[i]);
    /* The machine owns the attached SCSI media handles. */
    for (int i = 0; i < SCSI_MAX_ID; i++) {
        if (m->scsi_media[i].path[0])
            bebox_disk_close(&m->scsi_media[i]);
    }
    vga_free(&m->vga);
    bbvideo_free(&m->bbvideo);
    free(m->voodoo.queue);
    free(m->voodoo.texture_ram[1]);
    free(m->voodoo.texture_ram[0]);
    free(m->voodoo.framebuffer);
    mach_devwin_free(m);
    bebus_free(&m->bus);
}

static int pef_mem_write_bus(void *user, uint32_t addr, const void *buf,
                             uint32_t len)
{
    bebus *b = user;
    const uint8_t *p = buf;

    for (uint32_t i = 0; i < len; i++) {
        /* The bus silently discards unmapped writes. Preserve that behavior for
         * the loader rather than reporting a memory allocation failure. */
        const int rc = bebus_write(b, addr + i, 1, p[i]);
        if (rc == BEBUS_ROM_WRITE) return 0;
    }
    return 1;
}

/* The PEF loader expects a host-order word from a 4-byte read.
 * Assemble the guest bytes in big-endian order before returning it. */
static int pef_mem_read_bus(void *user, uint32_t addr, void *buf, uint32_t len)
{
    bebus *b = user;
    uint8_t *p = buf;

    for (uint32_t i = 0; i < len; i++) {
        uint32_t v = 0;
        if (bebus_read(b, addr + i, 1, &v) != BEBUS_OK) return -1;
        p[i] = (uint8_t)v;
    }
    return 0;
}

static uint64_t pef_place_after(uint64_t end, uint32_t minimum)
{
    const uint64_t aligned = (end + 0xfffu) & ~UINT64_C(0xfff);
    return aligned < minimum ? minimum : aligned;
}

int machine_load_kernel(machine *m,
                        const void *pef_data, size_t pef_len,
                        const uint8_t *data_image, uint32_t data_image_len)
{
    pef_file p;
    pef_status pst = bebox_pef_parse(&p, pef_data, pef_len);
    if (pst != PEF_OK) {
        printf("hle: kernel_joe: %s\n", bebox_pef_status_text(pst));
        return -1;
    }

    pef_load_result r;
    pef_load_status lst = bebox_pef_load(&p, data_image, data_image_len,
                                         pef_mem_write_bus, pef_mem_read_bus,
                                         &m->bus, &r);
    if (lst != PEF_LOAD_OK) {
        printf("hle: kernel_joe: %s\n", r.err[0] ? r.err
                                              : bebox_pef_load_text(lst));
        return -1;
    }
    const uint64_t bfs_code = pef_place_after((uint64_t)r.resident + 0x90u + p.loader_size,
                                             MACH_PEF_BFS_CODE_ADDR);
    if (bfs_code + 0x1000u > PEF_LOAD_WINDOW_END) return -1;
    m->hle_layout.kernel_data = r.data_addr ? r.data_addr : PEF_LOAD_DATA_ADDR;
    m->hle_layout.kernel_resident = r.resident;
    if (r.entry_ptr) m->hle_layout.kernel_entry_ptr = r.entry_ptr;
    m->hle_layout.code_size = r.code_size;
    m->hle_layout.data_size = r.data_total;
    m->hle_layout.bfs_code = (uint32_t)bfs_code;
    if (m->hle_layout.heap < bfs_code + 0x1000u)
        m->hle_layout.heap = (uint32_t)bfs_code + 0x1000u;

    /* Install the exception vectors and the HLE branch stub before entering
     * the guest kernel. */
    for (uint32_t a = 0x100; a < 0x2000; a += 0x100) {
        const uint32_t v = a | 0x4100000u;
        pef_mem_write_bus(&m->bus, a, &(const uint8_t[4]){
            (uint8_t)(v >> 24), (uint8_t)(v >> 16),
            (uint8_t)(v >> 8),  (uint8_t)v }, 4);
    }

    /* The loader entry descriptor holds the kernel PC followed by its TOC. */
    const uint32_t entry = r.entry_valid ? r.entry : r.code_addr;
    const uint32_t trampoline = 0x400000u;
    const int use_trampoline = entry < trampoline;
    if (use_trampoline) {
        const uint32_t jmp = 0x48000002u | (entry & 0x3fffffcu);
        pef_mem_write_bus(&m->bus, 0x400004,
                          &(const uint8_t[4]){ (uint8_t)(jmp >> 24),
                                               (uint8_t)(jmp >> 16),
                                               (uint8_t)(jmp >> 8),
                                               (uint8_t)jmp }, 4);
        const uint32_t spin = 0x42000000u;
        pef_mem_write_bus(&m->bus, 0x400000,
                          &(const uint8_t[4]){ (uint8_t)(spin >> 24),
                                               (uint8_t)(spin >> 16),
                                               (uint8_t)(spin >> 8),
                                               (uint8_t)spin }, 4);
        const uint32_t pad = 0x04000002u;
        pef_mem_write_bus(&m->bus, 0x400008,
                          &(const uint8_t[4]){ (uint8_t)(pad >> 24),
                                               (uint8_t)(pad >> 16),
                                               (uint8_t)(pad >> 8),
                                               (uint8_t)pad }, 4);
    }

    /* Save the entry and TOC for the startup log after BFS loading. */
    m->hle_entry = entry;
    m->hle_toc   = r.toc;

    /* The HLE loader reserves independent stacks below min(RAM, 96 MiB).
     * CPU0 enters the kernel immediately. CPU1 runs the loader's bdnz stub
     * before branching to the same entry with the secondary-CPU argument. */
    const uint32_t stack_top = m->bus.ram_size < 0x06000000u
                             ? m->bus.ram_size : 0x06000000u;
    m->cpu.pc = entry;
    m->cpu.gpr[1] = stack_top - 0x270u;
    m->cpu.gpr[2] = r.toc;
    m->cpu.gpr[4] = UINT32_MAX;
    m->cpu.msr = 0xa000u;
    m->cpu.lr = 0x400008u;
    irq_set_imask(&m->irq, 0, 0);
    irq_set_imask(&m->irq, 1, 0);

    if (m->cpu_count >= 2) {
        m->cpu1 = m->cpu;
        m->cpu1.pc = use_trampoline ? trampoline : entry;
        m->cpu1.ctr = use_trampoline ? 460000u : 0;
        m->cpu1.gpr[1] = stack_top - 0x2060u;
        m->cpu1.gpr[4] = 0x80000000u;
        m->cpu1.msr = 0x2000u;
        m->cpu1.cpu_id = 1;
        m->cpu1.spr[PPC_SPR_EAR] = 1;
        m->cpu1_started = 1;
    }
    return 0;
}

/* HLE keeps the PEF header and section table, the previous module
 * pointer, then loader bytes at +0x90. Runtime code and data come directly
 * from the host PEF, which is never copied into the resident area. */
static int write_resident_pef(machine *m, const pef_file *pef, uint32_t base,
                              uint32_t limit, uint32_t code, uint32_t data,
                              uint32_t previous)
{
    enum { LOADER_OFFSET = 0x90 };
    const size_t table_end = PEF_HEADER_SIZE + pef->section_count * PEF_SECTION_SIZE;
    if (table_end + 4 > LOADER_OFFSET || base > limit || limit > m->bus.ram_size ||
        LOADER_OFFSET > limit - base ||
        pef->loader_size > limit - base - LOADER_OFFSET) return -1;

    uint8_t header[LOADER_OFFSET] = {0};
    memcpy(header, pef->data, table_end);
    for (unsigned i = 0; i < pef->section_count; i++) {
        uint32_t address;
        switch (pef->section[i].section_kind) {
        case PEF_KIND_CODE:     address = code; break;
        case PEF_KIND_UNPACKED:
        case PEF_KIND_PACKED:   address = data; break;
        case PEF_KIND_LOADER:   address = base + LOADER_OFFSET; break;
        default:               continue;
        }
        uint8_t *field = header + PEF_HEADER_SIZE + i * PEF_SECTION_SIZE + 4;
        field[0] = (uint8_t)(address >> 24);
        field[1] = (uint8_t)(address >> 16);
        field[2] = (uint8_t)(address >> 8);
        field[3] = (uint8_t)address;
    }
    header[table_end]     = (uint8_t)(previous >> 24);
    header[table_end + 1] = (uint8_t)(previous >> 16);
    header[table_end + 2] = (uint8_t)(previous >> 8);
    header[table_end + 3] = (uint8_t)previous;
    memcpy(m->bus.ram + base, header, sizeof header);
    if (pef->loader_size)
        memcpy(m->bus.ram + base + LOADER_OFFSET,
               pef->data + pef->loader_offset, pef->loader_size);
    return 0;
}

int machine_inject_bfs_data(machine *m, const char *path)
{
    if (!m || !path) return -1;

    const uint32_t dst = m->hle_layout.bfs_data;
    const size_t   want = 26144u;

    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "bebox: cannot open %s\n", path);
        return -1;
    }

    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    const long sz = ftell(f);
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }

    if (sz != (long)want) {
        fprintf(stderr,
                "bebox: %s is %ld bytes, the BFS data segment is %u\n",
                path, sz, (unsigned)want);
        fclose(f);
        return -1;
    }

    uint8_t *buf = malloc(want);
    if (!buf) { fclose(f); return -1; }

    if (fread(buf, 1, want, f) != want) {
        fclose(f);
        free(buf);
        return -1;
    }
    fclose(f);

    if (dst + want > m->bus.ram_size || dst + want > m->hle_layout.bfs_resident) {
        fprintf(stderr, "bebox: the BFS data segment does not fit in memory\n");
        free(buf);
        return -1;
    }

    for (size_t i = 0; i < want; i++)
        bebus_write(&m->bus, dst + (uint32_t)i, 1, buf[i]);

    free(buf);

    printf("bebox: bfs data segment %s (%u bytes) at %08x\n",
           path, (unsigned)want, dst);
    return 0;
}

static int place_bfs_module(machine *m, const pef_file *pef)
{
    const int ci = bebox_pef_find_section(pef, PEF_KIND_CODE);
    const int di = bebox_pef_find_section(pef, PEF_KIND_PACKED);
    const uint32_t code_size = ci < 0 ? 0 : pef->section[ci].total_size;
    const uint32_t data_size = di < 0 ? 0 : pef->section[di].total_size;
    const uint64_t data = pef_place_after((uint64_t)m->hle_layout.bfs_code + code_size,
                                         MACH_PEF_BFS_DATA_ADDR);
    const uint64_t resident = pef_place_after(data + data_size, MACH_PEF_RESIDENT_BFS);
    const uint64_t heap = pef_place_after(resident + 0x90u + pef->loader_size,
                                         MACH_PEF_RESIDENT_BFS + 0x1000u);
    if (heap > PEF_LOAD_WINDOW_END || heap > m->bus.ram_size ||
        pef->size > m->bus.ram_size - resident) return -1;
    m->hle_layout.bfs_data = (uint32_t)data;
    m->hle_layout.bfs_resident = (uint32_t)resident;
    m->hle_layout.heap = (uint32_t)heap;
    return 0;
}

static int load_bfs_module(machine *m, const pef_file *pef, int copy_data)
{
    const uint32_t base = m->hle_layout.bfs_resident;
    const uint32_t code_base = m->hle_layout.bfs_code;
    const uint32_t data_base = m->hle_layout.bfs_data;
    const int code_index = bebox_pef_find_section(pef, PEF_KIND_CODE);
    const int data_index = bebox_pef_find_section(pef, PEF_KIND_PACKED);
    const pef_section *code = code_index >= 0 ? &pef->section[code_index] : NULL;
    const pef_section *data = data_index >= 0 ? &pef->section[data_index] : NULL;
    if ((code && (code->packed_size != code->unpacked_size ||
                  code->packed_size > data_base - code_base)) ||
        (copy_data && data && data->packed_size == data->unpacked_size &&
         data->packed_size > base - data_base)) return -1;

    if (write_resident_pef(m, pef, base, m->hle_layout.heap, code_base, data_base,
                           m->hle_layout.kernel_resident) != 0) return -1;
    if (code)
        memcpy(m->bus.ram + code_base, pef->data + code->container_offset, code->packed_size);
    if (copy_data && data && data->packed_size == data->unpacked_size)
        memcpy(m->bus.ram + data_base, pef->data + data->container_offset, data->packed_size);

    printf("hle: bfs module at %08x (%zu bytes)\n", base, pef->size);
    return 0;
}

int machine_load_bfs_module(machine *m, const void *pef_data, size_t pef_len)
{
    pef_file pef;
    if (!m || !m->bus.ram || m->bus.ram_size <= MACH_PEF_RESIDENT_BFS ||
        pef_len > m->bus.ram_size - MACH_PEF_RESIDENT_BFS ||
        bebox_pef_parse(&pef, pef_data, pef_len) != PEF_OK ||
        place_bfs_module(m, &pef) != 0) return -1;
    return load_bfs_module(m, &pef, 1);
}

static int machine_prepare_bfs_data(machine *m, const pef_file *module,
                                    const void *kernel, size_t kernel_len)
{
    pef_file provider;
    if (bebox_pef_parse(&provider, kernel, kernel_len) != PEF_OK) return -1;
    const pef_load_status status = bebox_pef_load_bfs_data(
        module, &provider, m->hle_layout.kernel_data, m->hle_layout.bfs_code, m->hle_layout.bfs_data,
        m->hle_layout.bfs_resident, pef_mem_write_bus, &m->bus);
    if (status == PEF_LOAD_OK) return 0;
    fprintf(stderr, "hle: bfs: %s\n", bebox_pef_load_text(status));
    return -1;
}

int machine_load_bfs_hle(machine *m, const void *bfs, size_t bfs_len,
                         const void *kernel, size_t kernel_len, const char *data_image)
{
    pef_file module;
    if (!m || !m->bus.ram || m->bus.ram_size <= MACH_PEF_RESIDENT_BFS ||
        bfs_len > m->bus.ram_size - MACH_PEF_RESIDENT_BFS ||
        bebox_pef_parse(&module, bfs, bfs_len) != PEF_OK ||
        place_bfs_module(m, &module) != 0) return -1;
    if (data_image && *data_image) {
        if (machine_inject_bfs_data(m, data_image) != 0) return -1;
    } else if (machine_prepare_bfs_data(m, &module, kernel, kernel_len) != 0) {
        return -1;
    }
    return load_bfs_module(m, &module, 0);
}

int machine_load_kernel_resident(machine *m, const void *pef_data, size_t pef_len)
{
    if (!m || !m->bus.ram) return -1;
    pef_file pef;
    if (bebox_pef_parse(&pef, pef_data, pef_len) != PEF_OK) return -1;
    return write_resident_pef(m, &pef, m->hle_layout.kernel_resident,
                              m->hle_layout.bfs_code, MACH_PEF_CODE_ADDR,
                              m->hle_layout.kernel_data, 0);
}

/* Boot parameter nodes are 16-byte aligned. Each node holds the next
 * pointer, name pointer, size, and data pointer. The name follows the
 * node, and the data and next node start at successive aligned addresses.
 * The guest finds the first node through the boot header at 0x301c. */

#define KV_ALIGN16(x) (((x) + 15u) & ~15u)

static uint32_t kv_dword_value(const char *name, uint32_t mem, uint32_t lbs,
                               uint32_t fs, uint32_t ld)
{
    if (strcmp(name, "memsize") == 0) return mem;
    if (strcmp(name, "boot_kernel_logical_block_size") == 0) return lbs;
    if (strcmp(name, "fs_ld_info") == 0) return fs;
    if (strcmp(name, "kernel_ld_info") == 0) return ld;
    return 0;
}

static uint32_t kv_put(machine *m, uint32_t addr, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    for (size_t i = 0; i < len; i++)
        bebus_write(&m->bus, addr + (uint32_t)i, 1, p[i]);
    return addr + (uint32_t)len;
}

static void kv_put32(machine *m, uint32_t addr, uint32_t v)
{
    const uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16),
                           (uint8_t)(v >> 8), (uint8_t)v };
    kv_put(m, addr, b, 4);
}

/* Write scalar fields in guest byte order with kv_put32. */
enum kv_kind {
    KV_BLOB = 0,
    KV_DWORD,
    KV_BOOTCFG,    /* Pointer to the boot_kernel_dev_2 data. */
    KV_KSIZE,      /* 64-bit value, high word first. */
    KV_BUSSES
};

struct kv_spec {
    const char  *name;
    const void  *data;
    uint32_t     size;
    enum kv_kind kind;
    /* Occupied width, or size when zero. boot_kernel_dev_2 reserves 0x40
     * bytes for two copies of the name but reports only 23 bytes. */
    uint32_t     dw;
};

/* Original HLE probes all devices in each pass before enabling the BARs. */
static int pci_slot_for(const pci_bus *bus, const char *name)
{
    for (int i = 0; i < bus->count; i++)
        if (bus->fn[i].present && strcmp(bus->fn[i].name, name) == 0) return i;
    return -1;
}

static void boot_pci_write(pci_bus *bus, int slot, unsigned reg,
                           uint32_t value, unsigned size)
{
    if (slot >= 0) pci_write_slot(bus, (unsigned)slot, reg, value, size);
}

static void boot_pci_bar(pci_bus *bus, int slot, unsigned reg, uint32_t value)
{
    boot_pci_write(bus, slot, reg, UINT32_MAX, 4);
    boot_pci_write(bus, slot, reg, value, 4);
}

int machine_enable_voodoo(machine *m, unsigned tmu_count)
{
    if (!m || (tmu_count != 1 && tmu_count != 2)) return -1;
    if (!m->voodoo_tmu_count) {
        uint16_t *framebuffer = calloc(VOODOO_FB_PIXELS, sizeof(*framebuffer));
        uint8_t *texture0 = calloc(VOODOO_TEXTURE_BYTES, 1);
        uint8_t *texture1 = calloc(VOODOO_TEXTURE_BYTES, 1);
        const int slot = framebuffer && texture0 && texture1
                       ? pci_add_voodoo(&m->pci, &m->voodoo) : -1;
        if (slot < 0) {
            free(texture1);
            free(texture0);
            free(framebuffer);
            return -1;
        }
        m->voodoo_slot = (unsigned)slot;
        m->voodoo.framebuffer = framebuffer;
        m->voodoo.texture_ram[0] = texture0;
        m->voodoo.texture_ram[1] = texture1;
        voodoo_reset(&m->voodoo);
    }
    m->voodoo_tmu_count = tmu_count;
    return 0;
}

int machine_pci_boot_init(machine *m)
{
    if (!m) return -1;
    pci_bus *bus = &m->pci;
    const int host = pci_slot_for(bus, "mpc105");
    const int isa = pci_slot_for(bus, "sio");
    const int scsi = pci_slot_for(bus, "ncr53c810");
    const int cirrus = pci_slot_for(bus, "cirrus");
    const int voodoo = pci_slot_for(bus, "voodoo");
    const int bbvideo = pci_slot_for(bus, "bbvideo");
    const unsigned accelerators = (bbvideo >= 0) + (voodoo >= 0);
    const uint32_t scsi_mem = 0x11000000u + accelerators * 0x01000000u;
    if (bbvideo >= 0) {
        bus->fn[bbvideo].devnum = 0x68;
        bus->fn[cirrus].devnum = 0x80;
    }
    const struct { int slot; uint32_t bar; int prefetchable; } graphics[] = {
        { bbvideo, 0x10000000u, 1 },
        { bbvideo < 0 ? cirrus : -1, 0x10000000u, 0 },
        { voodoo, 0x11000000u, 1 },
        { bbvideo >= 0 ? cirrus : -1, scsi_mem - 0x01000000u, 0 },
    };
    static const struct { unsigned reg; uint32_t val; unsigned size; } host_props[] = {
        { 0x80, 0x00000000u, 1 }, { 0x88, 0x00000000u, 1 },
        { 0x90, 0x0000001fu, 1 }, { 0x98, 0x00000000u, 1 },
        { 0xa8, 0xff842c13u, 4 }, { 0xac, 0x00048608u, 4 },
        { 0xf0, 0x118effffu, 4 }, { 0xf4, 0x07240727u, 4 },
        { 0xf8, 0x00012292u, 4 }, { 0xfc, 0x00000000u, 4 },
        { 0xa0, 0x00000001u, 1 },
    };
    for (size_t i = 0; i < sizeof host_props / sizeof host_props[0]; i++)
        boot_pci_write(bus, host, host_props[i].reg, host_props[i].val, host_props[i].size);
    boot_pci_write(bus, isa, 0x48, 0xff, 1);
    boot_pci_write(bus, isa, 0x49, 0xff, 1);
    boot_pci_write(bus, isa, 0x4d, 0, 1);

    for (unsigned pass = 0; pass < 3; pass++) {
        for (unsigned reg = 0x10; reg <= 0x24; reg += 4)
            boot_pci_bar(bus, host, reg, 0);
        for (unsigned reg = 0x10; reg <= 0x24; reg += 4)
            boot_pci_bar(bus, isa, reg, 0);

        for (unsigned reg = pass == 2 ? 0x14 : 0x10; reg <= 0x24; reg += 4) {
            boot_pci_bar(bus, scsi, reg, reg == 0x10 ? 1 : 0);
            if (pass == 1 && reg == 0x10) boot_pci_write(bus, scsi, reg, 0xf001, 4);
            if (pass == 2 && reg == 0x14) boot_pci_write(bus, scsi, reg, scsi_mem, 4);
        }

        for (unsigned i = 0; i < sizeof graphics / sizeof graphics[0]; i++) {
            const int slot = graphics[i].slot;
            if (slot < 0) continue;
            const uint32_t attr = graphics[i].prefetchable ? 8u : 0;
            if (pass == 0) {
                boot_pci_bar(bus, slot, 0x10, attr);
                boot_pci_write(bus, slot, 0x10, graphics[i].bar, 4);
            } else {
                boot_pci_bar(bus, slot, 0x10, graphics[i].bar | attr);
            }
            for (unsigned reg = 0x14; reg <= 0x24; reg += 4)
                boot_pci_bar(bus, slot, reg, 0);
        }
    }
    boot_pci_bar(bus, scsi, 0x10, 0xf001);
    boot_pci_bar(bus, scsi, 0x14, scsi_mem);
    boot_pci_write(bus, scsi, 0x04, 0x147, 2);
    for (unsigned i = 0; i < sizeof graphics / sizeof graphics[0]; i++) {
        const uint32_t bar = graphics[i].bar | (graphics[i].prefetchable ? 8u : 0);
        boot_pci_bar(bus, graphics[i].slot, 0x10, bar);
        /* BeBox firmware enables Cirrus VGA I/O as well as its memory aperture. */
        const unsigned command = graphics[i].slot == cirrus ? 3 : 2;
        boot_pci_write(bus, graphics[i].slot, 0x04, command, 2);
    }
    machine_pci_sync_devices(m);
    return 0;
}

/* The BeOS HLE table contains 0x78-byte records. Resource fields come from
 * the BARs programmed above. Routing words are from the 55278 RAM snapshot. */
#define BOOT_PCI_RECORD_SIZE 0x78u
#define BOOT_PCI_MAX_RECORDS 6u

static void boot_pci_u32(uint8_t *row, size_t offset, uint32_t value)
{
    for (unsigned i = 0; i < 4; i++) row[offset + i] = (uint8_t)(value >> (24 - 8 * i));
}

static uint32_t boot_pci_read_bar(const pci_func *fn, unsigned reg)
{
    const uint8_t *c = fn->cfg + reg;
    if (fn->is_voodoo || fn->is_bbvideo)
        return (uint32_t)c[3] << 24 | (uint32_t)c[2] << 16 | (uint32_t)c[1] << 8 | c[0];
    uint32_t value = (uint32_t)c[0] << 24 | (uint32_t)c[1] << 16 |
                     (uint32_t)c[2] << 8 | c[3];
    return value == UINT32_MAX ? 0 : value;
}

static unsigned build_boot_pci_table(const pci_bus *bus, uint8_t *table)
{
    const int bbvideo = pci_slot_for(bus, "bbvideo");
    const struct { const char *name; uint32_t routing; } devices[] = {
        { "mpc105", 0xff00 }, { "sio", 0xff00 }, { "ncr53c810", 0x1401 },
        { bbvideo >= 0 ? "bbvideo" : "cirrus", bbvideo >= 0 ? 0x1500 : 0x1501 },
        { "voodoo", 0x1600 }, { bbvideo >= 0 ? "cirrus" : NULL, 0xff01 },
    };
    unsigned count = 0;
    for (unsigned i = 0; i < sizeof devices / sizeof devices[0]; i++) {
        if (!devices[i].name) continue;
        const int slot = pci_slot_for(bus, devices[i].name);
        if (slot < 0) continue;
        const pci_func *fn = &bus->fn[slot];
        const uint8_t *cfg = fn->cfg;
        uint8_t *row = table + count++ * BOOT_PCI_RECORD_SIZE;
        boot_pci_u32(row, 0x00, (uint32_t)cfg[1] << 24 | (uint32_t)cfg[0] << 16 |
                                  (uint32_t)cfg[3] << 8 | cfg[2]);
        boot_pci_u32(row, 0x04, (fn->devnum >> 3) << 16 | cfg[8]);
        boot_pci_u32(row, 0x08, (uint32_t)cfg[10] << 16 | (uint32_t)cfg[11] << 8 | cfg[9]);
        boot_pci_u32(row, 0x70, devices[i].routing);

        const uint32_t bar0 = boot_pci_read_bar(fn, 0x10);
        if (i == 2 && bar0) {
            const uint32_t io = bar0 & ~3u;
            const uint32_t mem = boot_pci_read_bar(fn, 0x14);
            boot_pci_u32(row, 0x24, 0x80000000u + io);
            boot_pci_u32(row, 0x28, 0xc0000000u + mem);
            boot_pci_u32(row, 0x3c, io);
            boot_pci_u32(row, 0x40, mem);
            boot_pci_u32(row, 0x54, 0x100);
            boot_pci_u32(row, 0x58, 0x100);
            boot_pci_u32(row, 0x6c, 0x01000000);
        } else if (i >= 3 && bar0) {
            const uint32_t mem = bar0 & ~15u;
            boot_pci_u32(row, 0x24, 0xc0000000u + mem);
            boot_pci_u32(row, 0x3c, mem);
            boot_pci_u32(row, 0x54, 0x01000000);
            boot_pci_u32(row, 0x6c, (bar0 & 15u) << 24);
        }
    }
    return count;
}

int machine_build_boot_params(machine *m, machine_boot_bus bus, unsigned unit)
{
    /* Standalone kernel injection has no selected volume. Keep its historical geometry. */
    return machine_build_boot_params_at(m, bus, unit, 0, 0x11844000u, 0);
}

int machine_build_boot_params_at(machine *m, machine_boot_bus bus, unsigned unit,
                                 uint64_t offset, uint64_t size, unsigned partition_id)
{
    if (!m || (bus != MACH_BOOT_SCSI && bus != MACH_BOOT_IDE) ||
        unit >= (bus == MACH_BOOT_SCSI ? 7u : 2u)) return -1;

    char volume[32];
    char short_paths[64] = {0};
    char long_path[40];
    if (bus == MACH_BOOT_SCSI) {
        snprintf(volume, sizeof volume, "/scsi_0_%u_0_0_0", unit);
        snprintf(short_paths, 32, "/dev/disk/scsi/0%u0/raw", unit);
        snprintf(long_path, sizeof long_path, "/dev/disk/scsi/0/%u/0/raw", unit);
    } else {
        const char *drive = unit == 0 ? "master" : "slave";
        snprintf(volume, sizeof volume, "/ide_0_%s_0_0_0", drive);
        snprintf(short_paths, 32, "/dev/disk/ide/0/%s/raw", drive);
        snprintf(long_path, sizeof long_path, "/dev/disk/ide/ata/0/%s/0/raw", drive);
    }
    const uint32_t short_size = (uint32_t)strlen(short_paths) + 1;
    const uint32_t short_stride = KV_ALIGN16(short_size);
    memcpy(short_paths + short_stride, short_paths, short_size);

    static const char s_fs[] = "bfs";
    static const char s_kn2[] = "kernel_joe";
    static const char s_unk[] = "UNKNOWN";
    static const char s_kname[] = "system/kernel";
    static const uint8_t s_zero1[1] = {0};
    static const uint8_t s_zero4[4] = {0};
    uint8_t boot_offset[8];
    for (unsigned i = 0; i < sizeof boot_offset; i++)
        boot_offset[i] = (uint8_t)(offset >> (56 - 8 * i));
    /* Older kernels consult these four 44-byte descriptors before ATA IDENTIFY. */
    uint8_t ide_devices[176] = {0};
    if (bus == MACH_BOOT_IDE) {
        for (unsigned i = 0; i < 2; ++i) {
            const bebox_disk *disk = m->ide[i].disk;
            if (!m->ide[i].present || !disk) continue;
            uint8_t *record = ide_devices + i * 44;
            const uint32_t blocks = disk->blocks > UINT32_MAX ? UINT32_MAX : (uint32_t)disk->blocks;
            const unsigned sectors_per_cylinder = disk->heads * disk->sectors;
            record[0] = (uint8_t)(blocks >> 24);
            record[1] = (uint8_t)(blocks >> 16);
            record[2] = (uint8_t)(blocks >> 8);
            record[3] = (uint8_t)blocks;
            record[4] = (uint8_t)(disk->cylinders >> 8);
            record[5] = (uint8_t)disk->cylinders;
            record[9] = (uint8_t)disk->heads;
            record[11] = (uint8_t)disk->sectors;
            record[12] = (uint8_t)(sectors_per_cylinder >> 8);
            record[13] = (uint8_t)sectors_per_cylinder;
            record[14] = 2; /* 512 bytes per sector, big-endian. */
            record[19] = 1; /* LBA supported. */
            record[35] = 1; /* Drive present. */
        }
    }

    const uint32_t memsize = m->bus.ram_size;
    const uint32_t ldinfo = m->hle_layout.kernel_resident;
    const uint32_t fsld = m->hle_layout.bfs_resident;
    const uint32_t lbsz = 0x200;
    const uint32_t kvbase = memsize < (32u << 20)
                          ? memsize / 2 + 0x80000u : MACH_BOOT_KV_BASE;
    /* The entry header uses one low bit for each populated 32 MiB bank. */
    const uint32_t banks = (m->ram_mb + 31u) / 32u;
    const uint32_t bank_mask = (1u << banks) - 1u;

    /* Container header and boot device names. */
    {
        const uint32_t hdr[8] = {
            0x00000006u, 0x00010100u, m->hle_layout.kernel_entry_ptr, m->hle_layout.heap,
            ldinfo, fsld, MACH_PEF_CODE_ADDR, m->hle_layout.code_size
        };
        for (int i = 0; i < 8; i++) kv_put32(m, kvbase + (uint32_t)i * 4, hdr[i]);
        kv_put32(m, kvbase + 0x20, m->hle_layout.kernel_data);
        kv_put32(m, kvbase + 0x24, m->hle_layout.data_size);
        kv_put(m, kvbase + 0x28, volume, strlen(volume) + 1);
    }

    uint8_t pci_table[(BOOT_PCI_MAX_RECORDS * BOOT_PCI_RECORD_SIZE + 15u) & ~15u] = {0};
    const unsigned pci_count = build_boot_pci_table(&m->pci, pci_table);
    m->pci_table_funcs = (int)pci_count;
    const uint32_t pci_size = pci_count * BOOT_PCI_RECORD_SIZE;

    /* pci_busses holds the bus base, two device/function fields, and a version. */
    const uint32_t pci_busses[4] = { 0x80000000u, 0x80000cf8u, 0x80000cfcu,
                                     0x01000042u };

    /* Keep the original node order, with driver settings first. */
    uint8_t partition[4];
    boot_pci_u32(partition, 0, partition_id);
    const struct kv_spec spec[] = {
        { "driversettings",                 NULL,      0,   KV_BLOB,  0 },
        { "memsize",                        NULL,      4,   KV_DWORD, 0 },
        { "boot_kernel_name",               s_kname,   14,  KV_BLOB,  0 },
        { "boot_config_dev_2",              s_zero1,   1,   KV_BLOB,  0 },
        { "boot_kernel_dev_2",              short_paths, short_size, KV_BLOB, 2 * short_stride },
        { "boot_config_dev",                NULL,      4,   KV_BOOTCFG, 0 },
        { "boot_kernel_dev",                s_unk,     8,   KV_BLOB,  0 },
        { "ide_devices",                    ide_devices, sizeof ide_devices, KV_BLOB, 0 },
        { "boot_kernel_partition_id",       partition, 4,  KV_BLOB,  0 },
        { "boot_kernel_session_id",         s_zero4,   4,   KV_BLOB,  0 },
        { "boot_kernel_logical_block_size", NULL,      4,   KV_DWORD, 0 },
        { "boot_kernel_size",               NULL,      8,   KV_KSIZE, 0 },
        { "boot_kernel_off",                boot_offset,   8,   KV_BLOB,  0 },
        { "boot_kernel_dev_3",              long_path, (uint32_t)strlen(long_path) + 1, KV_BLOB, 0 },
        { "boot_kernel_fs",                 s_fs,      4,   KV_BLOB,  0 },
        { "boot_kernel_name_2",             s_kn2,     11,  KV_BLOB,  0 },
        { "debug_output",                   s_zero4,   4,   KV_BLOB,  0 },
        { "fs_ld_info",                     NULL,      4,   KV_DWORD, 0 },
        { "kernel_ld_info",                 NULL,      4,   KV_DWORD, 0 },
        { "pci_table_v5",                   pci_table, pci_size, KV_BLOB,
                                            (pci_size + 15u) & ~15u },
        { "pci_busses",                     NULL,      16,  KV_BUSSES, 0 },
    };
    const size_t nspec = sizeof spec / sizeof spec[0];

    uint32_t node_addr[32], name_addr[32], data_addr[32];
    uint32_t cur = kvbase + 0x70;

    for (size_t i = 0; i < nspec; i++) {
        cur = KV_ALIGN16(cur);
        node_addr[i] = cur;
        name_addr[i] = cur + 0x10;
        data_addr[i] = KV_ALIGN16(name_addr[i] + (uint32_t)strlen(spec[i].name) + 1);
        const uint32_t span = spec[i].dw ? spec[i].dw
                                          : (spec[i].size ? spec[i].size : 4);
        cur = data_addr[i] + span;
    }

    const uint32_t devptr = data_addr[4] + short_stride;

    for (size_t i = 0; i < nspec; i++) {
        const uint32_t next = (i + 1 < nspec) ? node_addr[i + 1] : 0;
        kv_put32(m, node_addr[i] + 0, next);
        kv_put32(m, node_addr[i] + 4, name_addr[i]);
        kv_put32(m, node_addr[i] + 8, spec[i].size);
        kv_put32(m, node_addr[i] + 12, data_addr[i]);
        kv_put(m, name_addr[i], spec[i].name, strlen(spec[i].name) + 1);

        switch (spec[i].kind) {
        case KV_DWORD:
            kv_put32(m, data_addr[i], kv_dword_value(spec[i].name, memsize,
                                                     lbsz, fsld, ldinfo));
            break;
        case KV_BOOTCFG:
            kv_put32(m, data_addr[i], devptr);
            break;
        case KV_KSIZE:
            kv_put32(m, data_addr[i], (uint32_t)(size >> 32));
            kv_put32(m, data_addr[i] + 4, (uint32_t)size);
            break;
        case KV_BUSSES:
            for (int k = 0; k < 4; k++)
                kv_put32(m, data_addr[i] + (uint32_t)k * 4, pci_busses[k]);
            break;
        case KV_BLOB:
        default:
            /* Use the occupied width to include the second device-name copy at +0x20. */
            if (spec[i].data) {
                const uint32_t w = spec[i].dw ? spec[i].dw : spec[i].size;
                if (w) kv_put(m, data_addr[i], spec[i].data, w);
            }
            break;
        }
    }

    /* Boot header at 0x3010. */
    kv_put32(m, MACH_BOOT_HDR_BASE + 0x00, memsize);
    kv_put32(m, MACH_BOOT_HDR_BASE + 0x04, 0xfeedbabeu);
    kv_put32(m, MACH_BOOT_HDR_BASE + 0x08, m->hle_layout.kernel_entry_ptr);
    kv_put32(m, MACH_BOOT_HDR_BASE + 0x0c, node_addr[0]);   /* Template list head. */
    kv_put32(m, MACH_BOOT_HDR_BASE + 0x10, 0);
    kv_put32(m, MACH_BOOT_HDR_BASE + 0x14, kvbase + 0x18);
    kv_put32(m, MACH_BOOT_HDR_BASE + 0x18, bank_mask);
    /* The heap starts one page above the resident BFS PEF container. Starting
     * it at 0xf7000 lets the guest allocator overwrite the module header. */
    kv_put32(m, MACH_BOOT_HDR_BASE + 0x1c, m->hle_layout.heap);

    return 0;
}
