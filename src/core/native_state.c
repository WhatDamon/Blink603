/* Versioned native checkpoint. Only explicit guest fields go on disk. Host
 * pointers, file handles, callbacks, and C structure padding are never stored. */
#include "core/native_state.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NATIVE_STATE_MAGIC "BeBoxPrt"
#define NATIVE_VERSION 30u
#define NATIVE_VOODOO_VERSION 31u
#define CHECKPOINT_PAGE 4096u

typedef struct {
    FILE *file;
    int reading, failed, unsupported, media_mismatch;
} stream;

static void bytes(stream *s, void *p, size_t size)
{
    if (s->failed || !size) return;
    size_t done = s->reading ? fread(p, 1, size, s->file) : fwrite(p, 1, size, s->file);
    if (done != size) s->failed = 1;
}

static uint64_t scalar(stream *s, uint64_t value, unsigned width)
{
    uint8_t wire[8];
    if (s->failed) return 0;
    if (!s->reading)
        for (unsigned i = 0; i < width; ++i) wire[i] = (uint8_t)(value >> (8 * i));
    bytes(s, wire, width);
    if (!s->reading || s->failed) return value;
    value = 0;
    for (unsigned i = 0; i < width; ++i) value |= (uint64_t)wire[i] << (8 * i);
    return value;
}

#define U8(x)  ((x) = (uint8_t)scalar(s, (uint8_t)(x), 1))
#define U16(x) ((x) = (uint16_t)scalar(s, (uint16_t)(x), 2))
#define U32(x) ((x) = (uint32_t)scalar(s, (uint32_t)(x), 4))
#define I32(x) ((x) = (int32_t)(uint32_t)scalar(s, (uint32_t)(x), 4))
#define U64(x) ((x) = scalar(s, (uint64_t)(x), 8))
#define RAW(x) bytes(s, (x), sizeof(x))
#define ARRAY(x, op) do { \
    for (size_t index = 0; index < sizeof(x) / sizeof((x)[0]); ++index) op((x)[index]); \
} while (0)

static void block_tag(stream *s, const char expected[8])
{
    char wire[8];
    memcpy(wire, expected, sizeof wire);
    bytes(s, wire, sizeof wire);
    if (memcmp(wire, expected, sizeof wire)) s->failed = 1;
}

static void sparse(stream *s, void *buffer, size_t size)
{
    uint8_t *p = buffer;
    static const uint8_t zero[CHECKPOINT_PAGE];
    if (!p && size) { s->failed = 1; return; }
    while (size && !s->failed) {
        size_t count = size < sizeof zero ? size : sizeof zero;
        uint8_t present = s->reading ? 0 : memcmp(p, zero, count) != 0;
        U8(present);
        if (present == 1) bytes(s, p, count);
        else if (present != 0) s->failed = 1;
        else if (s->reading) memset(p, 0, count);
        size -= count;
        p += count;
    }
}

static void config(stream *s, native_state_info *info)
{
    char magic[] = NATIVE_STATE_MAGIC;
    bytes(s, magic, 8);
    /* Only machines with an SST-1 carry the extended video payload. */
    uint32_t version = info->tmu_count ? NATIVE_VOODOO_VERSION : NATIVE_VERSION;
    U32(version);
    if (!s->failed && (memcmp(magic, NATIVE_STATE_MAGIC, 8) ||
                       (version != NATIVE_VERSION && version != NATIVE_VOODOO_VERSION))) {
        s->unsupported = s->failed = 1;
        return;
    }
    U32(info->ram_mb); U32(info->clock_hz); U32(info->tmu_count);
    if (!s->failed && (version == NATIVE_VOODOO_VERSION) != (info->tmu_count != 0)) {
        s->unsupported = s->failed = 1;
        return;
    }
    I32(info->bbvideo); I32(info->net);
    if (info->ram_mb != bebus_round_ram(info->ram_mb) ||
        (info->clock_hz != BEBUS_CLOCK_HZ_603 && info->clock_hz != BEBUS_CLOCK_HZ_603E) ||
        info->tmu_count > 2 || (unsigned)info->bbvideo > 1 || (unsigned)info->net > 1)
        s->failed = 1;
    if (s->failed) return;
    for (unsigned id = 0; id < SCSI_MAX_ID; ++id) {
        native_cd_info *cd = &info->cd[id];
        U8(cd->mode);
        if (cd->mode == NATIVE_CD_CONFIGURED) continue;
        U16(cd->block_size);
        if (cd->mode > NATIVE_CD_EJECTED || (cd->block_size != 512 && cd->block_size != 2048)) {
            s->failed = 1;
            return;
        }
        if (cd->mode == NATIVE_CD_REPLACED) {
            uint16_t length = s->reading ? 0 : (uint16_t)strlen(cd->path);
            U16(length);
            if (!length || length >= sizeof cd->path) { s->failed = 1; return; }
            bytes(s, cd->path, length);
            if (memchr(cd->path, '\0', length) || !bebox_path_is_cd(cd->path)) {
                s->failed = 1;
                return;
            }
        }
    }
    uint16_t length = s->reading ? 0 : (uint16_t)strlen(info->floppy);
    U16(length);
    if (length >= sizeof info->floppy) { s->failed = 1; return; }
    bytes(s, info->floppy, length);
    if (memchr(info->floppy, '\0', length)) s->failed = 1;
    I32(info->s3);
    if ((unsigned)info->s3 > 1) s->failed = 1;
}

