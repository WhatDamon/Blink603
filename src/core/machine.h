/* BeBox machine state. Guest ISA I/O starts at 0x80000000 and the PCI
 * configuration aperture starts at 0xc0000000. */

#ifndef BEBOX_MACHINE_H
#define BEBOX_MACHINE_H

#include <stdint.h>

#include "cpu/ppc.h"
#include "core/bus.h"
#include "core/pic.h"
#include "core/pit.h"

/* Interprocessor mailbox. The guest writes offset 0x3f0 to wake the
 * other CPU. */
#define MACH_MB_BASE      0x7ffff000u
#define MACH_MB_END       0x7ffff800u
#define MACH_MB_CPU0_IMASK 0x000000f0u
#define MACH_MB_CPU1_IMASK 0x000001f0u
#define MACH_MB_WAKEUP     0x000003f0u
#define MACH_MB_CPU1_RESET 0x000004f0u

#define MACH_PIT_HZ 1193182u
#include "core/irq.h"
#include "core/dma.h"
#include "core/fdc.h"
#include "core/gameport.h"
#include "core/rtc.h"
#include "core/pci.h"
#include "core/s3.h"
#include "core/scsi.h"
#include "core/ide.h"
#include "core/cs4231.h"
#include "core/kbc.h"
#include "core/vga.h"
#include "core/voodoo.h"
#include "core/bbvideo.h"
#include "core/uart.h"
#include "core/ne2000.h"

#define MACH_IO_BASE  0x80000000u
#define MACH_IO_SIZE  0x00010000u

/* One CPU clock per interpreted instruction. */
#define MACH_TB_PER_INSN 1u

typedef struct {
    uint64_t io_reads;
    uint64_t io_writes;
    uint64_t io_unmapped_reads;
    uint64_t io_unmapped_writes;

    uint16_t last_port;
    uint8_t  last_value;
    uint32_t last_pc;
    int      last_was_write;
} mach_io_stats;

typedef struct mach_devwin_s {
    uint32_t base;
    uint32_t size;
    uint32_t span;      /* Address span, which can exceed the backing buffer. */
    uint8_t *mem;
} mach_devwin_s;

typedef struct {
    bebus     bus;
    bebox_disk_reuse *startup_media; /* Borrowed during a hardware settings trial. */
    ppc_state cpu;

    /* Both PowerPC 603 CPUs enter the kernel during SMP startup. */
    ppc_state cpu1;
    int       cpu_count;
    int       cur_cpu;        /* Active CPU for guest I/O and diagnostics. */
    int       cpu1_started;   /* CPU 1 has been released by the mailbox. */
    voodoo_state voodoo;
    unsigned voodoo_slot;
    unsigned video_tick_clocks;
    unsigned video_slice_clocks; /* CPU-local offset during a sliced step. */
    unsigned clock_hz;
    unsigned voodoo_tmu_count; /* 0 when the PCI function is absent */
    int      pci_table_funcs;  /* Number of 120-byte HLE PCI records */

    /* Per-CPU slice budget in clocks. Zero selects single-instruction stepping. */
    uint32_t  slice_clocks;
    int       disable_ide_shortcut; /* Host policy, independent of the saved scheduler. */

    /* Host input hook called from the guest-clock service loop. */
    void    (*poll_input)(void *m);
    uint32_t dump_pc;
    uint32_t hook_pc, hook_value;
    unsigned hook_register;
    int hook_enabled;
    int tracing;
    uint64_t hold_f1_clocks;
    void    (*dump_instruction)(void *m, unsigned cpu);
    uint64_t run_clocks;
    uint64_t idle_batch_clocks; /* CPU0 clocks advanced without interpreting idle branches. */

    /* Optional periodic guest-clock consumer, independent of video/input. */
    void    (*audio_tick)(void *m, uint64_t recording_clocks);
    unsigned audio_tick_hz;
    uint64_t audio_session_clocks;

    /* Optional host frame presentation hook, independent of input. */
    void    (*present_frame)(void *m);

    /* Optional host hook to exchange frames with the NE2000 backend. */
    void    (*net_pump)(void *m);

    pic_pair  pic;
    pit_dev   pit;
    irq_ctrl  irq;

    unsigned ide_selected;   /* Drive selected on the shared ATA channel. */
    ide_dev   ide[2];      /* ATA master and slave. */
    bebox_disk ide_media[2];
    dma_pair   dma;
    fdc_dev    fdc;
    gameport_dev gameport;
    uint8_t    gameport_enabled;
    uint8_t    panel_leds;       /* ISA 0xc00, CPU 0 in the high nibble. */
    uint8_t    panel_leds_written;
    struct {
        uint64_t clocks, total[2], idle[2];
        uint8_t levels;
    } panel_activity;
    rtc_dev    rtc;
    ne2000_dev ne2000;
    uint32_t net_io_base;        /* Derived from the enabled NE2000 PCI BAR. */
    int        kbc_irq_level[2];
    kbc_dev    kbc;
    int        codec_irq_level;
    cs4231_dev cs4231;

    /* A set bit disables the device's port claims. BEBOX_NODEV controls this mask. */
    uint32_t dev_disable;
    pci_bus    pci;
    scsi_bus   scsi;
    bebox_disk scsi_media[SCSI_MAX_ID];
    bebox_disk floppy_media;
    int        scsi_irq_level;   /* PCI interrupt line 21 */

    int        fdc_irq_level;    /* Previous FDC IRQ6 level for edge tracking. */
    /* Previous IDE interrupt levels for edge tracking. */
    int        ide_irq_level[2];

    vga_dev   vga;
    s3_dev    s3;
    int       s3_enabled;

    /* Optional bbvideo accelerator. Cirrus is the default. */
    bbvideo_dev bbvideo;
    unsigned bbvideo_slot;

    /* UART slots 0-3 use ports 0x3f8, 0x2f8, 0x388, and 0x380. */
    uart_dev uart[4];

    mach_io_stats io_stats;

    /* HLE kernel entry and TOC for the startup log. */
    uint32_t  hle_entry;
    uint32_t  hle_toc;
    struct {
        uint32_t kernel_data, kernel_resident, kernel_entry_ptr, code_size, data_size;
        uint32_t bfs_code, bfs_data, bfs_resident, heap;
    } hle_layout;
    int       hle_bfs_loaded;

    /* Back device apertures separately so the guest can read and write its
     * allocation bitmaps there. */
    mach_devwin_s *devwin;
    int                   devwin_count;

    unsigned  ram_mb;
    int       verbose;

    int       stop;
    int       restart_requested;
    unsigned  kbc_reset_count;

    /* Fractional PIT input tick, with clock_hz as the denominator. */
    uint32_t  pit_phase;

    /* Delivered decrementer interrupts per CPU. */
    uint64_t  dec_irqs[2];

    /* First unimplemented instruction on CPU 1, for diagnostics. */
    uint32_t  cpu1_illegal_pc;
    uint64_t  cpu1_illegal;
    int       stop_on_cpu1_fault;

    /* Consecutive CPU1 steps at the same PC, including batched idle. */
    uint32_t  cpu1_spin_pc;
    uint64_t  cpu1_spin_steps;

    uint64_t  max_insns;
} machine;