int native_state_probe_result(FILE *file, native_state_info *info)
{
    stream io = {.file = file, .reading = 1};
    *info = (native_state_info){0};
    config(&io, info);
    if (io.unsupported) return NATIVE_LOAD_UNSUPPORTED;
    return io.failed ? NATIVE_LOAD_INVALID : 0;
}

int native_state_probe(FILE *file, native_state_info *info)
{
    return native_state_probe_result(file, info) == 0 ? 0 : -1;
}

int native_state_attach_scsi(machine *m, int id, const char *configured,
                             const native_state_info *info)
{
    if (id < 0 || id >= SCSI_MAX_ID) return -1;
    const native_cd_info *cd = &info->cd[id];
    if (cd->mode != NATIVE_CD_CONFIGURED && configured && *configured &&
        strcmp(configured, BEBOX_EMPTY_SCSI_CD) && !bebox_path_is_cd(configured))
        return -1;
    if (cd->mode == NATIVE_CD_EJECTED) return machine_attach_empty_cd(m, id, cd->block_size);
    if (cd->mode == NATIVE_CD_REPLACED) {
        const int attached = machine_attach_scsi(m, id, cd->path);
        if (attached != 0) return attached;
        snprintf(m->scsi.tgt[id].replacement_cd, sizeof m->scsi.tgt[id].replacement_cd,
                 "%s", cd->path);
        return 0;
    }
    return machine_attach_scsi(m, id, configured);
}

static void cpu_state(stream *s, ppc_state *c, unsigned clock_hz)
{
    ARRAY(c->gpr, U32); U32(c->pc); U32(c->cr); U32(c->lr); U32(c->ctr);
    U32(c->xer); U32(c->msr); U32(c->srr0); U32(c->srr1);
    ARRAY(c->gpr_bank, U32); U32(c->exc_toc); U32(c->exc_stack); I32(c->exc_toc_valid);
    ARRAY(c->mmu_page, U32); I32(c->mmu_count); I32(c->mmu_fault_on);
    U32(c->dar); U32(c->dsisr); ARRAY(c->sr, U32); ARRAY(c->fpr, U64); U32(c->fpscr);
    ARRAY(c->spr, U32); U32(c->cpu_id);
    U32(c->tlb_dmiss); U32(c->tlb_dcmp); U32(c->tlb_hash1); U32(c->tlb_hash2);
    U32(c->tlb_imiss); U32(c->tlb_icmp);
    for (unsigned bank = 0; bank < 2; ++bank)
        for (unsigned set = 0; set < PPC_TLB_SETS; ++set)
            for (unsigned way = 0; way < 2; ++way) {
                U32(c->tlb[bank][set][way].compare);
                U32(c->tlb[bank][set][way].effective_page);
                U32(c->tlb[bank][set][way].rpa);
            }
    RAW(c->tlb_next_way);
    I32(c->mmu_603); I32(c->tlb_model_on); U32(c->tlb_bitmap); U32(c->tlb_ea_base);
    U32(c->tlb_dcmp_buf); U32(c->tlb_dcmp_stride); U32(c->tlb_dcmp_cursor);
    U32(c->spin_pc); U32(c->spin_count); U32(c->reserve_ea);
    U64(c->tb_ticks); U32(c->tb_clock_remainder); U32(c->dec); I32(c->dec_pending);
    if (s->reading) c->idle_branch = 0;
    if ((unsigned)c->mmu_count > PPC_MMU_PAGES || c->tlb_dcmp_cursor >= 4096 ||
        c->tb_clock_remainder >= (clock_hz == BEBUS_CLOCK_HZ_603E ? 16u : 8u)) s->failed = 1;
    for (unsigned bank = 0; bank < 2; ++bank)
        for (unsigned set = 0; set < PPC_TLB_SETS; ++set)
            if (c->tlb_next_way[bank][set] > 1) s->failed = 1;
}

static void pic_state(stream *s, pic8259 *p)
{
    U8(p->irr); U8(p->isr); U8(p->imr); U8(p->lines);
    U8(p->icw1); U8(p->icw2); U8(p->icw3); U8(p->icw4); U8(p->elcr);
    I32(p->out); I32(p->init); U8(p->vector_base); I32(p->single);
    I32(p->auto_eoi); U8(p->cascade);
    if ((unsigned)p->init > 3) s->failed = 1;
}

static void timer_state(stream *s, machine *m)
{
    for (unsigned i = 0; i < 2; ++i) pic_state(s, &m->pic.pic[i]);
    for (unsigned i = 0; i < 3; ++i) {
        pit_channel *p = &m->pit.ch[i];
        U16(p->divisor); U32(p->counter); U8(p->cmd); U8(p->rw); U8(p->mode);
        I32(p->bcd); I32(p->latch_lsb); U8(p->pending_lsb);
        I32(p->running); I32(p->output); U32(p->reload_ticks);
        U16(p->latched_count); U8(p->latched_status); U8(p->count_latch);
        U8(p->status_latched); U8(p->read_high); U8(p->loaded); U8(p->gate);
        U8(p->terminal);
        if (p->rw > 3 || p->mode > 7 || p->counter > 65536 || p->reload_ticks > 65536)
            s->failed = 1;
        if (p->count_latch > 3 || p->status_latched > 1 || p->read_high > 1 ||
            p->loaded > 1 || p->gate > 1 || p->terminal > 1 || (p->running && !p->reload_ticks))
            s->failed = 1;
    }
    I32(m->pit.initialized); U32(m->pit_phase);
    U8(m->rtc.index); RAW(m->rtc.reg); U32(m->rtc.clock_remainder);
    U64(m->rtc.update_clocks); U64(m->rtc.periodic_clocks);
    if (m->rtc.index >= RTC_REG_COUNT || m->rtc.clock_remainder >= RTC_TICK_CLOCKS ||
        m->pit_phase >= m->clock_hz) s->failed = 1;
}

static void input_state(stream *s, machine *m)
{
    kbc_dev *k = &m->kbc;
    U8(k->cmd_byte); U8(k->aux_enabled); U8(k->status); U8(k->pending_cmd);
    U8(k->nmi_status); U8(k->output_port); U8(k->keyboard_parameter);
    U8(k->aux_parameter); U8(k->scan_set); I32(k->scanning); I32(k->break_pending);
    RAW(k->queue); RAW(k->source); I32(k->q_head); I32(k->q_count);
    if ((unsigned)k->q_head >= KBC_QUEUE_MAX || (unsigned)k->q_count > KBC_QUEUE_MAX)
        s->failed = 1;
    U32(k->clock_hz); U32(k->input_clocks); U32(k->output_clocks);
    U8(k->input_port); U8(k->input_value); U8(k->last_output);
    if ((k->clock_hz && k->clock_hz != m->clock_hz) ||
        k->input_clocks > ((uint64_t)k->clock_hz + 19999) / 20000 ||
        k->output_clocks > ((uint64_t)k->clock_hz + 9999) / 10000 ||
        (k->input_clocks && k->input_port != KBC_PORT_CMD && k->input_port != KBC_PORT_DATA) ||
        (k->output_clocks && (!k->q_count || (k->status & KBC_STATUS_OBF))))
        s->failed = 1;
    for (unsigned i = 0; i < 4; ++i) {
        uart_dev *u = &m->uart[i];
        U8(u->rbr); U8(u->thr); U8(u->ier); U8(u->iir); U8(u->fcr); U8(u->lcr);
        U8(u->mcr); U8(u->lsr); U8(u->msr); U8(u->scr); U8(u->dll); U8(u->dlm);
        I32(u->rx_ready); I32(u->tx_irq_pending); RAW(u->rx_saved);
        if ((unsigned)u->tx_irq_pending > 1) s->failed = 1;
        U32(u->rx_saved_count); U32(u->rx_saved_pos); I32(u->rx_saved_latched);
        if (u->rx_saved_count > sizeof u->rx_saved || u->rx_saved_pos > u->rx_saved_count)
            s->failed = 1;
    }
}

static void audio_ring_state(stream *s, cs4231_dev *c)
{
    const uint32_t read = atomic_load(&c->ring_rd);
    const uint32_t capacity = sizeof c->ring / sizeof c->ring[0] / 2;
    uint32_t pending = s->reading ? 0 : atomic_load(&c->ring_wr) - read;
    uint8_t started = c->ring_started;
    U32(c->ring_phase);
    U8(started);
    U32(pending);
    if (pending > capacity || c->ring_phase > UINT16_MAX || started > 1) {
        s->failed = 1;
        return;
    }
    /* Host audio has stopped. Preserve unread PCM in consumer order. */
    for (uint32_t i = 0; i < pending && !s->failed; ++i) {
        const uint32_t offset = s->reading ? 2 * i : 2 * ((read + i) & (capacity - 1));
        for (unsigned channel = 0; channel < 2; ++channel) {
            uint16_t sample = s->reading ? 0 : (uint16_t)c->ring[offset + channel];
            U16(sample);
            if (s->reading) c->ring[offset + channel] = (int16_t)sample;
        }
    }
    if (s->reading && !s->failed) {
        atomic_store(&c->ring_rd, 0);
        atomic_store(&c->ring_wr, pending);
        c->ring_started = started;
    }
}

static void codec_state(stream *s, machine *m)
{
    dma_dev *chips[] = {&m->dma.master, &m->dma.slave};
    for (unsigned i = 0; i < 2; ++i) {
        dma_dev *d = chips[i];
        ARRAY(d->addr, U16); ARRAY(d->count, U16);
        ARRAY(d->base_addr, U16); ARRAY(d->base_count, U16);
        RAW(d->page); RAW(d->high_page); RAW(d->transfer_size); RAW(d->mode);
        U8(d->mask); U8(d->status); U8(d->command); U8(d->request); I32(d->flipflop);
        for (unsigned ch = 0; ch < DMA_CHANNELS; ++ch)
            if (d->transfer_size[ch] > 3) s->failed = 1;
    }
    cs4231_dev *c = &m->cs4231;
    uint32_t rate = atomic_load(&c->rate);
    U32(rate); U8(c->index); RAW(c->regs); U32(c->play_count); U32(c->frames);
    U32(c->underruns); I32(c->irq); U8(c->last_byte); U64(c->clk_accum);
    U32(c->queued); RAW(c->pcm); U32(c->pcm_count); U32(c->played);
    U16(c->capture_count);
    U32(c->timer_elapsed); U32(c->timer_remainder);
    if (c->timer_remainder >= CS4231_TIMER_QUANTUM) s->failed = 1;
    U32(c->audible_frame);
    if (rate > 64000 || c->index > 127 || c->queued > 4096 || c->pcm_count > sizeof c->pcm)
        s->failed = 1;
    if (s->reading && !s->failed) atomic_store(&c->rate, rate);
    audio_ring_state(s, c);
}