/* Allocate machine state and normalize the RAM size. Pass NULL for a
 * ROM-less HLE boot. Return 0 on success. */
/* Bits corresponding to names in BEBOX_NODEV. */
#define MACH_DEV_FDC     0x00000001u
#define MACH_DEV_RTC     0x00000002u
#define MACH_DEV_KBC     0x00000004u
#define MACH_DEV_UART    0x00000008u
#define MACH_DEV_DMA     0x00000010u
#define MACH_DEV_PIC     0x00000020u
#define MACH_DEV_PIT     0x00000040u
#define MACH_DEV_VGA     0x00000080u
#define MACH_DEV_IDE     0x00000100u
#define MACH_DEV_SCSI    0x00000200u
#define MACH_DEV_CS4231  0x00000400u
#define MACH_DEV_NE2000  0x00000800u
#define MACH_DEV_ALL     0x00000fffu

void machine_pci_sync_devices(machine *m);

int  machine_init(machine *m, unsigned ram_mb, const void *rom, size_t rom_len);
/* Select the processor version and clock for both CPUs before starting the machine. */
void machine_set_cpu_model(machine *m, int cpu_603e);

enum { MACHINE_MEDIA_IN_USE = -2, MACHINE_IDE_TOO_LARGE = -3 };

/* Attach IDE media at index 0 (master) or 1 (slave). Pass NULL to detach. */
int  machine_attach_ide(machine *m, int idx, const char *path);
int  machine_attach_floppy(machine *m, const char *path);
void machine_set_floppy_media(machine *m, bebox_disk *media);

/* Expose a CD image as the read-only IDE master. cd_offset counts
 * 512-byte sectors. */
int  machine_attach_ide_cd(machine *m, int idx, const char *path,
                           uint64_t cd_offset);
/* Enable NE2000 after machine_init and before machine_pci_boot_init. */
int  machine_enable_net(machine *m);

/* Enable bbvideo after machine_init. Return -1 if VRAM allocation fails. */
int  machine_enable_bbvideo(machine *m);
int  machine_enable_s3(machine *m);

/* Register the Voodoo PCI function for HLE. */
int machine_enable_voodoo(machine *m, unsigned tmu_count);