static void pci_state(stream *s, machine *m)
{
    uint32_t count = (unsigned)m->pci.count;
    U32(count);
    if (count != (unsigned)m->pci.count || count > PCI_MAX_DEV) { s->failed = 1; return; }
    U32(m->pci.config_address);
    unsigned seen = 0;
    for (unsigned i = 0; i < count; ++i) {
        pci_func *f = &m->pci.fn[i];
        uint32_t devnum = f->devnum;
        uint8_t cfg[PCI_CFG_SIZE];
        memcpy(cfg, f->cfg, sizeof cfg);
        U32(devnum); RAW(cfg);
        if (devnum > 248 || devnum % 8 || (seen & (1u << (devnum / 8))) ||
            memcmp(cfg, f->cfg, 4)) { s->failed = 1; return; }
        seen |= 1u << (devnum / 8);
        f->devnum = devnum;
        if (f->is_voodoo) {
            cfg[0x0e] = f->cfg[0x0e];
            cfg[0x0f] = f->cfg[0x0f];
        }
        memcpy(f->cfg, cfg, sizeof cfg);
    }
    if (s->reading && !s->failed) machine_pci_sync_devices(m);
}

static void vga_state(stream *s, vga_dev *v)
{
    RAW(v->sr); RAW(v->cr); RAW(v->gr); RAW(v->ar);
    U8(v->misc); U8(v->pal_mask); U8(v->dac_read); U8(v->dac_write);
    U8(v->dac_component); RAW(v->dac_staging); U8(v->dac_read_mode);
    RAW(v->cursor_palette); U8(v->cursor_x_low); U8(v->cursor_y_low);
    U8(v->sr_index); U8(v->cr_index); U8(v->gr_index); U8(v->ar_index);
    I32(v->ar_flip); U8(v->status_mono); U8(v->status_color); RAW(v->palette);
    if (v->dac_component > 2 || v->vram_size != VGA_VRAM_SIZE) s->failed = 1;
    U16(v->status_reads); U32(v->retrace_clocks);
    if (v->status_reads > 511) s->failed = 1;
    U8(v->hidden_dac); U8(v->dac_mask_reads);
    if (v->dac_mask_reads > 4) s->failed = 1;
    vga_host_blt *blt = &v->host_blt;
    U16(blt->rows);
    if (blt->rows) {
        U32(blt->dest); U16(blt->pitch); U16(blt->width);
        U16(blt->row_size); U16(blt->cursor); U8(blt->mode); U8(blt->rop);
        if (!vga_host_blt_valid(blt)) s->failed = 1;
        else bytes(s, blt->source, blt->row_size);
    }
    sparse(s, v->vram, v->vram_size);
}

static void bbvideo_state(stream *s, bbvideo_dev *b)
{
    U8(b->index); ARRAY(b->regs, U32); U32(b->byte_phase); ARRAY(b->palette, U32);
    U32(b->pending); ARRAY(b->cmd, U32); I32(b->cursor_on);
    I32(b->cursor_w); I32(b->cursor_h); I32(b->cursor_x); I32(b->cursor_y);
    I32(b->cursor_hx); I32(b->cursor_hy); bytes(s, b->cursor_masks, sizeof b->cursor_masks);
    if (b->regs[BBV_REG_WIDTH] > 1600 || b->regs[BBV_REG_HEIGHT] > 1200 ||
        b->regs[BBV_REG_PAL_INDEX] > 255 || (unsigned)b->cursor_w > BBVIDEO_CURSOR_MAX ||
        (unsigned)b->cursor_h > BBVIDEO_CURSOR_MAX || b->vram_size != BBVIDEO_VRAM_SIZE)
        s->failed = 1;
    sparse(s, b->vram, b->vram_size);
}

static void ieee_double(stream *s, double *value)
{
    uint64_t bits;
    _Static_assert(sizeof(double) == sizeof(uint64_t), "binary64 required");
    memcpy(&bits, value, sizeof bits);
    U64(bits);
    memcpy(value, &bits, sizeof bits);
}

static void s3_state(stream *s, s3_dev *v)
{
    RAW(v->cr); U8(v->bank); U8(v->dac_command); U8(v->dac_reads); U8(v->feature);
    RAW(v->latch); RAW(v->cursor_fg); RAW(v->cursor_bg);
    U8(v->cursor_fg_index); U8(v->cursor_bg_index);
    s3_engine *e = &v->engine;
    U16(e->cur_x); U16(e->cur_y); U16(e->dest_x); U16(e->dest_y); U16(e->err_term);
    U16(e->major); U16(e->minor); U16(e->top); U16(e->left); U16(e->bottom); U16(e->right);
    U16(e->pixel_control); U16(e->misc); U16(e->misc2); U16(e->read_select);
    U16(e->bg_mix); U16(e->fg_mix); U16(e->command); U16(e->subsystem); U16(e->adv_func);
    U32(e->bg); U32(e->fg); U32(e->write_mask); U32(e->read_mask); U32(e->compare);
    U8(e->high_half); U16(e->color_port); U16(e->color_read_latch); U16(e->read_latch);
    U16(e->multifunction); U16(e->stroke);
    U16(e->pending_port); U8(e->pending_low); U8(e->read_pending);
    s3_transfer *t = &v->transfer;
    I32(t->x); I32(t->y); I32(t->start_x); I32(t->width); I32(t->height);
    I32(t->column); I32(t->row); I32(t->dx); I32(t->dy);
    U32(t->word); U32(t->pixel); U8(t->active); U8(t->mono);
    U8(t->word_bytes); U8(t->count); U8(t->pixel_bytes);
    if (v->cursor_fg_index > 3 || v->cursor_bg_index > 3 ||
        v->dac_reads > 6 || v->bank > 127 || t->active > 1 ||
        t->mono > 1 || t->pixel_bytes > 3 || e->high_half > 1 || e->read_pending > 1 ||
        (e->pending_port && e->pending_port != 0x9ae8 && e->pending_port != 0x9ee8 &&
            e->pending_port != 0xbee8) ||
        (t->active && ((t->word_bytes != 1 && t->word_bytes != 2 && t->word_bytes != 4) ||
            t->count >= t->word_bytes || t->width < 1 || t->width > 4096 ||
            t->height < 1 || t->height > 4096 ||
            t->column < 0 || t->column >= t->width || t->row < 0 || t->row >= t->height ||
            t->x < -6143 || t->x > 6142 || t->y < -6143 || t->y > 6142 ||
            t->start_x < -2048 || t->start_x > 2047 ||
            (t->dx != 1 && t->dx != -1) || (t->dy != 1 && t->dy != -1))))
        s->failed = 1;
}

static void video_state(stream *s, machine *m)
{
    vga_state(s, &m->vga);
    if (m->s3_enabled) s3_state(s, &m->s3);
    if (m->bbvideo.present) bbvideo_state(s, &m->bbvideo);
    if (!m->voodoo_tmu_count || s->failed) return;
    voodoo_state *v = &m->voodoo;
    ARRAY(v->fbi, U32);
    ARRAY(v->fog_table, U32);
    for (unsigned unit = 0; unit < 2; ++unit) {
        ARRAY(v->tmu[unit], U32);
        ARRAY(v->texture_palette[unit], U32);
        for (unsigned table = 0; table < 2; ++table) ARRAY(v->ncc_coefficients[unit][table], U32);
    }
    for (unsigned i = 0; i < 3; ++i) {
        ARRAY(v->vertex[i], I32); ARRAY(v->plane[i], I32);
        ieee_double(s, &v->w_plane[i]);
        for (unsigned unit = 0; unit < 2; ++unit)
            for (unsigned component = 0; component < 3; ++component)
                ieee_double(s, &v->texture_plane[unit][i][component]);
    }
    U32(v->front_buffer); U64(v->clocks); U64(v->frame_start); U64(v->next_retrace);
    U32(v->frame_period); U32(v->retraces_to_swap); RAW(v->dac); RAW(v->dac_indexed);
    U8(v->retraces_since_swap); U8(v->clut_programmed); ARRAY(v->clut, U32);
    U32(v->dac_write_pos); U32(v->dac_read_pos); U8(v->dac_readback);
    uint32_t fifo = v->queue_count <= VOODOO_QUEUE_LIMIT ? (uint32_t)v->queue_count : UINT32_MAX;
    U32(fifo);
    if (fifo > VOODOO_QUEUE_LIMIT || v->front_buffer > 2 || v->retraces_to_swap > 256 ||
        v->clut_programmed > 1 ||
        v->frame_start > v->clocks || !v->framebuffer) { s->failed = 1; return; }
    for (uint32_t i = 0; i < fifo && !s->failed; ++i) {
        struct voodoo_write_entry entry = {0};
        if (!s->reading) entry = v->queue[(v->queue_head + i) % v->queue_capacity];
        U32(entry.offset); U32(entry.value); U32(entry.mask);
        if (s->reading && !s->failed && voodoo_restore_queued_write(v, entry.offset,
                                                                    entry.value, entry.mask) != 0)
            s->failed = 1;
    }
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    sparse(s, v->framebuffer, VOODOO_FB_PIXELS * sizeof(uint16_t));
#else
    for (size_t i = 0; i < VOODOO_FB_PIXELS; ++i) U16(v->framebuffer[i]);
#endif
    for (unsigned i = 0; i < 2; ++i) sparse(s, v->texture_ram[i], VOODOO_TEXTURE_BYTES);
}

static void network_state(stream *s, ne2000_dev *n)
{
    if (!n->present) return;
    U8(n->cr); U8(n->pstart); U8(n->pstop); U8(n->tsr); U8(n->tpsr);
    U16(n->tbcr); U8(n->isr); U16(n->rsar); U16(n->rbcr);
    U8(n->rcr); U8(n->tcr); U8(n->dcr); U8(n->imr); RAW(n->par);
    U8(n->curr); RAW(n->mar); U8(n->rsr); U8(n->bnry);
    sparse(s, n->mem, sizeof n->mem);
    /* The old host transport does not carry across a restart. */
    if (s->reading) { n->tx_ready = 0; n->tx_len = 0; n->rx_have = 0; }
    if (n->pstop > sizeof n->mem / 256u) s->failed = 1;
}

static uint32_t mtime_nsec(const struct stat *info)
{
#if defined(__APPLE__)
    return (uint32_t)info->st_mtimespec.tv_nsec;
#else
    return (uint32_t)info->st_mtim.tv_nsec;
#endif
}

static void media_mismatch(stream *s)
{
    if (!s->failed) s->media_mismatch = 1;
    s->failed = 1;
}