#define BEBOX_EMPTY_SCSI_CD "empty-cd"
int  machine_attach_scsi(machine *m, int id, const char *path);
/* Change the disc in an existing optical target. NULL ejects the disc. */
int  machine_change_scsi_cd(machine *m, int id, const char *path);
int  machine_attach_empty_cd(machine *m, int id, unsigned block_size);

typedef struct {
    bebox_disk disk[SCSI_MAX_ID];
    scsi_target target[SCSI_MAX_ID];
} machine_scsi_media;

/* Move mounted media out of a stopped machine, then into reset hardware. */
void machine_detach_scsi_media(machine *m, machine_scsi_media *media);
void machine_reattach_scsi_media(machine *m, machine_scsi_media *media);
void machine_close_scsi_media(machine_scsi_media *media);

void machine_reset(machine *m);
/* Sample the host display without changing the guest's LED latch. */
uint8_t machine_sample_panel_leds(machine *m);

void machine_set_entry(machine *m, uint32_t pc);
void machine_install_hle_firmware(machine *m);

/* Run up to max_insns instructions or until stop is set. Return the
 * number of instructions executed. */
uint64_t machine_run(machine *m, uint64_t max_insns);

/* Step one instruction and return the consumed cycles. */
int  machine_step(machine *m);
void machine_uart_set_rx_script(machine *m, unsigned slot, const uint8_t *data, int len);
void machine_uart_poll_host(machine *m);
int machine_receive_network_frame(machine *m, const void *data, size_t length);

/* Give each CPU a budget of clocks, then advance devices. Return the
 * elapsed machine clocks. */
int  machine_step_sliced(machine *m, uint32_t clocks);

void machine_free(machine *m);

/* Emit the register and device dump used by -v. */
void machine_dump_state(machine *m);

int machine_io_write(machine *m, uint16_t port, uint8_t val, uint32_t pc);
int machine_io_read(machine *m, uint16_t port, uint8_t *out, uint32_t pc);

/* Load the HLE kernel. A non-NULL data_image supplies the relocated data
 * section. Return 0 on success. */
int machine_load_kernel(machine *m,
                        const void *pef_data, size_t pef_len,
                        const uint8_t *data_image, uint32_t data_image_len);

/* Guest-resident PEF metadata bases for the HLE boot path. */
#define MACH_PEF_RESIDENT_KERNEL 0x000c7000u
#define MACH_PEF_RESIDENT_BFS    0x000f7000u

/* Record actual load addresses for the section descriptors in the
 * resident PEF container. */
#define MACH_PEF_CODE_ADDR   0x00003100u
#define MACH_PEF_DATA_ADDR   0x00080000u
#define MACH_PEF_LOADER_ADDR 0x000c7090u

/* Keep the BFS load defaults at their captured addresses. The guest
 * uses these descriptors to mark the module's pages as occupied. */
#define MACH_PEF_BFS_CODE_ADDR   0x000ca000u
#define MACH_PEF_BFS_DATA_ADDR   0x000f0000u
#define MACH_PEF_BFS_LOADER_ADDR 0x000f7090u

/* Install the BFS metadata and its directly copyable runtime sections. */
int machine_load_bfs_module(machine *m, const void *pef_data, size_t pef_len);

/* HLE path with import resolution against the original kernel PEF. */
int machine_load_bfs_hle(machine *m, const void *bfs, size_t bfs_len,
                         const void *kernel, size_t kernel_len, const char *data_image);

/* Override the BFS data segment with a relocated memory image. */
int machine_inject_bfs_data(machine *m, const char *path);

/* Install the kernel's resident header, section table and loader bytes. */
int machine_load_kernel_resident(machine *m, const void *pef_data,
                                 size_t pef_len);

/* HLE boot layout. The header at 0x3010 points to a template list rooted
 * in the container at 0x1180000. Each node holds next, name, size, and
 * data fields. The guest uses the list to construct its boot registry. */
#define MACH_BOOT_HDR_BASE    0x00003010u
#define MACH_BOOT_KV_BASE     0x01180000u

/* Run the emulator's HLE PCI configuration writes before kernel entry. */
int machine_pci_boot_init(machine *m);

typedef enum machine_boot_bus {
    MACH_BOOT_SCSI,
    MACH_BOOT_IDE,
} machine_boot_bus;

/* SCSI target (0–6) or primary IDE unit (0 = master, 1 = slave). */
int machine_build_boot_params(machine *m, machine_boot_bus bus, unsigned unit);
int machine_build_boot_params_at(machine *m, machine_boot_bus bus, unsigned unit,
                                 uint64_t offset, uint64_t size, unsigned partition_id);

#endif /* BEBOX_MACHINE_H */