static void optical_layout_state(stream *s, const bebox_disk *disk)
{
    const unsigned files = bebox_disk_cd_file_count(disk);
    const unsigned tracks = bebox_disk_cd_track_count(disk);
    uint8_t saved_files = (uint8_t)files, saved_tracks = (uint8_t)tracks;
    U8(saved_files); U8(saved_tracks);
    if (saved_files != files || saved_tracks != tracks) { media_mismatch(s); return; }
    const uint32_t disc_end = bebox_disk_cd_leadout(disk);
    if (tracks) {
        uint32_t leadout = disc_end;
        U32(leadout);
        if (leadout != disc_end) { media_mismatch(s); return; }
    }
    for (unsigned i = 0; i < files; ++i) {
        void *handle = NULL;
        struct stat info;
        if (bebox_disk_cd_file_at(disk, i, NULL, &handle) != 0 || !handle ||
            fstat(fileno((FILE *)handle), &info) != 0) { s->failed = 1; return; }
        uint64_t size = (uint64_t)info.st_size, mtime = (uint64_t)info.st_mtime;
        uint32_t nsec = mtime_nsec(&info);
        U64(size); U64(mtime); U32(nsec);
        if (size != (uint64_t)info.st_size || mtime != (uint64_t)info.st_mtime ||
            nsec != mtime_nsec(&info)) {
            media_mismatch(s);
            return;
        }
    }
    for (unsigned i = 0; i < tracks; ++i) {
        const bebox_cd_track *track = bebox_disk_cd_track_at(disk, i);
        if (!track) { s->failed = 1; return; }
        uint32_t fields[] = {track->number, track->control, track->mode, track->file_index,
                             track->lba, track->blocks, track->sector_bytes};
        const uint64_t file_offset = track->file_offset;
        uint64_t offset = file_offset;
        int32_t data_offset = track->data_offset;
        for (unsigned j = 0; j < sizeof fields / sizeof fields[0]; ++j) {
            uint32_t value = fields[j];
            U32(value);
            if (value != fields[j]) { media_mismatch(s); return; }
        }
        U64(offset); I32(data_offset);
        if (offset != file_offset || data_offset != track->data_offset) { media_mismatch(s); return; }
    }
}

static void media_state(stream *s, bebox_disk *disk, int scsi)
{
    enum { MEDIA_ABSENT, MEDIA_FILE, MEDIA_MEMORY };
    const uint8_t present = disk && disk->fh ? MEDIA_FILE :
        disk && disk->memory ? MEDIA_MEMORY : MEDIA_ABSENT;
    if (present == MEDIA_MEMORY && (scsi ||
        !disk->memory_write || !disk->memory_checkpoint_key || disk->size_bytes > SIZE_MAX)) {
        s->failed = 1;
        return;
    }
    uint8_t saved = present;
    U8(saved);
    if (saved > MEDIA_MEMORY) { s->failed = 1; return; }
    if (saved != present) { media_mismatch(s); return; }
    if (present == MEDIA_ABSENT || s->failed) return;
    if (present == MEDIA_MEMORY) {
        uint64_t key = disk->memory_checkpoint_key, size = disk->size_bytes;
        uint8_t dirty = disk->memory_changed != 0;
        U64(key); U64(size); U8(dirty);
        if (dirty > 1) { s->failed = 1; return; }
        if (key != disk->memory_checkpoint_key || size != disk->size_bytes) {
            media_mismatch(s);
            return;
        }
        if (dirty) sparse(s, disk->memory_write, (size_t)size);
        if (!s->failed) disk->memory_changed = dirty;
        return;
    }
    struct stat info;
    int fd = fileno((FILE *)disk->fh);
    if ((!s->reading && bebox_disk_sync(disk) != 0) ||
        fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) { s->failed = 1; return; }
    uint64_t size = (uint64_t)info.st_size, mtime = (uint64_t)info.st_mtime, blocks = disk->blocks;
    uint32_t nsec = mtime_nsec(&info);
    uint64_t track = disk->track_start, view = disk->logical_offset;
    uint32_t offset = (uint32_t)disk->data_offset;
    uint32_t block_size = disk->block_size;
    uint32_t kind = disk->kind, read_only = disk->read_only;
    U64(size); U64(mtime); U32(nsec); U64(blocks); U32(offset); U32(block_size); U32(kind); U32(read_only);
    U64(track); U64(view);
    bebox_disk restored = *disk;
    if (s->reading && scsi && disk->kind == BEBOX_MEDIA_CDROM &&
        (block_size == 512 || block_size == 2048)) {
        /* The guest may change the optical sector size with MODE SELECT. */
        restored.block_size = block_size;
        restored.blocks = bebox_disk_logical_size(&restored) / block_size;
    }
    if (size != (uint64_t)info.st_size || mtime != (uint64_t)info.st_mtime || nsec != mtime_nsec(&info) ||
        blocks != restored.blocks || offset != (uint32_t)restored.data_offset || track != restored.track_start ||
        view != restored.logical_offset || block_size != restored.block_size ||
        kind != (uint32_t)restored.kind || read_only != (uint32_t)restored.read_only) {
        media_mismatch(s);
        return;
    }
    uint32_t length = (uint32_t)strlen(disk->path);
    U32(length);
    char name[sizeof disk->path];
    if (length >= sizeof name) { s->failed = 1; return; }
    if (!s->reading) {
        bytes(s, disk->path, length);
        optical_layout_state(s, disk);
        return;
    }
    bytes(s, name, length);
    if (s->failed) return;
    name[length] = 0;
    if (memchr(name, 0, length)) { s->failed = 1; return; }
    if (strcmp(name, disk->path)) media_mismatch(s);
    if (!s->failed) optical_layout_state(s, &restored);
    if (!s->failed) *disk = restored;
}

static void disk_state(stream *s, machine *m)
{
    for (unsigned i = 0; i < 2; ++i) {
        ide_dev *d = &m->ide[i];
        U8(d->error); U8(d->count); RAW(d->lba); I32(d->lba_written);
        U8(d->drive); U8(d->status); U8(d->cmd); U32(d->lba_addr); I32(d->remaining);
        bytes(s, d->buf, IDE_SECTOR_BYTES);
        U32(d->buf_len); U32(d->buf_pos); I32(d->irq_pending);
        U8(d->devctl); I32(d->slowide);
        U8(d->multiple_sectors);
        const unsigned max_bytes = d->multiple_sectors ? d->multiple_sectors * IDE_SECTOR_BYTES : IDE_SECTOR_BYTES;
        if (d->multiple_sectors > IDE_MAX_MULTIPLE ||
            (d->multiple_sectors & (d->multiple_sectors - 1)) ||
            d->buf_len > max_bytes || d->buf_pos > d->buf_len || (unsigned)d->remaining > 256) {
            s->failed = 1;
            return;
        }
        if (d->buf_len > IDE_SECTOR_BYTES)
            bytes(s, d->buf + IDE_SECTOR_BYTES, d->buf_len - IDE_SECTOR_BYTES);
    }
    scsi_ctrl *c = &m->scsi.ctrl;
    RAW(c->reg); I32(c->phase); I32(c->lun); I32(c->running); I32(c->wait_reselect);
    I32(c->intfly); I32(c->carry); U32(c->resume_dsp); U8(c->dstat); U8(c->sist0); U8(c->sist1);
    I32(c->sel_id); RAW(c->cdb); U32(c->cdb_len); U32(c->cdb_got);
    RAW(c->data); U32(c->data_len); U32(c->data_pos); U32(c->transfer_lba);
    I32(c->data_out); U8(c->status); RAW(c->sense); U32(c->sense_len); I32(c->irq_pending);
    U8(c->disconnect_pending);
    U8(c->atn);
    U8(c->message_reject_pending);
    if (c->disconnect_pending > 1 ||
        (c->disconnect_pending && (c->phase != 7 || c->sel_id < 0))) s->failed = 1;
    if (c->atn > 1 || c->message_reject_pending > 1 ||
        (c->message_reject_pending && (c->phase != 7 || c->sel_id < 0 || c->disconnect_pending)))
        s->failed = 1;
    int target = -1;
    if (!s->reading && c->transfer_disk) {
        for (unsigned i = 0; i < SCSI_MAX_ID; ++i)
            if (m->scsi.tgt[i].disk == c->transfer_disk) target = (int)i;
        if (target < 0) s->failed = 1;
    }
    I32(target);
    if (target < -1 || target >= SCSI_MAX_ID || c->phase < -1 || c->phase > 7 ||
        c->sel_id < -1 || c->sel_id >= SCSI_MAX_ID || c->cdb_len > sizeof c->cdb ||
        c->cdb_got > sizeof c->cdb || c->data_pos > c->data_len ||
        c->sense_len > sizeof c->sense || c->executing) { s->failed = 1; return; }
    bebox_disk *transfer = target < 0 ? NULL : m->scsi.tgt[target].disk;
    const uint32_t internal_limit = c->data_out && c->cdb[0] == 0x55 ? UINT16_MAX : sizeof c->data;
    if ((target < 0 && c->data_len > internal_limit) ||
        (target >= 0 && (!transfer || !transfer->fh || transfer->block_size == 0 ||
                         transfer->block_size > sizeof c->data)) ||
        (target >= 0 && c->data_out && !scsi_disk_write_valid(c, transfer))) {
        s->failed = 1;
        return;
    }
    if (s->reading) c->transfer_disk = transfer;
    uint8_t staged = c->write_buffer != NULL;
    U8(staged);
    const int write_phase = c->phase == 0 || c->phase == 6 || c->phase == 2 || c->message_reject_pending;
    if (staged > 1 || (staged && (!write_phase || c->status || target != c->sel_id ||
                                 c->data_pos >= c->data_len))) {
        s->failed = 1;
        return;
    }
    if (staged) {
        if (s->reading && scsi_stage_disk_write(c) != 0) { s->failed = 1; return; }
        bytes(s, c->write_buffer, c->data_pos);
    }
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i) {
        scsi_target *t = &m->scsi.tgt[i];
        I32(t->media_changed);
        U8(t->sense.key);
        U8(t->sense.asc);
        U8(t->sense.ascq);
    }
    fdc_dev *f = &m->fdc;
    U8(f->dor); U8(f->dcr); U8(f->tdr); RAW(f->in_buf); U32(f->in_len);
    RAW(f->out_buf); U32(f->out_len); U32(f->out_pos); I32(f->irq_pending);
    U32(f->irq_delay); U32(f->reset_sense);
    RAW(f->cylinder);
    U8(f->sense_status);
    U8(f->disk_changed); U8(f->dma_pending); U8(f->non_dma);
    if (f->disk_changed > 1 || f->dma_pending > 1 || f->non_dma > 1 ||
        (f->dma_pending && (!f->disk || f->in_len != 9 || f->out_len))) s->failed = 1;
    if (f->in_len > sizeof f->in_buf || f->out_len > sizeof f->out_buf || f->out_pos > f->out_len ||
        f->reset_sense > 4) s->failed = 1;
}

static void machine_state(stream *s, machine *m)
{
    for (unsigned i = 0; i < 2; ++i) media_state(s, m->ide[i].disk, 0);
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i) {
        scsi_target *target = &m->scsi.tgt[i];
        media_state(s, target->media_present ? target->disk : NULL, 1);
    }
    media_state(s, &m->floppy_media, 0);
    if (s->failed) return;
    U64(m->run_clocks); U32(m->slice_clocks); I32(m->cpu1_started);
    U32(m->ide_selected); U32(m->dev_disable); U32(m->video_tick_clocks);
    I32(m->bus.rom_present); U32(m->irq.lines); U32(m->irq.smi_bits);
    if (m->run_clocks > UINT64_MAX / 1000 || m->slice_clocks > INT_MAX ||
        m->ide_selected > 1 || m->video_tick_clocks >= 1000 ||
        (m->dev_disable & ~MACH_DEV_ALL)) { s->failed = 1; return; }
    for (unsigned i = 0; i < 2; ++i) {
        U32(m->irq.imask[i]); I32(m->irq.smi[i]); I32(m->irq.doorbell[i]);
        I32(m->ide_irq_level[i]); I32(m->kbc_irq_level[i]);
        if (s->reading) m->irq.pending[i] = (m->irq.imask[i] & m->irq.lines) != 0;
    }
    I32(m->fdc_irq_level); I32(m->scsi_irq_level); I32(m->codec_irq_level);
    cpu_state(s, &m->cpu, m->clock_hz); cpu_state(s, &m->cpu1, m->clock_hz);
    sparse(s, m->bus.ram, m->bus.ram_size); sparse(s, m->bus.rom, BEBUS_ROM_SIZE);
    uint32_t windows = (uint32_t)m->devwin_count;
    U32(windows);
    if (windows != (uint32_t)m->devwin_count) { s->failed = 1; return; }
    for (uint32_t i = 0; i < windows && !s->failed; ++i) {
        mach_devwin_s *win = &m->devwin[i];
        uint32_t base = win->base, size = win->size, span = win->span;
        U32(base); U32(size); U32(span);
        if (base != win->base || size != win->size || span > win->size) {
            s->failed = 1; return;
        }
        win->span = span;
        sparse(s, win->mem, size);
    }
    pci_state(s, m); timer_state(s, m); input_state(s, m);
    codec_state(s, m); disk_state(s, m); network_state(s, &m->ne2000);
    video_state(s, m);
    U8(m->panel_leds);
    gameport_dev *port = &m->gameport;
    U8(m->gameport_enabled);
    U32(port->clocks_remaining); U16(port->mux); U16(port->result);
    U8(port->control); U8(port->done);
    if (m->gameport_enabled > 1 || port->done > 1 || port->result > 4095 ||
        port->clocks_remaining > 2000) s->failed = 1;
    block_tag(s, "EndState");
}

int native_state_load_result(FILE *file, machine *m, const native_state_info *info)
{
    if (info->s3 != m->s3_enabled) return -1;
    stream io = {.file = file, .reading = 1};
    machine_state(&io, m);
    if (!io.failed && (fgetc(file) != EOF || ferror(file))) io.failed = 1;
    if (io.media_mismatch) return NATIVE_LOAD_MEDIA_MISMATCH;
    return io.failed ? NATIVE_LOAD_INVALID : 0;
}

int native_state_load(FILE *file, machine *m, const native_state_info *info)
{
    return native_state_load_result(file, m, info) == 0 ? 0 : -1;
}

int native_state_save(const char *path, machine *m)
{
    char temporary[4096];
    int length = snprintf(temporary, sizeof temporary, "%s.XXXXXX", path);
    if (length < 0 || (size_t)length >= sizeof temporary) { errno = ENAMETOOLONG; return -1; }
    int fd = mkstemp(temporary);
    if (fd < 0) return -1;
    FILE *file = fdopen(fd, "wb");
    if (!file) { close(fd); unlink(temporary); return -1; }
    stream io = {.file = file};
    native_state_info info = {.ram_mb = m->ram_mb, .clock_hz = m->clock_hz,
                              .tmu_count = m->voodoo_tmu_count, .bbvideo = m->bbvideo.present,
                              .net = m->ne2000.present, .s3 = m->s3_enabled};
    if (m->floppy_media.fh)
        snprintf(info.floppy, sizeof info.floppy, "%s", m->floppy_media.path);
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i) {
        const scsi_target *target = &m->scsi.tgt[i];
        if (!target->present || !target->disk || target->disk->kind != BEBOX_MEDIA_CDROM)
            continue;
        info.cd[i].block_size = (uint16_t)target->disk->block_size;
        if (!target->media_present) info.cd[i].mode = NATIVE_CD_EJECTED;
        else if (*target->replacement_cd) {
            info.cd[i].mode = NATIVE_CD_REPLACED;
            snprintf(info.cd[i].path, sizeof info.cd[i].path, "%s", target->replacement_cd);
        }
    }
    config(&io, &info);
    machine_state(&io, m);
    if (fflush(file) != 0 || fsync(fd) != 0) io.failed = 1;
    if (fclose(file) != 0) io.failed = 1;
    if (!io.failed) {
        char parent[sizeof temporary] = ".";
        const char *slash = strrchr(path, '/');
        if (slash) {
            const size_t length = slash == path ? 1 : (size_t)(slash - path);
            memcpy(parent, path, length);
            parent[length] = 0;
        }
        const int parent_fd = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (parent_fd >= 0) {
            const int published = rename(temporary, path) == 0;
            const int synced = published && fsync(parent_fd) == 0;
            close(parent_fd);
            if (published)
                return synced ? NATIVE_SAVE_OK : NATIVE_SAVE_DIRECTORY_UNSYNCED;
        }
    }
    unlink(temporary);
    return NATIVE_SAVE_FAILED;
}
