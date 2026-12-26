#include "platform/plat.h"
#include "platform/hobbit_run.h"
#include "platform/host_ui.h"
#include "platform/guest_bridge.h"
#if defined(__APPLE__) && defined(BEBOX_HAVE_SDL3)
#include "platform/app_menu_macos.h"
#endif
#include "platform/net_nat.h"
#include "platform/serial_backend.h"
#include "platform/input_joystick.h"
#include "platform/wav.h"
#include "config/bebox_cfg.h"
#include "config/instances.h"
#include "config/guest_tools.h"
#include "core/machine.h"
#include "core/native_state.h"
#include "core/share.h"
#include "cpu/ppc_disasm.h"
#include "disk/bfs.h"
#include "disk/cdscan.h"
#include "disk/disk.h"
#include "disk/export.h"
#include "blink603_version.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

enum { DEFAULT_SLICE_CLOCKS = 1000 };

typedef struct {
    int   ram_mb;
    int   cpu_603e;
    int   hobbit;
    int   volume;
    const char *wav;
    int   headless, noui, nosplash, nosound, fast, noresume;
    const char *resume_path;
    int suspend, stoponpanic;
    int   verbose;
    int   slice_clocks;    /* CPU clocks per turn. Zero selects instruction stepping. */
    int   slice_explicit;
    int   voodoo, voodoo1tmu, bbvideo, s3, net, nat;
    const char *netforward, *joystick;
    int   slowide;
    const char *tap;
    double seconds;         /* -1: interactive/default, 0: initialize only */
    double hold_f1;
    const char *log;       /* -log <file> */
    const char *romdir;    /* -rom <dir> */
    const char *romdump;   /* -romdump <file> */
    const char *bootmain;  /* Explicit main image for split firmware. */
    const char *hle_kernel; /* -hlekernel <file> */
    const char *hobbit_kernel;
    const char *hle_data;   /* -hledata <file> */
    const char *serial;
    const char *serial_port[4];
    const char *bfs_module; /* BFS add-on PEF container. */
    const char *bfs_data;   /* Unpacked data section of the BFS add-on. */
    const char *bfsls;
    const char *cdscan;
    const char *cdextract, *cdextract_output;
    uint32_t cdextract_first, cdextract_count;
    const char *bfsls_path; /* NULL selects the volume root. */
    const char *bfsget[3];
    int         n_bfsget;
    int         hle_boot;
    const char *share;     /* -share <dir> */
    int         sharefree;
    const char *hd[2];     /* -hd0 -hd1 */
    const char *scsi[7];   /* -scsi0..-scsi6 */
    const char *floppy;
    const char *cdide;
    int         cdoffset;   /* Starting 512-byte sector for -cdide, parsed as int. */

    const char *shot;
    const char *dumpram;
    const char *dumpat;
    const char *hook;
    const char *romtrace;
    const char *tracepc;
    const char *tracelimit;
    int trace;
} bebox_options;

static void usage(void)
{
    printf("Blink603 emulator " BLINK603_VERSION "\n");
    printf("usage: blink603 [options]\n");
    printf("  --version        print the build version\n");
    printf("  -config <file>   settings file (default: bebox.cfg)\n");
    printf("  -manager         open the Blink603 instance manager (default without arguments)\n");
    printf("  -local           start or set up the machine in the current directory\n");
    printf("  -instance <dir>  start an existing managed instance\n");
    printf("  -noconfig        no settings file\n");
    printf("  -no<option>      turn off a boolean setting (-nofast, -nonet...)\n");
    printf("  -ram <mb>        RAM in MB, 16 to 256 in steps of 16 (default 32)\n");
    printf("  -603e            BeBox Dual603e-133 instead of Dual603-66\n");
    printf("  -hobbit          use the dual AT&T 92010 Hobbit prototype\n");
    printf("  -hobbit-kernel <elf>  override the Hobbit boot volume's /system/kernel\n");
    printf("  -hd0/-hd1 <img>  IDE master/slave disk image\n");
    printf("  -scsi<n> <img>   disk image on SCSI ID n (0-6)\n");
    printf("  -floppy <img>    attach a raw floppy image to drive 0\n");
    printf("  -cdide <img>     CD image seen as a read-only IDE master disk\n");
    printf("  -cdscan <img>    scan optical media for BeOS volumes and boot ROMs\n");
    printf("  -cdextract <img> <sector> <count> <file>  copy raw 512-byte CD sectors\n");
    printf("  -cdoffset <n>    with -cdide: 512 byte sector of the CD seen"
           " as sector 0\n");
    printf("  -rom <dir>       directory with bootnub.rom and bootmain.rom\n");
    printf("  -bootmain <file> use a different main image with -rom\n");
    printf("  -romdump <f>     ROM dump of a real BeBox\n");
    printf("  -hlekernel <f>   PEF kernel_joe to boot without ROM (-hle)\n");
    printf("  -hledata <f>     override relocated kernel data for -hle or -hlekernel\n");
    printf("  -hle             boot BeOS from the disks without a ROM\n");
    printf("  -share <dir>     host directory exposed to BeOS as a writable FAT16 IDE slave\n");
    printf("  -sharefree <MB>  free space on that disk (default 256)\n");
    printf("  -voodoo          enable the 3dfx Voodoo (two TMUs)\n");
    printf("  -voodoo1tmu      select the single-TMU Voodoo configuration\n");
    printf("  -slowide         disable the IDE PIO shortcut\n");
    printf("  -slice <clocks>  clocks per CPU turn (default %d, 0 for instruction stepping)\n",
           DEFAULT_SLICE_CLOCKS);
    printf("  -bbvideo         emulate the bbvideo 2D accelerator\n");
    printf("  -s3              use the S3 Vision864 display adapter with external firmware\n");
    printf("  -net              enable the NE2000 network card (DP8390)\n");
    printf("  -nat              enable user-mode NAT and DHCP (libslirp)\n");
    printf("  -netforward <rules>  NAT rules, e.g. tcp:2323:23\n");
    printf("  -serial1..-serial4 <backend>  configure an independent serial backend\n");
    printf("  -joystick <slots>  map SDL device indices, e.g. 0,1,-,-\n");
    printf("  -tap <name>       Linux TAP name or UDP port/IPv4:port (implies -net)\n");
    printf("  -headless        no window\n");
    printf("  -noui            window without toolbar and status bar\n");
    printf("  -suspend         save the native machine to bebox.sav at exit\n");
    printf("  -resume <file>   resume a native save (uses configured media)\n");
    printf("  -noresume        skip automatic or explicit resume\n");
    printf("  -stoponpanic     stop when a serial port reports a kernel panic\n");
    printf("  -nosplash        no welcome box\n");
    printf("  -fast            do not limit the emulation to real time\n");
    printf("  -nosound         no sound output\n");
    printf("  -volume <n>      sound volume in percent (default 100)\n");
    printf("  -wav <file>      record the sound to a 16-bit stereo WAV\n");
    printf("  -log <file>      log file (default: stderr)\n");
    printf("  -shot <file>     write a screenshot (PPM) at exit\n");
    printf("  -dumpram <file>  write the RAM at exit\n");
    printf("  -dumpat <pc,file> write RAM and registers at a hexadecimal guest PC\n");
    printf("  -trace          print instructions and registers before execution\n");
    printf("  -tracepc <hex>   start tracing at a guest PC\n");
    printf("  -hook pc,rN,v    set a guest register on each visit to a PC (pc and v in hex)\n");
    printf("  -romtrace <file> trace firmware entry, exit and external ROM accesses\n");
    printf("  -tracelimit <n>  limit instruction trace output\n");
    printf("  -seconds <n>     run for n emulated seconds then quit\n");
    printf("  -holdf1 <s>      hold F1 for s emulated seconds at startup\n");
    printf("  -v               verbose device logging\n");
    printf("  -bfsls <image> [path]\n");
    printf("                   list a directory of the BFS volume of a disk\n");
    printf("  -bfsget <image> <path> <file>\n");
    printf("                   copy a file out of it (\"vol:1/path\": 2nd volume)\n");
    printf("  -h               this help\n");
}

static int parse_int(const char *option, const char *text, int minimum, int maximum, int *result)
{
    char *end;
    errno = 0;
    const long value = strtol(text, &end, 0);
    if (errno || end == text || *end || value < minimum || value > maximum) {
        fprintf(stderr, "bebox: invalid integer for %s (expected %d to %d)\n",
                option, minimum, maximum);
        return -1;
    }
    *result = (int)value;
    return 0;
}

static int parse_sector_number(const char *text, uint32_t *number)
{
    char *end;
    errno = 0;
    const unsigned long value = strtoul(text, &end, 0);
    if (*text < '0' || *text > '9' || *end || errno || value > UINT32_MAX) return -1;
    *number = (uint32_t)value;
    return 0;
}

static int parse_register_hook(const char *text, uint32_t *pc, unsigned *reg, uint32_t *value)
{
    char *end;
    errno = 0;
    if (strspn(text, "0123456789abcdefABCDEF") == 0) return -1;
    const unsigned long address = strtoul(text, &end, 16);
    if (errno || address > UINT32_MAX || (address & 3) || *end != ',' || end[1] != 'r')
        return -1;
    text = end + 2;
    if (*text < '0' || *text > '9') return -1;
    const unsigned long number = strtoul(text, &end, 10);
    if (errno || number >= 32 || *end != ',') return -1;
    text = end + 1;
    if (strspn(text, "0123456789abcdefABCDEF") == 0) return -1;
    const unsigned long replacement = strtoul(text, &end, 16);
    if (errno || replacement > UINT32_MAX || *end) return -1;
    *pc = (uint32_t)address;
    *reg = (unsigned)number;
    *value = (uint32_t)replacement;
    return 0;
}

static int parse_args(int argc, char **argv, bebox_options *o, const bebox_cfg *cfg)
{
    memset(o, 0, sizeof(*o));
    o->slice_clocks = DEFAULT_SLICE_CLOCKS;
    o->seconds = cfg->seconds;
    o->headless = cfg->headless;
    o->ram_mb   = cfg->ram_mb;
    o->volume   = cfg->volume;
    if (cfg->wav[0]) o->wav = cfg->wav;
    o->cpu_603e = cfg->cpu_603e;
    o->hobbit = cfg->hobbit;
    o->hobbit_kernel = cfg->hobbit_kernel[0] ? cfg->hobbit_kernel : NULL;
    o->stoponpanic = cfg->stoponpanic;
    o->slowide     = cfg->slowide;
    o->voodoo      = cfg->voodoo;
    o->voodoo1tmu  = cfg->voodoo1tmu;
    o->hle_boot    = cfg->hle;
    o->bbvideo = cfg->bbvideo;
    o->s3 = cfg->s3;
    o->nosound = cfg->nosound;
    o->fast = cfg->fast;
    o->noui = cfg->noui;
    o->nosplash = cfg->nosplash;
    o->log = cfg->log[0] ? cfg->log : NULL;
    if (cfg->shot[0]) o->shot = cfg->shot;
    if (cfg->dumpram[0]) o->dumpram = cfg->dumpram;
    if (cfg->serial[0]) o->serial = cfg->serial;
    for (unsigned i = 0; i < 4; ++i)
        if (cfg->serial_port[i][0]) o->serial_port[i] = cfg->serial_port[i];
    o->share = cfg->share[0] ? cfg->share : NULL;
    o->sharefree = cfg->sharefree;
    o->cdide = cfg->cdide[0] ? cfg->cdide : NULL;
    o->floppy = cfg->floppy[0] ? cfg->floppy : NULL;
    o->cdoffset = cfg->cdoffset;
    o->tap = cfg->tap[0] ? cfg->tap : NULL;
    o->net = cfg->net;
    o->nat = cfg->nat;
    o->netforward = cfg->netforward[0] ? cfg->netforward : NULL;
    o->joystick = cfg->joystick[0] ? cfg->joystick : NULL;
    o->romdir = cfg->rom[0] ? cfg->rom : NULL;
    o->romdump = cfg->romdump[0] ? cfg->romdump : NULL;
    for (unsigned i = 0; i < 2; i++)
        if (cfg->hd[i][0]) o->hd[i] = cfg->hd[i];
    for (unsigned i = 0; i < 7; i++)
        if (cfg->scsi[i][0]) o->scsi[i] = cfg->scsi[i];

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *next = (i + 1 < argc) ? argv[i + 1] : NULL;
        const char *negative = strncmp(a, "-no", 3) == 0 ? a + 3 : NULL;

#define OPT_FLAG(name, field) \
        if (strcmp(a, name) == 0) { o->field = 1; continue; }
#define OPT_BOOL(name, field) \
        OPT_FLAG("-" name, field) \
        if (negative && strcmp(negative, name) == 0) { o->field = 0; continue; }
#define OPT_STR(name, field) \
        if (strcmp(a, name) == 0 && next) { o->field = next; i++; continue; }
#define OPT_INT(name, field, min, max) \
        if (strcmp(a, name) == 0 && next) { \
            if (parse_int(a, next, min, max, &o->field) != 0) return -1; \
            i++; continue; \
        }

        /* Disk utilities take several operands and never start the guest. */
        if (strcmp(a, "-cdextract") == 0) {
            if (argc - i < 5 || parse_sector_number(argv[i + 2], &o->cdextract_first) != 0 ||
                parse_sector_number(argv[i + 3], &o->cdextract_count) != 0) {
                fprintf(stderr, "bebox: -cdextract expects an image, sector, count and output file\n");
                return -1;
            }
            o->cdextract = argv[i + 1];
            o->cdextract_output = argv[i + 4];
            i += 4;
            continue;
        }
        if (strcmp(a, "-bfsls") == 0) {
            if (!next) return -1;
            o->bfsls = next;
            i++;
            if (i + 1 < argc && argv[i + 1] && argv[i + 1][0] != '-') {
                o->bfsls_path = argv[++i];
            }
            continue;
        }
        if (strcmp(a, "-bfsget") == 0) {
            if (i + 3 >= argc) return -1;
            o->bfsget[0] = argv[++i];
            o->bfsget[1] = argv[++i];
            o->bfsget[2] = argv[++i];
            o->n_bfsget   = 3;
            continue;
        }

        OPT_BOOL("v", verbose)
        if (strcmp(a, "-slice") == 0 && next) {
            if (parse_int(a, next, 0, INT_MAX, &o->slice_clocks) != 0) return -1;
            o->slice_explicit = 1;
            i++;
            continue;
        }
        if (!strcmp(a, "-603e") || !strcmp(a, "-no603e")) {
            o->cpu_603e = !negative;
            o->hobbit = 0;
            continue;
        }
        OPT_BOOL("hobbit", hobbit)
        OPT_BOOL("headless", headless)
        OPT_BOOL("noui", noui)
        OPT_BOOL("nosplash", nosplash)
        OPT_FLAG("-noresume", noresume)
        OPT_STR("-resume", resume_path)
        OPT_FLAG("-suspend", suspend)
        OPT_BOOL("nosound", nosound)
        OPT_BOOL("fast", fast)
        OPT_BOOL("voodoo", voodoo)
        OPT_BOOL("voodoo1tmu", voodoo1tmu)
        OPT_BOOL("slowide", slowide)
        OPT_BOOL("stoponpanic", stoponpanic)
        OPT_BOOL("bbvideo", bbvideo)
        OPT_BOOL("s3", s3)
        OPT_BOOL("net", net)
        if (!strcmp(a, "-nat")) {
            o->nat = 1;
            o->tap = NULL;
            continue;
        }
        if (!strcmp(a, "-nonat")) { o->nat = 0; continue; }
        if (!strcmp(a, "-netforward") && next) {
            o->netforward = next;
            o->nat = 1;
            o->tap = NULL;
            ++i;
            continue;
        }
        OPT_STR("-joystick", joystick)
        /* main has already selected the config file. Consume the options here. */
        if (strcmp(a, "-noconfig") == 0) continue;
        if (strcmp(a, "-config") == 0 && next) {
            i++;
            continue;
        }
        OPT_STR("-log", log)
        OPT_STR("-rom", romdir)
        OPT_STR("-romdump", romdump)
        OPT_STR("-hlekernel", hle_kernel)
        OPT_STR("-hobbit-kernel", hobbit_kernel)
        OPT_STR("-hledata", hle_data)
        OPT_STR("-serial", serial)
        OPT_STR("-bfsmodule", bfs_module)
        OPT_STR("-bfsdata", bfs_data)
        OPT_BOOL("hle", hle_boot)
        OPT_STR("-share", share)
        OPT_INT("-sharefree", sharefree, 0, 2047)
        OPT_STR("-cdide", cdide)
        OPT_STR("-floppy", floppy)
        OPT_STR("-cdscan", cdscan)
        OPT_STR("-bootmain", bootmain)
        OPT_STR("-dumpat", dumpat)
        OPT_STR("-hook", hook)
        OPT_STR("-romtrace", romtrace)
        OPT_BOOL("trace", trace)
        OPT_STR("-tracepc", tracepc)
        OPT_STR("-tracelimit", tracelimit)
        OPT_INT("-cdoffset", cdoffset, 0, INT_MAX)
        OPT_STR("-shot", shot)
        OPT_STR("-dumpram", dumpram)
        if (!strcmp(a, "-tap") && next) {
            o->tap = next;
            o->nat = 0;
            ++i;
            continue;
        }

        OPT_INT("-ram", ram_mb, 1, 256)
        OPT_INT("-volume", volume, 0, 100)
        OPT_STR("-wav", wav)
        if (strcmp(a, "-holdf1") == 0 && next) {
            if (bebox_parse_duration(next, &o->hold_f1) != 0 || o->hold_f1 < 0) {
                fprintf(stderr, "bebox: invalid duration for -holdf1\n");
                return -1;
            }
            i++;
            continue;
        }
        if (strcmp(a, "-seconds") == 0 && next) {
            if (bebox_parse_duration(next, &o->seconds) != 0) {
                fprintf(stderr, "bebox: invalid duration for -seconds\n");
                return -1;
            }
            i++;
            continue;
        }

        if (strncmp(a, "-serial", 7) == 0 && a[7] >= '1' && a[7] <= '4' && !a[8] && next) {
            o->serial_port[a[7] - '1'] = next;
            ++i;
            continue;
        }
        if (strncmp(a, "-hd", 3) == 0 && (a[3] == '0' || a[3] == '1') && !a[4] && next) {
            o->hd[a[3] - '0'] = next;
            i++;
            continue;
        }

        if (strncmp(a, "-scsi", 5) == 0 && a[5] >= '0' && a[5] <= '6' && !a[6] && next) {
            o->scsi[a[5] - '0'] = next;
            i++;
            continue;
        }

        if (strcmp(a, "-h") == 0 || strcmp(a, "-help") == 0 ||
            strcmp(a, "--help") == 0) {
            usage();
            return 1;
        }

        fprintf(stderr, "bebox: unknown option %s\n", a);
        return -1;
    }

#undef OPT_FLAG
#undef OPT_BOOL
#undef OPT_STR
#undef OPT_INT

    /* Use 16 or 32 MiB SIMM configurations up to 256 MiB. */
    if (!o->hobbit) {
        if (o->ram_mb > 256) o->ram_mb = 256;
        if (o->ram_mb < 16)  o->ram_mb = 16;
        o->ram_mb = (o->ram_mb / 16) * 16;
    }
    if (o->nat) {
        o->net = 1;
        o->tap = NULL;
        if (plat_net_nat_validate_forwards(o->netforward ? o->netforward : "") != 0) {
            fprintf(stderr, "blink603: invalid NAT port forwarding rules\n");
            return -1;
        }
    }
    for (unsigned i = 0; i < 4; ++i) {
        const char *spec = o->serial_port[i];
        if (spec && *spec && strcmp(spec, "off") != 0 && plat_serial_validate(spec) != 0) {
            fprintf(stderr, "blink603: invalid backend for serial port %u\n", i + 1);
            return -1;
        }
    }
    if (plat_joystick_validate(o->joystick) != 0) {
        fprintf(stderr, "blink603: invalid joystick mapping\n");
        return -1;
    }

    return 0;
}

/* Connect host input to the guest 8042 without coupling the two layers. */
static int bebox_kbc_sink(void *user, uint8_t scancode)
{
    return kbc_inject((kbc_dev *)user, scancode);
}

static int bebox_mouse_sink(void *user, int dx, int dy, unsigned buttons)
{
    return kbc_mouse(user, dx, dy, buttons);
}

/* Number of rows reserved for host controls. */
static int g_ui_rows;
static struct {
    uint64_t reads, writes, expires;
    host_ui_activity direction;
} g_activity[HOST_ACTIVITY_COUNT];
static char g_screenshot_notice[48];
static uint64_t g_screenshot_expiry;
static int g_paused, g_host_audio_enabled, g_suspend_requested;
static plat_joystick *g_joystick;
static int g_interactive_pacing, g_pacing_active;
static struct {
    char line[160];
    unsigned length, matched;
    int interactive, pending;
} g_panic;
static uint64_t g_host_epoch_ms, g_guest_epoch_clocks, g_input_epoch_clocks;
static uint64_t g_input_prior_clocks;
static _Atomic int g_muted;
static volatile sig_atomic_t g_stop_requested;
static int g_manager_notify_fd = -1;

static void bebox_report_startup(const char *error)
{
    if (g_manager_notify_fd < 0) return;
    char report[BEBOX_MANAGER_REPORT_CAPACITY];
    snprintf(report, sizeof report, "%s", error ? error : "");
    (void)send(g_manager_notify_fd, report, strlen(report) + 1, 0);
    close(g_manager_notify_fd);
    g_manager_notify_fd = -1;
}
static void bebox_stop_signal(int signal_number)
{
    (void)signal_number;
    g_stop_requested = 1;
}

static void bebox_install_stop_handlers(void)
{
    struct sigaction action = {0};
    action.sa_handler = bebox_stop_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
}

static _Atomic int g_audio_volume = 100;
static unsigned g_audio_calls;
static machine *g_audio_machine;
static wav_writer g_wav;
static int g_capture_simulated_audio;
static bebox_live_settings g_live;
static bebox_hardware_settings g_hardware, g_hardware_pending;
static int g_hardware_restart;
static const char *g_live_config;
static int g_live_enabled;
static int g_managed_instance;
enum { GUEST_BRIDGE_UART = 1 };
static guest_bridge g_bridge;
static int g_bridge_available, g_bridge_sync;
static const char *g_bridge_unavailable;
static unsigned g_bridge_kbc_resets;
static int g_clipboard_baseline;
static uint64_t g_clipboard_poll;
static char g_clipboard_seen[GUEST_LINK_TEXT_LIMIT + 1];
static char g_guest_text[GUEST_LINK_TEXT_LIMIT + 1];

static int g_can_suspend;
static int g_power_off_requested, g_power_action;
static share_vol *g_share;
static unsigned g_sharefree;

static void bebox_preserve_share(const share_vol *share)
{
    char path[] = "bebox-share-recovery-XXXXXX.img";
    const int fd = mkstemps(path, 4);
    if (fd >= 0) {
        FILE *file = fdopen(fd, "wb");
        if (file) {
            const int complete = fwrite(share->img, 1, share->img_size, file) == share->img_size &&
                                 fflush(file) == 0 && fsync(fd) == 0;
            const int closed = fclose(file) == 0;
            if (complete && closed) {
                fprintf(stderr, "share: unsynced guest disk saved in %s\n", path);
                return;
            }
        } else {
            close(fd);
        }
        unlink(path);
    }
    fprintf(stderr, "share: could not save the unsynced guest disk\n");
}

static void bebox_close_wav(void)
{
    if (g_wav.fp) wav_close(&g_wav);
}

static void bebox_audio_cb(int16_t *stream, int len)
{
    g_audio_calls++;
    const uint32_t frames = (uint32_t)len / WAV_BLOCK_ALIGN;
    cs4231_fill_s16_stereo(&g_audio_machine->cs4231, stream, frames, PLAT_AUDIO_RATE);
    const int volume = atomic_load_explicit(&g_muted, memory_order_relaxed) ? 0 : g_audio_volume;
    if (volume != 100) {
        for (uint32_t i = 0; i < frames * WAV_CHANNELS; i++)
            stream[i] = (int16_t)(((int32_t)stream[i] * volume) / 100);
    }
    if (g_wav.fp) wav_append(&g_wav, stream, frames);
}

/* The timed recording path consumes 441 PCM frames every 10 ms. */
enum { CAPTURE_HZ = 100, CAPTURE_FRAMES = WAV_RATE / CAPTURE_HZ };

static void bebox_capture_frames(machine *m, uint32_t frames)
{
    int16_t samples[CAPTURE_FRAMES * WAV_CHANNELS];
    if (g_wav.failed) return;
    cs4231_fill_s16_stereo(&m->cs4231, samples, frames, WAV_RATE);
    wav_append(&g_wav, samples, frames);
}

static void bebox_capture_audio(void *user, uint64_t clocks)
{
    machine *m = user;
    const uint64_t target = clocks / m->clock_hz * WAV_RATE +
                            clocks % m->clock_hz * WAV_RATE / m->clock_hz;
    if (target > g_wav.frames && target - g_wav.frames <= CAPTURE_FRAMES)
        bebox_capture_frames(m, (uint32_t)(target - g_wav.frames));
}

static void bebox_present_frame(void *user);
static int bebox_interrupted(void);
static void bebox_reset_pacing(const machine *m);
static void bebox_bridge_service(void);

static void bebox_guest_notice(const char *message)
{
    snprintf(g_screenshot_notice, sizeof g_screenshot_notice, "%s", message);
    g_screenshot_expiry = plat_ticks_ns() + UINT64_C(3000000000);
}

static void bebox_guest_clipboard_toggle(void)
{
    if (!g_bridge_available) return;
    if (bebox_instance_save_clipboard_sync(!g_bridge_sync) != 0) {
        bebox_guest_notice("Could not save clipboard setting");
        return;
    }
    g_bridge_sync = !g_bridge_sync;
    bebox_guest_notice(g_bridge_sync ? "Clipboard sync enabled" : "Clipboard sync disabled");
    bebox_bridge_service();
}

static void bebox_guest_send_text(machine *m)
{
    if (!g_bridge.online || g_bridge.pending || g_paused) return;
    plat_audio_pause(1);
    const int answer = plat_guest_text_dialog(g_guest_text, sizeof g_guest_text, bebox_interrupted);
    plat_audio_pause(g_paused);
    if (answer == 1) {
        if (guest_bridge_send(&g_bridge, g_guest_text, strlen(g_guest_text), 1))
            bebox_guest_notice("Sending text to BeOS...");
        else
            bebox_guest_notice("Could not send text. Draft kept.");
    } else if (answer == 0) {
        g_guest_text[0] = 0;
    } else if (answer == -2) {
        m->stop = 1;
    }
    bebox_reset_pacing(m);
}

static void bebox_guest_shutdown(machine *m)
{
    if (g_bridge.shutdown_request) {
        const int answer = plat_video_offer("Stop Tracking Shutdown",
            "BeOS controls its own shutdown prompts. Blink603 will stop waiting for the progress message.",
            "Stop Tracking", "Cancel", NULL);
        if (answer == 1) guest_bridge_cancel_shutdown(&g_bridge);
        bebox_reset_pacing(m);
        return;
    }
    if (g_paused || !guest_bridge_can_shutdown(&g_bridge)) return;
    plat_audio_pause(1);
    const int answer = plat_video_offer("Shut Down BeOS",
        "BeOS will close its applications. When BeOS says it is safe to turn off the computer, "
        "choose Power Off in Blink603.", "Shut Down", "Cancel", NULL);
    plat_audio_pause(g_paused);
    bebox_reset_pacing(m);
    if (answer == 1 && !guest_bridge_shutdown(&g_bridge))
        bebox_guest_notice("Guest daemon busy. Try again.");
}

static const char *bebox_shutdown_notice(void)
{
    switch (g_bridge.shutdown) {
    case GUEST_SHUTDOWN_IDLE: return NULL;
    case GUEST_SHUTDOWN_REQUESTED: return "Requesting shutdown...";
    case GUEST_SHUTDOWN_ACCEPTED: return "Shutdown requested. Check BeOS for prompts.";
    case GUEST_SHUTDOWN_FINISHING: return "Wait for BeOS to confirm power off";
    case GUEST_SHUTDOWN_REJECTED: return "BeOS could not complete the shutdown request";
    case GUEST_SHUTDOWN_UNCONFIRMED: return "No shutdown confirmation. Check BeOS.";
    }
    return NULL;
}

static void bebox_guest_daemon_status(machine *m)
{
    char message[256];
    if (!g_bridge_available)
        snprintf(message, sizeof message, "%s", g_bridge_unavailable);
    else if (!g_bridge.online)
        snprintf(message, sizeof message, "Guest Daemon is offline. Start it in BeOS using Guest Tools Setup.");
    else if (!g_bridge.version[0])
        snprintf(message, sizeof message, "An older Guest Daemon is connected. Update it from the Guest Tools disc to see its version.");
    else
        snprintf(message, sizeof message, "Guest Daemon %s is connected on serial port 2.", g_bridge.version);
    plat_audio_pause(1);
    (void)plat_video_offer("Guest Daemon Status", message, "OK", NULL, NULL);
    plat_audio_pause(g_paused);
    bebox_reset_pacing(m);
}

static void bebox_capture_screenshot(machine *m, int copy);

static void bebox_set_host_audio(machine *m)
{
    if (!g_live.sound || g_capture_simulated_audio) {
        plat_audio_close();
        g_host_audio_enabled = 0;
    } else if (!g_host_audio_enabled) {
        g_audio_machine = m;
        g_host_audio_enabled = plat_audio_open(bebox_audio_cb) == 0;
        if (!g_host_audio_enabled) fprintf(stderr, "sound: no audio output (open failed)\n");
    }
    plat_audio_pause(g_paused);
}

static int bebox_interrupted(void)
{
    return g_stop_requested != 0;
}

static void bebox_request_exit(machine *m)
{
    if (!g_live_enabled) {
        m->stop = 1;
        return;
    }
    plat_audio_pause(1);
    const int action = plat_video_offer("Close Blink603",
        "Power off or suspend the emulated machine?",
        "Power off", "Cancel",
        g_can_suspend ? "Suspend" : NULL);
    if (action == 1 || action == 2) {
        g_suspend_requested = action == 2;
        m->stop = 1;
    } else {
        plat_audio_pause(g_paused);
        bebox_reset_pacing(m);
    }
}

static int bebox_toggle_fullscreen(void)
{
    if (plat_video_toggle_fullscreen() != 0) {
        fputs("bebox: could not change the display mode\n", stderr);
        return 0;
    }
    printf("bebox: display %s\n", plat_video_is_fullscreen() ? "full screen" : "windowed");
    return 1;
}

static int bebox_host_key(void *user, plat_host_key key)
{
    machine *m = user;
    if (key == PLAT_HOST_CLOSE) {
        bebox_request_exit(m);
        return 1;
    }
    if (key == PLAT_HOST_FULLSCREEN) {
        if (!g_ui_rows) return 0;
        return bebox_toggle_fullscreen();
    }
    if (key == PLAT_HOST_SPEED) {
        g_live.fast = !g_live.fast;
        bebox_reset_pacing(m);
        printf("bebox: speed %s\n", g_live.fast ? "unlimited" : "real time");
        return 1;
    }
    if (!g_share) return 0;

    ide_dev *slave = &m->ide[1];
    bebox_disk *disk = &m->ide_media[1];
    if ((slave->status & (0x80 | IDE_STATUS_DRQ)) != 0 || slave->remaining) {
        fprintf(stderr, "share: the IDE slave is busy. Unmount the share and retry.\n");
        return 1;
    }
    if (disk->memory_changed && share_writeback(g_share, stdout) != 0) {
        fprintf(stderr, "share: could not synchronize the guest changes\n");
        return 1;
    }
    disk->memory_changed = 0;
    share_vol next;
    share_reset(&next);
    bebox_disk new_disk;
    if (share_scan(&next, g_share->dir, g_sharefree) != 0 || share_build(&next) != 0 ||
        bebox_disk_open_writable_memory(&new_disk, next.img_name, next.img, next.img_size) != 0) {
        share_free(&next);
        fprintf(stderr, "share: could not rebuild the shared disk\n");
        return 1;
    }
    bebox_disk_close(disk);
    share_free(g_share);
    *g_share = next;
    new_disk.memory_checkpoint_key = next.checkpoint_key;
    *disk = new_disk;
    ide_attach(slave, disk);
    share_print_summary(g_share, stdout);
    bebox_reset_pacing(m);
    return 1;
}

static unsigned bebox_optical_slots(const machine *m, plat_cd_slot *slots)
{
    unsigned count = 0;
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i) {
        if (m->scsi_media[i].kind != BEBOX_MEDIA_CDROM) continue;
        if (slots) slots[count] = (plat_cd_slot){.id = i,
            .mounted = m->scsi.tgt[i].media_present ? m->scsi_media[i].path : NULL};
        ++count;
    }
    return count;
}

static int bebox_select_disc(void *user, unsigned id, const char *path, char *error, size_t size)
{
    machine *m = user;
    if (m->scsi.ctrl.sel_id == (int)id && m->scsi.ctrl.phase >= 0)
        snprintf(error, size, "The CD drive is busy. Try again after the current read.");
    else if (machine_change_scsi_cd(m, (int)id, path) != 0)
        snprintf(error, size, "Could not open the CD image. Check the ISO or CUE path.");
    else return 0;
    return -1;
}

static int bebox_select_floppy(void *user, unsigned id, const char *path, char *error, size_t size)
{
    (void)id;
    const int attached = machine_attach_floppy(user, path);
    if (attached == 0) return 0;
    snprintf(error, size, "%s", attached == MACHINE_MEDIA_IN_USE
             ? "The floppy image is already in use." : "Could not open a supported raw floppy image.");
    return -1;
}

static void bebox_host_action(void *user, host_ui_action action)
{
    machine *m = user;
    switch (action) {
    case HOST_UI_PAUSE:
        g_paused = !g_paused;
        plat_audio_pause(g_paused);
        break;
    case HOST_UI_MUTE:
        if (g_host_audio_enabled)
            atomic_store_explicit(&g_muted, !atomic_load_explicit(&g_muted, memory_order_relaxed),
                                  memory_order_relaxed);
        break;
    case HOST_UI_SUSPEND:
        g_suspend_requested = 1;
        m->stop = 1;
        break;
    case HOST_UI_SETTINGS:
        if (g_live_enabled) {
            plat_audio_pause(1);
            int result = g_managed_instance && g_live_config
                ? plat_run_session_settings(g_live_config, &g_live, 1, bebox_interrupted)
                : plat_run_live_settings(g_live_config, &g_live, bebox_interrupted);
            if (result == 1) {
                g_audio_volume = g_live.volume;
                bebox_set_host_audio(m);
            } else {
                plat_audio_pause(g_paused);
                if (result == -2) m->stop = 1;
            }
            bebox_reset_pacing(m);
            if (!m->stop) bebox_present_frame(m);
        }
        break;
    case HOST_UI_HARDWARE:
        if (g_live_enabled) {
            plat_audio_pause(1);
            g_hardware_pending = g_hardware;
            const int deferred = g_managed_instance && g_live_config;
            const int result = deferred
                ? plat_run_session_settings(g_live_config, &g_live, 0, bebox_interrupted)
                : plat_run_hardware_settings(&g_hardware_pending, bebox_interrupted);
            if (result == 1 && deferred) {
                g_audio_volume = g_live.volume;
                bebox_set_host_audio(m);
            } else if (result == 1) {
                g_hardware_restart = 1;
                m->restart_requested = 1;
                m->stop = 1;
            } else {
                plat_audio_pause(g_paused);
                if (result == -2) m->stop = 1;
            }
            bebox_reset_pacing(m);
        }
        break;
    case HOST_UI_CD:
    case HOST_UI_INSTALL_GUEST_TOOLS:
        if (g_live_enabled) {
            plat_cd_slot slots[SCSI_MAX_ID];
            const unsigned count = bebox_optical_slots(m, slots);
            plat_audio_pause(1);
            int result = 0;
            if (action == HOST_UI_INSTALL_GUEST_TOOLS)
                result = plat_install_guest_tools(slots, count, g_managed_instance ? "." : NULL,
                                                  bebox_select_disc, m, bebox_interrupted);
            else if (count)
                result = plat_run_cd_picker(slots, count, bebox_select_disc, m, bebox_interrupted, 0);
            else
                plat_video_offer("No SCSI CD drive",
                    g_managed_instance ? "Shut down BeOS, then choose Add CD drive from the instance's menu."
                                       : "Configure an empty SCSI CD drive, for example scsi3 = empty-cd.",
                    "OK", NULL, NULL);
            plat_audio_pause(g_paused);
            if (result == -2) m->stop = 1;
            bebox_reset_pacing(m);
            if (!m->stop) bebox_present_frame(m);
        }
        break;
    case HOST_UI_FLOPPY:
        if (g_live_enabled) {
            const plat_cd_slot slot = {.id = 0, .mounted = m->floppy_media.fh ? m->floppy_media.path : NULL};
            plat_audio_pause(1);
            const int result = plat_run_cd_picker(&slot, 1, bebox_select_floppy, m, bebox_interrupted, 1);
            plat_audio_pause(g_paused);
            if (result == -2) m->stop = 1;
            bebox_reset_pacing(m);
            if (!m->stop) bebox_present_frame(m);
        }
        break;
    case HOST_UI_RESET:
        if (g_live_enabled) {
            plat_audio_pause(1);
            const int confirmed = plat_video_offer("Reset Blink603",
                "Restart the emulated machine?",
                "Reset", "Cancel", NULL);
            if (confirmed == 1) {
                m->restart_requested = 1;
                m->stop = 1;
            } else {
                plat_audio_pause(g_paused);
                bebox_reset_pacing(m);
            }
        }
        break;
    case HOST_UI_CTRL_ALT_DELETE:
        if (g_live_enabled) kbc_ctrl_alt_delete(&m->kbc);
        break;
    case HOST_UI_GUEST_SHUTDOWN:
        bebox_guest_shutdown(m);
        if (!m->stop) bebox_present_frame(m);
        break;
    case HOST_UI_POWER:
        if (g_live_enabled) {
            plat_audio_pause(1);
            if (plat_video_offer("Power off Blink603",
                                 "Power off the emulated machine?",
                                 "Power off", "Cancel",
                                 NULL) == 1) {
                g_power_off_requested = 1;
                m->stop = 1;
            } else {
                plat_audio_pause(g_paused);
                bebox_reset_pacing(m);
            }
        }
        break;
    case HOST_UI_SPEED:
        if (g_live_enabled) {
            bebox_host_key(m, PLAT_HOST_SPEED);
            bebox_present_frame(m);
        }
        break;
    case HOST_UI_GUEST_CLIPBOARD:
        bebox_guest_clipboard_toggle();
        bebox_present_frame(m);
        break;
    case HOST_UI_GUEST_DAEMON_STATUS:
        bebox_guest_daemon_status(m);
        if (!m->stop) bebox_present_frame(m);
        break;
    case HOST_UI_SEND_GUEST_TEXT:
        bebox_guest_send_text(m);
        if (!m->stop) bebox_present_frame(m);
        break;
    case HOST_UI_SCREENSHOT:
    case HOST_UI_COPY_SCREENSHOT:
        if (g_live_enabled || action == HOST_UI_COPY_SCREENSHOT) {
            bebox_capture_screenshot(m, action == HOST_UI_COPY_SCREENSHOT);
            bebox_present_frame(m);
        }
        break;
    case HOST_UI_FULLSCREEN:
        if (bebox_toggle_fullscreen()) bebox_present_frame(m);
        break;
    case HOST_UI_ABOUT:
        plat_audio_pause(1);
        if (plat_video_about(bebox_interrupted) == -2) m->stop = 1;
        plat_audio_pause(g_paused);
        bebox_reset_pacing(m);
        if (!m->stop) bebox_present_frame(m);
        break;
    case HOST_UI_NONE:
    case HOST_UI_MENU:
    case HOST_UI_SCALE_FIT:
    case HOST_UI_SCALE_INTEGER:
    case HOST_UI_SCALE_ORIGINAL:
    case HOST_UI_MACHINE_MENU:
    case HOST_UI_DISPLAY_MENU:
    case HOST_UI_TOOLS_MENU:
    case HOST_UI_MENU_BACK:
    case HOST_UI_ACTION_COUNT:
        break;
    }
}

static void bebox_powered_off_action(void *user, host_ui_action action)
{
    if (action == HOST_UI_POWER) g_power_action = 1;
    if (action == HOST_UI_FULLSCREEN) (void)plat_video_toggle_fullscreen();
    if (action == HOST_UI_ABOUT && plat_video_about(bebox_interrupted) == -2)
        g_power_action = -1;
}

static int bebox_wait_for_power(void)
{
    const plat_video_mode mode = {.width = 640, .height = 480, .bpp = 32, .ui_rows = HOST_UI_ROWS, .ui_top = HOST_UI_TOP};
    if (plat_video_open(&mode) != 0) return 0;
    g_power_action = 0;
    plat_input_set_host_action(NULL, bebox_powered_off_action);
    while (!g_power_action && !g_stop_requested) {
        host_ui_status status = {.powered_off = 1, .fullscreen = plat_video_is_fullscreen()};
        plat_video_present_ui(&status);
        if (plat_input_poll() < 0) break;
        plat_delay(16);
    }
    plat_input_reset();
    return g_power_action == 1 && !g_stop_requested;
}

static void bebox_reset_pacing(const machine *m)
{
    g_host_epoch_ms = plat_ticks_ns() / 1000000u;
    g_guest_epoch_clocks = m->run_clocks;
}

static void bebox_pace(const machine *m)
{
    const int audible = g_host_audio_enabled &&
        !atomic_load_explicit(&g_muted, memory_order_relaxed) && cs4231_output_active(&m->cs4231);
    if (!g_interactive_pacing || m->stop || (g_live.fast && !audible)) {
        g_pacing_active = 0;
        return;
    }
    if (!g_pacing_active) {
        bebox_reset_pacing(m);
        g_pacing_active = 1;
    }
    const uint64_t elapsed_clocks = m->run_clocks - g_guest_epoch_clocks;
    const uint64_t guest_ms = elapsed_clocks / m->clock_hz * 1000 +
                              elapsed_clocks % m->clock_hz * 1000 / m->clock_hz;
    const uint64_t host_ms = plat_ticks_ns() / 1000000u - g_host_epoch_ms;
    /* Interactive execution is paced with a 2 ms tolerance and
     * caps catch-up after a stall to 200 ms. */
    if (guest_ms > host_ms + 2) plat_delay((unsigned)(guest_ms - host_ms));
    else if (host_ms > guest_ms + 200) g_host_epoch_ms += host_ms - guest_ms - 200;
}

static void bebox_show_welcome(const char *config_path)
{
    const plat_video_mode mode = {.width = 640, .height = 480, .bpp = 32,
                                  .ui_rows = HOST_UI_ROWS, .ui_top = HOST_UI_TOP};
    if (plat_video_open(&mode) != 0) return;
    plat_video_present();
    const int answer = plat_video_offer("Welcome to Blink603",
        "Blink603 emulates a PowerPC machine for BeOS R4.5.2.", "Start Blink603", NULL,
        config_path ? "Skip on future starts" : NULL);
    if (answer < 0) {
        fprintf(stderr, "bebox: welcome prompt unavailable\n");
    } else if (answer == 2 && bebox_cfg_disable_welcome(config_path) != 0) {
        fprintf(stderr, "bebox: cannot save welcome preference in %s\n", config_path);
    }
}

/* All UART transmit streams feed the same kernel-panic line matcher. */
static void bebox_serial_panic(void *user, uint8_t byte)
{
    static const char marker[] = "PANIC";
    machine *m = user;
    if (!g_panic.length) {
        if (byte == (uint8_t)marker[g_panic.matched]) g_panic.matched++;
        else g_panic.matched = byte == (uint8_t)marker[0];
        if (g_panic.matched == sizeof marker - 1) {
            memcpy(g_panic.line, marker, sizeof marker);
            g_panic.length = sizeof marker - 1;
            g_panic.matched = 0;
        }
        return;
    }
    if (byte != '\n' && g_panic.length < sizeof g_panic.line - 1) {
        if (byte >= ' ' && byte <= '~') g_panic.line[g_panic.length++] = (char)byte;
        return;
    }
    g_panic.line[g_panic.length] = 0;
    g_panic.length = 0;
    fprintf(stderr, "kernel panic seen on the serial port: %s\n", g_panic.line);
    if (g_panic.interactive) {
        g_panic.pending = 1;
        g_paused = 1;
        plat_audio_pause(1);
    } else {
        m->stop = 1;
    }
}

static void bebox_joystick_sample(void *user, unsigned slot, int16_t x, int16_t y, unsigned buttons)
{
    gameport_set_stick(&((machine *)user)->gameport, slot, x, y, buttons);
}

static void bebox_bridge_service(void)
{
    if (!g_bridge_available) return;
    const uint64_t now = plat_ticks_ns() / UINT64_C(1000000);
    const int focused = g_bridge_sync && !g_paused && plat_guest_clipboard_focused();
    guest_bridge_step(&g_bridge, now, focused);
    if (g_bridge.result && g_bridge.manual) {
        if (g_bridge.result > 0) g_guest_text[0] = 0;
        bebox_guest_notice(g_bridge.result > 0 ? "Text copied to BeOS clipboard" : "Text not delivered. Draft kept.");
    }
    g_bridge.result = 0;
    if (!g_bridge.online || !focused) {
        g_clipboard_baseline = 0;
        return;
    }
    if (!g_clipboard_baseline) {
        plat_guest_clipboard_read(g_clipboard_seen, sizeof g_clipboard_seen);
        g_clipboard_baseline = 1;
        g_clipboard_poll = now + 250;
    }
    if (g_bridge.incoming_length) {
        if (plat_guest_clipboard_write(g_bridge.incoming))
            memcpy(g_clipboard_seen, g_bridge.incoming, g_bridge.incoming_length + 1);
        g_bridge.incoming_length = 0;
    }
    if (now < g_clipboard_poll) return;
    g_clipboard_poll = now + 250;
    char text[GUEST_LINK_TEXT_LIMIT + 1];
    const size_t length = plat_guest_clipboard_read(text, sizeof text);
    if (!guest_link_valid_text((const unsigned char *)text, length)) {
        g_clipboard_seen[0] = 0;
    } else if (strcmp(text, g_clipboard_seen) && guest_bridge_send(&g_bridge, text, length, 0)) {
        memcpy(g_clipboard_seen, text, length + 1);
    }
}

static void bebox_poll_input(void *user)
{
    machine *m = user;
    if (g_bridge_available && g_bridge_kbc_resets != m->kbc_reset_count) {
        guest_bridge_restart(&g_bridge);
        g_bridge_kbc_resets = m->kbc_reset_count;
        g_clipboard_baseline = 0;
    }
    machine_uart_poll_host(m);
    if (g_joystick) plat_joystick_poll(g_joystick, bebox_joystick_sample, m);
    const uint64_t input_clocks = g_input_prior_clocks + m->run_clocks - g_input_epoch_clocks;
    plat_input_script_advance((double)input_clocks / m->clock_hz);
    if (g_stop_requested || plat_input_poll() < 0) m->stop = 1;
    if (!m->stop) bebox_bridge_service();
    if (!g_paused || m->stop) {
        bebox_pace(m);
        return;
    }

    bebox_present_frame(m);
    if (g_panic.pending) {
        g_panic.pending = 0;
        plat_video_offer("Kernel error", g_panic.line, "OK", NULL, NULL);
    }
    while (g_paused && !m->stop) {
        plat_delay(16);
        if (g_stop_requested || plat_input_poll() < 0) m->stop = 1;
        if (!m->stop) {
            bebox_bridge_service();
            bebox_present_frame(m);
        }
    }
    bebox_reset_pacing(m);
}

typedef struct {
    enum { DISPLAY_CIRRUS, DISPLAY_S3, DISPLAY_BBVIDEO, DISPLAY_VOODOO } source;
    unsigned width, height, bpp;
    vga_mode vga;
    bbvideo_mode bbvideo;
} display_mode;

static int current_display(const machine *m, display_mode *mode)
{
    /* Diagnostics can force Cirrus scanout for the screenshot. */
    const int force_vga = getenv("BEBOX_SHOT_VGA") != NULL;
    if (!force_vga && m->voodoo_tmu_count &&
        voodoo_display_mode(&m->voodoo, &mode->width, &mode->height) == 0) {
        mode->source = DISPLAY_VOODOO;
        mode->bpp = 16;
        return 0;
    }
    if (!force_vga && m->bbvideo.present &&
        bbvideo_mode_of(&m->bbvideo, &mode->bbvideo) == 0) {
        mode->source = DISPLAY_BBVIDEO;
        mode->width = mode->bbvideo.width;
        mode->height = mode->bbvideo.height;
        mode->bpp = mode->bbvideo.depth;
        return 0;
    }
    if (!m->vga.vram) return -1;
    if (m->s3_enabled) {
        if (s3_mode_of(&m->s3, &m->vga, &mode->vga) != 0) return -1;
        mode->source = DISPLAY_S3;
    } else {
        if (vga_mode_of(&m->vga, &mode->vga) != 0) return -1;
        mode->source = DISPLAY_CIRRUS;
    }
    mode->width = mode->vga.width;
    mode->height = mode->vga.height;
    mode->bpp = mode->vga.bpp;
    return 0;
}

static int render_display(const machine *m, const display_mode *mode, uint32_t *pixels)
{
    switch (mode->source) {
    case DISPLAY_VOODOO:
        return voodoo_render(&m->voodoo, pixels, mode->width);
    case DISPLAY_BBVIDEO:
        return bbvideo_render(&m->bbvideo, &mode->bbvideo, pixels);
    case DISPLAY_CIRRUS:
        return vga_render(&m->vga, &mode->vga, pixels);
    case DISPLAY_S3:
        return s3_render(&m->s3, &m->vga, &mode->vga, pixels);
    }
    return -1;
}

static void bebox_capture_screenshot(machine *m, int copy)
{
    display_mode mode;
    const char *message = "No guest frame to capture";
    if (current_display(m, &mode) != 0) goto done;
    uint32_t *pixels = malloc((size_t)mode.width * mode.height * sizeof *pixels);
    if (!pixels) { message = "Could not allocate screenshot"; goto done; }
    if (render_display(m, &mode, pixels) != 0) {
        message = "Could not capture screenshot";
    } else if (copy) {
        message = plat_video_copy_screenshot(pixels, mode.width, mode.height) == 0
            ? "Screenshot copied" : "Could not copy screenshot";
    } else {
        message = "Could not save screenshot";
        for (unsigned i = 1; i <= 9999; ++i) {
            char path[24];
            snprintf(path, sizeof path, "bebox_%04u.bmp", i);
            const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
            if (fd < 0) {
                if (errno == EEXIST) continue;
                break;
            }
            FILE *file = fdopen(fd, "wb");
            int ok = 0;
            if (file) {
                ok = plat_video_write_bmp(file, pixels, (int)mode.width, (int)mode.height) == 0;
                if (fclose(file) != 0) ok = 0;
            } else {
                close(fd);
            }
            if (!ok) {
                unlink(path);
            } else {
                snprintf(g_screenshot_notice, sizeof g_screenshot_notice,
                         "Saved %s", path);
                message = g_screenshot_notice;
            }
            break;
        }
    }
    free(pixels);
done:
    if (message != g_screenshot_notice)
        snprintf(g_screenshot_notice, sizeof g_screenshot_notice, "%s", message);
    g_screenshot_expiry = plat_ticks_ns() + UINT64_C(3000000000);
    printf("bebox: %s\n", g_screenshot_notice);
}

static int display_write_ppm(const machine *m, const display_mode *mode, const char *path)
{
    const size_t count = (size_t)mode->width * mode->height;
    uint32_t *pixels = malloc(count * sizeof(*pixels));
    if (!pixels) return -1;
    FILE *file = render_display(m, mode, pixels) == 0 ? fopen(path, "wb") : NULL;
    if (!file) {
        free(pixels);
        return -1;
    }
    int ok = fprintf(file, "P6\n%u %u\n255\n", mode->width, mode->height) >= 0;
    for (size_t i = 0; ok && i < count; i++) {
        const uint8_t rgb[3] = { (uint8_t)(pixels[i] >> 16), (uint8_t)(pixels[i] >> 8),
                                 (uint8_t)pixels[i] };
        ok = fwrite(rgb, 1, sizeof(rgb), file) == sizeof(rgb);
    }
    if (fclose(file) != 0) ok = 0;
    free(pixels);
    return ok ? 0 : -1;
}

/* Capture completed Voodoo swaps even when several occur between host frames. */
static struct {
    const char *path;
    unsigned long first, last, flips;
    unsigned width, height;
    int saved, failed;
} g_flip_shot;

static void bebox_capture_flip(void *user)
{
    if (g_flip_shot.saved || g_flip_shot.failed) return;
    machine *m = user;
    display_mode mode;
    if (current_display(m, &mode) != 0 || mode.source != DISPLAY_VOODOO) {
        g_flip_shot.width = 0;
        return;
    }
    if (mode.width != g_flip_shot.width || mode.height != g_flip_shot.height) {
        g_flip_shot.width = mode.width;
        g_flip_shot.height = mode.height;
        g_flip_shot.flips = 0;
    }
    const unsigned long flip = ++g_flip_shot.flips;
    if (flip < g_flip_shot.first) return;
    const char *path = g_flip_shot.path;
    char numbered_path[4096];
    if (g_flip_shot.first != g_flip_shot.last) {
        const int length = snprintf(numbered_path, sizeof numbered_path, "%s.%lu", path, flip);
        if (length < 0 || (size_t)length >= sizeof numbered_path) {
            g_flip_shot.failed = 1;
            return;
        }
        path = numbered_path;
    }
    g_flip_shot.failed = display_write_ppm(m, &mode, path) != 0;
    if (!g_flip_shot.failed) {
        printf("bebox: shot %s after %lu Voodoo flips\n", path, flip);
        g_flip_shot.saved = flip == g_flip_shot.last;
    }
}

static void bebox_device_activity(const machine *m, uint64_t now, host_ui_status *status)
{
    struct activity_counts {
        uint64_t reads, writes;
        int present;
    } counts[HOST_ACTIVITY_COUNT] = {0};
    counts[HOST_ACTIVITY_FLOPPY] = (struct activity_counts){
        m->floppy_media.read_ops, m->floppy_media.write_ops, m->floppy_media.fh != NULL,
    };
    for (unsigned i = 0; i < 2; ++i) {
        const bebox_disk *disk = m->ide[i].disk;
        if (!disk) continue;
        const unsigned slot = disk->kind == BEBOX_MEDIA_CDROM ? HOST_ACTIVITY_CD : HOST_ACTIVITY_IDE;
        counts[slot].present = 1;
        counts[slot].reads += disk->read_ops;
        counts[slot].writes += disk->write_ops;
    }
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i) {
        const bebox_disk *disk = m->scsi.tgt[i].disk;
        if (!disk) continue;
        const unsigned slot = disk->kind == BEBOX_MEDIA_CDROM ? HOST_ACTIVITY_CD : HOST_ACTIVITY_SCSI;
        counts[slot].present = 1;
        counts[slot].reads += disk->read_ops;
        counts[slot].writes += disk->write_ops;
    }
    counts[HOST_ACTIVITY_NET] = (struct activity_counts){
        m->ne2000.rx_bytes, m->ne2000.tx_bytes, m->ne2000.present,
    };
    counts[HOST_ACTIVITY_AUDIO] = (struct activity_counts){
        m->cs4231.audible_frame, 0, g_host_audio_enabled,
    };

    for (unsigned i = 0; i < HOST_ACTIVITY_COUNT; ++i) {
        if (!counts[i].present) {
            g_activity[i].expires = 0;
            g_activity[i].reads = g_activity[i].writes = 0;
            continue;
        }
        const int reading = counts[i].reads > g_activity[i].reads;
        const int writing = counts[i].writes > g_activity[i].writes;
        if (reading || writing) {
            g_activity[i].direction = writing ? HOST_ACTIVITY_WRITE : HOST_ACTIVITY_READ;
            g_activity[i].expires = now + UINT64_C(160000000);
        }
        g_activity[i].reads = counts[i].reads;
        g_activity[i].writes = counts[i].writes;
        status->activity[i] = now < g_activity[i].expires ?
            g_activity[i].direction : HOST_ACTIVITY_IDLE;
    }
}

static void bebox_present_frame(void *user)
{
    machine *m = user;
    display_mode mode;
    const int has_display = current_display(m, &mode) == 0;
    if (!has_display) {
        if (!g_ui_rows) return;
        mode = (display_mode){.width = 640, .height = 480, .bpp = 32};
    }
    const plat_video_mode pm = {
        (int)mode.width, (int)mode.height, (int)mode.bpp, g_ui_rows, g_ui_rows ? HOST_UI_TOP : 0
    };
    if (plat_video_open(&pm) != 0) return;

    int stride_px = 0;
    uint32_t *frame = plat_video_lock(&stride_px);
    if (!frame) return;
    uint32_t *dst = frame + (size_t)pm.ui_top * stride_px;
    const int rendered = has_display ? render_display(m, &mode, dst) : 0;
    if (rendered == 0 && g_ui_rows) {
        const char *display = !has_display ? NULL : mode.source == DISPLAY_VOODOO ? "Voodoo" :
                              mode.source == DISPLAY_BBVIDEO ? "bbvideo" :
                              mode.source == DISPLAY_S3 ? "S3 Vision864" : "Cirrus";
        const uint64_t now = plat_ticks_ns();
        host_ui_status status = {
            .display = display,
            .width = mode.width, .height = mode.height, .bpp = mode.bpp,
            .paused = g_paused, .muted = atomic_load_explicit(&g_muted, memory_order_relaxed),
            .audio_enabled = g_host_audio_enabled,
            .settings_enabled = g_live_enabled,
            .cd_enabled = g_live_enabled,
            .scsi_cd_present = bebox_optical_slots(m, NULL) != 0,
            .guest_shutdown_available = g_bridge_available &&
                (g_bridge.shutdown_request || guest_bridge_can_shutdown(&g_bridge)),
            .guest_shutdown_tracking = g_bridge.shutdown_request != 0,
            .guest_clipboard_available = g_bridge_available,
            .guest_clipboard_online = g_bridge.online,
            .guest_clipboard_busy = g_bridge.pending != 0,
            .guest_clipboard_sync = g_bridge_sync,
            .fast = g_live.fast,
            .fullscreen = plat_video_is_fullscreen(),
            .panel_leds = machine_sample_panel_leds(m),
            .notice = now < g_screenshot_expiry ?
                g_screenshot_notice : bebox_shutdown_notice(),
        };
        bebox_device_activity(m, now, &status);
        plat_video_unlock();
        plat_video_present_ui(&status);
        return;
    }
    plat_video_unlock();
    if (rendered == 0) plat_video_present();
}

static plat_net *g_net;
static plat_serial *g_serial[4];

static void bebox_host_serial_tx(void *user, uint8_t byte)
{
    plat_serial_tx(user, byte);
}

static int bebox_host_serial_rx(void *user, uint8_t *byte)
{
    return plat_serial_rx(user, byte);
}

static void bebox_close_backends(void)
{
    g_bridge_available = 0;
    g_bridge_unavailable = "Guest Daemon requires a running PowerPC instance from the instance manager.";
    memset(&g_bridge, 0, sizeof g_bridge);
    plat_joystick_close(g_joystick);
    g_joystick = NULL;
    plat_net_close(g_net);
    g_net = NULL;
    for (unsigned i = 0; i < 4; ++i) {
        if (g_serial[i]) plat_serial_close(g_serial[i]);
        g_serial[i] = NULL;
    }
}

static int bebox_open_backends(const bebox_options *opt, machine *m, int restarted)
{
    if (m->ne2000.present) {
        if (opt->nat) {
            g_net = plat_net_open_nat(opt->netforward);
            if (!g_net) {
                fprintf(stderr, "blink603: cannot start NAT: %s\n", strerror(errno));
                return -1;
            }
            puts("bebox: ne2000 enabled, NAT/DHCP on 10.0.2.0/24");
        } else {
            const char *tap = opt->tap && *opt->tap ? opt->tap : NULL;
            printf("bebox: ne2000 enabled%s%s\n", tap ? ", tap " : "", tap ? tap : "");
            g_net = tap ? plat_net_open(tap) : plat_net_open_default();
            if (!g_net)
                fprintf(stderr, "net: no host backend for '%s'\n", tap ? tap : "default");
        }
    }
    for (unsigned i = 0; i < 4; ++i) {
        const char *spec = opt->serial_port[i];
        if (!spec || !*spec || !strcmp(spec, "off")) continue;
        char label[1024];
        g_serial[i] = plat_serial_open(spec, restarted, label, sizeof label);
        if (!g_serial[i]) {
            fprintf(stderr, "blink603: cannot open serial port %u backend: %s\n", i + 1, strerror(errno));
            return -1;
        }
        m->uart[i].host_user = g_serial[i];
        m->uart[i].host_tx = bebox_host_serial_tx;
        m->uart[i].host_rx = bebox_host_serial_rx;
        printf("bebox: serial%u %s\n", i + 1, label);
        fflush(stdout);
    }
    const char *serial2 = opt->serial_port[GUEST_BRIDGE_UART];
    g_bridge_unavailable = "Guest Daemon requires a running PowerPC instance from the instance manager.";
    if (g_managed_instance && g_live_enabled) {
        if (m->dev_disable & MACH_DEV_UART)
            g_bridge_unavailable = "The machine's serial controller is disabled.";
        else if (serial2 && !strcmp(serial2, "off"))
            g_bridge_unavailable = "Serial port 2 is disabled in the instance settings.";
        else if (serial2 && *serial2)
            g_bridge_unavailable = "Serial port 2 has an assigned host backend. Free the port in Connections and restart.";
        else if ((opt->serial && *opt->serial) || getenv("BEBOX_SERIAL_IN"))
            g_bridge_unavailable = "Serial logging or scripted input is using the serial connection.";
        else
            g_bridge_unavailable = NULL;
    }
    if (!g_bridge_unavailable) {
        const unsigned session = (unsigned)(plat_ticks_ns() ^ (uint64_t)getpid());
        guest_bridge_init(&g_bridge, session);
        g_bridge_available = 1;
        g_bridge_kbc_resets = m->kbc_reset_count;
        g_bridge_sync = bebox_instance_clipboard_sync();
        g_guest_text[0] = 0;
        g_clipboard_seen[0] = 0;
        g_clipboard_baseline = 0;
        uart_dev *uart = &m->uart[GUEST_BRIDGE_UART];
        uart->host_user = &g_bridge;
        uart->host_tx = guest_bridge_rx;
        uart->host_rx = guest_bridge_tx;
    }
    if (opt->joystick && *opt->joystick) {
        g_joystick = plat_joystick_open(opt->joystick);
        if (!g_joystick) {
            fprintf(stderr, "blink603: cannot start joystick input: %s\n", strerror(errno));
            return -1;
        }
        m->gameport_enabled = 1;
        plat_joystick_poll(g_joystick, bebox_joystick_sample, m);
    }
    return 0;
}

/* Exchange frames with the host backend without blocking the guest. */
static void bebox_net_pump(void *user)
{
    machine *m = (machine *)user;
    if (!m || !g_net) return;

    for (;;) {
        uint8_t frame[1600];
        int n = ne2000_take_tx(&m->ne2000, frame, sizeof frame);
        if (n <= 0) break;
        plat_net_send(g_net, frame, (size_t)n);
    }

    /* Bound receive work so a busy host link cannot starve the guest. */
    for (int i = 0; i < 32; i++) {
        uint8_t frame[1600];
        int n = plat_net_recv(g_net, frame, sizeof frame);
        if (n <= 0) break;
        machine_receive_network_frame(m, frame, (size_t)n);
    }
}

/* Inspect the first 0x400 bytes of non-BFS images in 16-byte rows. */
static void bfs_hexdump_first(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;

    unsigned char buf[0x400];
    size_t got = fread(buf, 1, sizeof buf, f);
    fclose(f);

    for (size_t off = 0; off < got; off += 16) {
        printf("%04zx:", off);
        for (size_t i = 0; i < 16 && off + i < got; i++)
            printf(" %02x", buf[off + i]);
        printf("\n");
    }
}

/* Volume numbering starts at zero. */
static unsigned bfs_split_vol(const char *in, const char **rest)
{
    *rest = in ? in : "";
    if (in && strncmp(in, "vol:", 4) == 0) {
        const char *number = in + 4;
        const char *p = number;
        unsigned index = 0;
        while (*p >= '0' && *p <= '9') {
            /* No supported partition table has more than 68 candidates. */
            if (index < 100) index = index * 10 + (unsigned)(*p - '0');
            ++p;
        }
        if (p != number && (*p == '/' || !*p)) {
            *rest = *p ? p + 1 : p;
            return index;
        }
    }
    while (**rest == '/') ++*rest;
    return 0;
}

static int bebox_print_bfs_entry(void *context, const bfs_entry *entry)
{
    bfs_volume *volume = context;
    bfs_inode inode;
    char type = '-';
    uint32_t size = 0;
    if (bfs_inode_read(volume, entry->inode_num, &inode) == BFS_OK) {
        if ((inode.mode & 0xf000u) == 0x4000u) type = 'd';
        else if ((inode.mode & 0xf000u) == 0xa000u) type = 'l';
        size = inode.size;
    }
    printf("%c %10u  %s\n", type, size, entry->name);
    return 0;
}

/* -bfsls <image> [path] */
static int bebox_cmd_bfsls(const char *image, const char *raw_path)
{
    bebox_disk d;
    bfs_volume v;
    const char *path;

    if (!image) {
        fprintf(stderr, "bebox: -bfsls needs an image\n");
        return 2;
    }

    if (bebox_disk_open_read_only(&d, image) != 0) {
        printf("scsi: cannot open %s\n", image);
        return 1;
    }
    const unsigned vol_no = bfs_split_vol(raw_path, &path);
    if (bfs_open_volume(&v, &d, vol_no) != BFS_OK) {
        if (v.err[0] && strcmp(v.err, "no BFS volume") == 0) {
            printf("no BFS volume in %s\n", image);
            bfs_hexdump_first(image);
        } else {
            printf("%s\n", v.err);
        }
        bebox_disk_close(&d);
        return 1;
    }

    {
        char line[512];
        bfs_dump_volume(&v, line, sizeof line);
        printf("%s\n", line);
    }

    {
        int64_t ino = 0;
        bfs_inode k;

        if (bfs_resolve(&v, path, &ino) != BFS_OK ||
            bfs_inode_read(&v, ino, &k) != BFS_OK) {
            printf("%s: not found\n", path);
            bebox_disk_close(&d);
            return 1;
        }

        if ((k.mode & 0xf000u) != 0x4000u) {
            printf("%s: file of %u bytes (inode at block %lld)\n",
                   path, k.size, (long long)ino);
            bebox_disk_close(&d);
            return 0;
        }

        if (bfs_walk_directory(&v, &k, bebox_print_bfs_entry, &v) < 0) {
            fprintf(stderr, "%s: bad B+ tree node\n", *path ? path : ".");
            bebox_disk_close(&d);
            return 1;
        }
    }

    bebox_disk_close(&d);
    return 0;
}

/* -bfsget <image> <path> <file> */
static int bebox_cmd_bfsget(const char *image, const char *raw_path,
                            const char *out)
{
    bebox_disk d;
    bfs_volume v;
    const char *path;

    if (!image || !out) {
        fprintf(stderr, "bebox: -bfsget needs an image, a path and a file\n");
        return 2;
    }

    if (bebox_disk_open_read_only(&d, image) != 0) {
        printf("scsi: cannot open %s\n", image);
        return 1;
    }
    const unsigned vol_no = bfs_split_vol(raw_path, &path);
    if (bfs_open_volume(&v, &d, vol_no) != BFS_OK) {
        printf("%s\n", v.err);
        bebox_disk_close(&d);
        return 1;
    }

    {
        char line[512];
        bfs_dump_volume(&v, line, sizeof line);
        printf("%s\n", line);
    }

    {
        int64_t ino = 0;
        bfs_inode k;

        if (bfs_resolve(&v, path, &ino) != BFS_OK ||
            bfs_inode_read(&v, ino, &k) != BFS_OK ||
            (k.mode & 0xf000u) != 0x8000u) {
            printf("%s: not found\n", path);
            bebox_disk_close(&d);
            return 1;
        }

        uint8_t *buf = (uint8_t *)malloc(k.size ? k.size : 1);
        if (!buf) {
            bebox_disk_close(&d);
            return 1;
        }

        uint32_t got = 0;
        if (bfs_read_file(&v, &k, buf, k.size, &got) != BFS_OK) {
            printf("cannot write %s\n", out);
            free(buf);
            bebox_disk_close(&d);
            return 1;
        }

        bebox_disk_export output = {0};
        int failed = bebox_disk_export_open(&output, &d, image, out) != 0;
        if (!failed) {
            const int complete = fwrite(buf, 1, got, output.file) == got;
            failed = bebox_disk_export_close(&output, &d, image, complete) != 0;
        }
        free(buf);
        if (failed) {
            printf("cannot write %s\n", out);
            bebox_disk_close(&d);
            return 1;
        }

        printf("%u bytes written to %s\n", got, out);
    }

    bebox_disk_close(&d);
    return 0;
}

static const char nvram_path[] = "bebox_nvram.bin";

static void bebox_load_nvram(rtc_dev *rtc)
{
    FILE *file = fopen(nvram_path, "rb");
    if (!file) {
        if (errno != ENOENT) fprintf(stderr, "rtc: cannot read %s\n", nvram_path);
        return;
    }
    uint8_t contents[RTC_NVRAM_SIZE];
    const int valid = fread(contents, 1, sizeof contents, file) == sizeof contents &&
                      fgetc(file) == EOF && !ferror(file);
    const int closed = fclose(file) == 0;
    if (valid && closed)
        memcpy(rtc->reg + RTC_NVRAM_OFFSET, contents, sizeof contents);
    else
        fprintf(stderr, "rtc: invalid NVRAM file %s\n", nvram_path);
}

static int bebox_save_nvram(const rtc_dev *rtc)
{
    char temporary[] = "bebox_nvram.bin.XXXXXX";
    const int fd = mkstemp(temporary);
    if (fd >= 0) {
        FILE *file = fdopen(fd, "wb");
        if (file) {
            const int written = fwrite(rtc->reg + RTC_NVRAM_OFFSET, 1, RTC_NVRAM_SIZE, file) == RTC_NVRAM_SIZE &&
                                fflush(file) == 0 && fsync(fd) == 0;
            const int closed = fclose(file) == 0;
            if (written && closed && rename(temporary, nvram_path) == 0)
                return 0;
        } else {
            close(fd);
        }
        unlink(temporary);
    }
    fprintf(stderr, "rtc: cannot save %s\n", nvram_path);
    return -1;
}

static const char default_snapshot_path[] = BEBOX_INSTANCE_CHECKPOINT;

static struct {
    uint32_t start_pc;
    uint64_t remaining;
    int waiting, enabled;
} g_trace;

static struct {
    FILE *file;
    uint32_t previous[2];
    uint8_t visited[2][8192];
    int started[2];
    unsigned lines;
} g_romtrace;

static void dump_cpu_registers(FILE *registers, const ppc_state *cpu);
static void dump_ram_near_register(FILE *file, const machine *m, const ppc_state *cpu, unsigned reg);

static int romtrace_room(unsigned lines)
{
    if (!g_romtrace.file || g_romtrace.lines > 20000) return 0;
    if (lines > 20000 - g_romtrace.lines) {
        fputs("romtrace: 20000 lines, the rest is left out\n", g_romtrace.file);
        g_romtrace.lines = 20001;
        return 0;
    }
    g_romtrace.lines += lines;
    return 1;
}

static void bebox_romtrace_instruction(const machine *m, const ppc_state *cpu)
{
    if (!g_romtrace.file) return;
    const unsigned index = cpu == &m->cpu1;
    const uint32_t pc = cpu->pc;
    const uint32_t previous = g_romtrace.previous[index];
    g_romtrace.previous[index] = pc;
    uint8_t *visited = &g_romtrace.visited[index][pc >> 19];
    const uint8_t bit = (uint8_t)(1u << ((pc >> 16) & 7));
    if (!g_romtrace.started[index]) {
        g_romtrace.started[index] = 1;
        *visited |= bit;
        return;
    }
    const char *event = NULL;
    if (!(*visited & bit)) {
        *visited |= bit;
        event = "first run in this 64K block";
    } else if ((pc >= BEBUS_ROM_BASE) != (previous >= BEBUS_ROM_BASE)) {
        event = pc >= BEBUS_ROM_BASE ? "enters the ROM" : "leaves the ROM";
    } else if (pc < BEBUS_ROM_BASE && previous < BEBUS_ROM_BASE) {
        const int loader = pc >= 0x300000 && pc < 0x480000;
        const int old_loader = previous >= 0x300000 && previous < 0x480000;
        if (loader != old_loader) event = loader ? "enters the boot loader" : "leaves the boot loader";
    }
    if (!event || !romtrace_room(21)) return;
    fprintf(g_romtrace.file, "\ncpu%u %08x -> %08x: %s (cycle %llu)\n",
            index, previous, pc, event, (unsigned long long)cpu->insn_count);
    dump_cpu_registers(g_romtrace.file, cpu);
    const unsigned nearby[] = {3, 4, 5, 6, 7, 8, 1};
    for (unsigned i = 0; i < sizeof nearby / sizeof nearby[0]; ++i) {
        const unsigned reg = nearby[i];
        if ((uint64_t)cpu->gpr[reg] + 128 <= m->bus.ram_size && romtrace_room(8))
            dump_ram_near_register(g_romtrace.file, m, cpu, reg);
    }
}

static void bebox_romtrace_memory(void *user, const ppc_state *cpu,
                                  uint32_t address, unsigned size, uint32_t value, int writing)
{
    machine *m = user;
    const unsigned index = cpu == &m->cpu1;
    const uint32_t pc = g_romtrace.previous[index];
    if (address < BEBUS_ROM_BASE || pc >= BEBUS_ROM_BASE) return;
    if (writing) {
        for (unsigned i = 0; i < size && romtrace_room(1); ++i)
            fprintf(g_romtrace.file, "cpu%u %08x: write8 %08x <- %02x (lr %08x)\n",
                    index, pc, address + i, (value >> ((size - i - 1) * 8)) & 255, cpu->lr);
    } else if (romtrace_room(1)) {
        if (size < 4) value &= (1u << (size * 8)) - 1;
        fprintf(g_romtrace.file, "cpu%u %08x: read%u %08x -> %0*x (lr %08x)\n",
                index, pc, size * 8, address, (int)size * 2, value, cpu->lr);
    }
}

static void bebox_close_romtrace(void)
{
    if (g_romtrace.file) fclose(g_romtrace.file);
    g_romtrace.file = NULL;
}

static void bebox_trace_instruction(void *user, const ppc_state *cpu, uint32_t instruction)
{
    machine *m = user;
    bebox_romtrace_instruction(m, cpu);
    if (!g_trace.enabled) return;
    if (g_trace.waiting) {
        if (cpu->pc != g_trace.start_pc) return;
        g_trace.waiting = 0;
        m->tracing = 1;
    }
    char decoded[96];
    ppc_disasm(cpu->pc, instruction, decoded, sizeof decoded);
    printf("cpu%u %08x: %08x  %-32s r3=%08x r4=%08x r2=%08x\n",
           cpu == &m->cpu1 ? 1u : 0u, cpu->pc, instruction, decoded,
           cpu->gpr[3], cpu->gpr[4], cpu->gpr[2]);
    if (g_trace.remaining != UINT64_MAX && --g_trace.remaining == 0) {
        if (!g_romtrace.file) {
            m->cpu.bus.instruction_trace = m->cpu1.bus.instruction_trace = NULL;
            m->tracing = 0;
        }
        g_trace.enabled = 0;
    }
}

static struct {
    const char *file;
    uint32_t pc;
    int attempted, failed;
} g_dump_at;

static void dump_ram_near_register(FILE *file, const machine *m, const ppc_state *cpu, unsigned reg)
{
    const uint32_t address = cpu->gpr[reg];
    if (address >= m->bus.ram_size) return;
    for (unsigned offset = 0; offset < 128 && (uint64_t)address + offset + 16 <= m->bus.ram_size;
         offset += 16) {
        const uint8_t *bytes = m->bus.ram + address + offset;
        fprintf(file, "    r%u+%02x %08x:", reg, offset, address + offset);
        for (unsigned c = 0; c < 16; ++c) fprintf(file, " %02x", bytes[c]);
        fputs("  ", file);
        for (unsigned c = 0; c < 16; ++c) fputc(bytes[c] >= 32 && bytes[c] < 127 ? bytes[c] : '.', file);
        fputc('\n', file);
    }
}

static void dump_cpu_registers(FILE *registers, const ppc_state *cpu)
{
    for (unsigned r = 0; r < 32; ++r)
        fprintf(registers, "  r%-2u %08x%s", r, cpu->gpr[r], r % 4 == 3 ? "\n" : "");
    fprintf(registers, "  lr %08x ctr %08x cr %08x xer %08x msr %08x\n",
            cpu->lr, cpu->ctr, cpu->cr, cpu->xer, cpu->msr);
    fprintf(registers, "  srr0 %08x srr1 %08x sprg %08x %08x %08x %08x\n", cpu->srr0, cpu->srr1,
            cpu->spr[272], cpu->spr[273], cpu->spr[274], cpu->spr[275]);
    fprintf(registers, "  sdr1 %08x hid0 %08x hid1 %08x dec %08x pvr %08x\n",
            cpu->spr[PPC_SPR_SDR1], cpu->spr[1008], cpu->spr[1009], cpu->dec, cpu->pvr);
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned ibat = PPC_SPR_IBAT0U + i * 2, dbat = PPC_SPR_DBAT0U + i * 2;
        fprintf(registers, "  ibat%u %08x %08x  dbat%u %08x %08x\n", i,
                cpu->spr[ibat], cpu->spr[ibat + 1], i, cpu->spr[dbat], cpu->spr[dbat + 1]);
    }
    for (unsigned r = 0; r < 16; r += 4)
        fprintf(registers, "  sr%-2u %08x %08x %08x %08x\n",
                r, cpu->sr[r], cpu->sr[r + 1], cpu->sr[r + 2], cpu->sr[r + 3]);
}

static void bebox_dump_instruction(void *user, unsigned index)
{
    const machine *m = user;
    const ppc_state *cpu = index == 0 ? &m->cpu : &m->cpu1;
    const char *path = g_dump_at.file;
    g_dump_at.attempted = 1;
    FILE *ram = fopen(path, "wb");
    if (!ram) { g_dump_at.failed = 1; return; }
    const int written = fwrite(m->bus.ram, 1, m->bus.ram_size, ram) == m->bus.ram_size;
    const int closed = fclose(ram) == 0;
    if (!written || !closed) { g_dump_at.failed = 1; return; }

    char regpath[4100];
    const int length = snprintf(regpath, sizeof regpath, "%s.txt", path);
    FILE *registers = length >= 0 && (size_t)length < sizeof regpath ? fopen(regpath, "wb") : NULL;
    if (!registers) { g_dump_at.failed = 1; return; }
    fprintf(registers, "dumpat: cpu%u at %08x, %u bytes of RAM in %s\n",
            index, cpu->pc, m->bus.ram_size, path);
    dump_cpu_registers(registers, cpu);
    const unsigned nearby[] = {3, 5, 6, 7, 8, 1};
    for (unsigned i = 0; i < sizeof nearby / sizeof nearby[0]; ++i)
        dump_ram_near_register(registers, m, cpu, nearby[i]);
    const int stream_failed = ferror(registers);
    if (fclose(registers) != 0 || stream_failed) g_dump_at.failed = 1;
    else printf("dumpat: cpu%u reached %08x, RAM written to %s\n", index, cpu->pc, path);
}

static FILE *open_resume(const char *path, int explicit_resume, native_state_info *info,
                         char *error, size_t size, int *failure)
{
    *failure = BEBOX_RESUME_UNAVAILABLE;
    FILE *file = fopen(path, "rb");
    if (!file) {
        if (explicit_resume || errno != ENOENT)
            snprintf(error, size, "cannot open %s: %s", path, strerror(errno));
        return NULL;
    }
    const int probed = native_state_probe_result(file, info);
    if (probed == 0) return file;
    *failure = probed == NATIVE_LOAD_UNSUPPORTED ? BEBOX_RESUME_UNSUPPORTED : BEBOX_RESUME_CORRUPT;
    snprintf(error, size, "%s: %s", path, probed == NATIVE_LOAD_UNSUPPORTED
             ? "unsupported native checkpoint" : "invalid native checkpoint");
    fclose(file);
    return NULL;
}

/* Consume the automatic save only after its state has been installed. */
static void consume_default_snapshot(FILE *file)
{
    struct stat opened, named;
    if (fstat(fileno(file), &opened) == 0 && lstat(default_snapshot_path, &named) == 0 &&
        S_ISREG(named.st_mode) && named.st_dev == opened.st_dev && named.st_ino == opened.st_ino &&
        unlink(default_snapshot_path) == 0) return;
    fprintf(stderr, "state: could not consume %s\n", default_snapshot_path);
}

/* Own the media and ROM between machine instances, including a settings trial. */
typedef struct {
    uint8_t *rom;
    machine_scsi_media scsi;
    bebox_disk floppy, ide[2];
    int has_scsi, has_floppy;
} bebox_restart_media;

static int bebox_sync_machine_disks(const machine *m)
{
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i)
        if (bebox_disk_sync(&m->scsi_media[i]) != 0) return -1;
    for (unsigned i = 0; i < 2; ++i)
        if (bebox_disk_sync(&m->ide_media[i]) != 0) return -1;
    return bebox_disk_sync(&m->floppy_media);
}

static void bebox_retain_restart_media(bebox_restart_media *media, machine *m,
                                       int keep_fixed_disks, int keep_floppy)
{
    if (keep_fixed_disks) {
        machine_detach_scsi_media(m, &media->scsi);
        media->has_scsi = 1;
        for (unsigned i = 0; i < 2; ++i) {
            if (!m->ide_media[i].fh) continue;
            media->ide[i] = m->ide_media[i];
            m->ide_media[i] = (bebox_disk){0};
        }
    }
    if (keep_floppy) {
        media->floppy = m->floppy_media;
        m->floppy_media = (bebox_disk){0};
        media->has_floppy = 1;
    }
    if (m->bus.rom_present) {
        media->rom = m->bus.rom;
        m->bus.rom = NULL;
    }
}

static void bebox_release_restart_media(bebox_restart_media *media)
{
    machine_close_scsi_media(&media->scsi);
    bebox_disk_close(&media->floppy);
    for (unsigned i = 0; i < 2; ++i) bebox_disk_close(&media->ide[i]);
    free(media->rom);
    *media = (bebox_restart_media){0};
}

static bebox_hardware_settings hardware_settings(const bebox_options *opt, const machine *m)
{
    bebox_hardware_settings settings = {.ram_mb = m->ram_mb,
        .cpu_603e = m->clock_hz == BEBUS_CLOCK_HZ_603E, .bbvideo = m->bbvideo.present,
        .s3 = m->s3_enabled,
        .voodoo_tmu_count = (int)m->voodoo_tmu_count, .net = m->ne2000.present, .nat = opt->nat,
        .cdoffset = opt->cdoffset > 0 ? (unsigned)opt->cdoffset : 0,
        .sharefree = opt->sharefree > 0 && opt->sharefree <= 2047 ? (unsigned)opt->sharefree : 0,
        .slowide = opt->slowide, .stoponpanic = opt->stoponpanic};
    for (unsigned i = 0; i < sizeof settings.hd / sizeof settings.hd[0]; ++i)
        if (opt->hd[i]) snprintf(settings.hd[i], sizeof settings.hd[i], "%s", opt->hd[i]);
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i)
        if (opt->scsi[i]) snprintf(settings.scsi[i], sizeof settings.scsi[i], "%s", opt->scsi[i]);
    if (opt->tap) snprintf(settings.tap, sizeof settings.tap, "%s", opt->tap);
    if (opt->netforward) snprintf(settings.netforward, sizeof settings.netforward, "%s", opt->netforward);
    if (opt->joystick) snprintf(settings.joystick, sizeof settings.joystick, "%s", opt->joystick);
    for (unsigned i = 0; i < 4; ++i)
        if (opt->serial_port[i])
            snprintf(settings.serial_port[i], sizeof settings.serial_port[i], "%s", opt->serial_port[i]);
    if (opt->cdide) snprintf(settings.cdide, sizeof settings.cdide, "%s", opt->cdide);
    if (opt->floppy) snprintf(settings.floppy, sizeof settings.floppy, "%s", opt->floppy);
    if (opt->share) snprintf(settings.share, sizeof settings.share, "%s", opt->share);
    return settings;
}

static void apply_hardware_settings(bebox_options *opt, const bebox_hardware_settings *settings)
{
    opt->ram_mb = (int)settings->ram_mb;
    opt->cpu_603e = settings->cpu_603e;
    opt->bbvideo = settings->bbvideo;
    opt->s3 = settings->s3;
    opt->voodoo = settings->voodoo_tmu_count != 0;
    opt->voodoo1tmu = settings->voodoo_tmu_count == 1;
    opt->nat = settings->nat;
    opt->net = settings->net || settings->tap[0] || opt->nat;
    opt->netforward = settings->netforward[0] ? settings->netforward : NULL;
    opt->joystick = settings->joystick[0] ? settings->joystick : NULL;
    for (unsigned i = 0; i < 4; ++i)
        opt->serial_port[i] = settings->serial_port[i][0] ? settings->serial_port[i] : NULL;
    opt->tap = settings->tap[0] ? settings->tap : NULL;
    opt->cdide = settings->cdide[0] ? settings->cdide : NULL;
    opt->floppy = settings->floppy[0] ? settings->floppy : NULL;
    opt->cdoffset = (int)settings->cdoffset;
    opt->share = settings->share[0] ? settings->share : NULL;
    opt->sharefree = (int)settings->sharefree;
    opt->slowide = settings->slowide;
    opt->stoponpanic = settings->stoponpanic;
    for (unsigned i = 0; i < sizeof opt->hd / sizeof opt->hd[0]; ++i)
        opt->hd[i] = settings->hd[i][0] ? settings->hd[i] : NULL;
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i)
        opt->scsi[i] = settings->scsi[i][0] ? settings->scsi[i] : NULL;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts(BLINK603_VERSION);
        return 0;
    }
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "-manager")))
        return plat_run_instance_manager(argv[0]) == 0 ? 0 : 2;
    if (argc == 2 && !strcmp(argv[1], "-local")) argc = 1;
    const int instance_resume = argc >= 3 && !strcmp(argv[1], BEBOX_INSTANCE_RESUME_ARG);
    const int instance_disk_start = argc >= 3 && !strcmp(argv[1], BEBOX_INSTANCE_DISK_START_ARG);
    const int instance_cold_start = instance_disk_start ||
        (argc >= 3 && !strcmp(argv[1], BEBOX_INSTANCE_COLD_START_ARG));
    const int managed_instance = instance_resume || instance_cold_start ||
                                 (argc >= 3 && !strcmp(argv[1], "-instance"));
    g_managed_instance = managed_instance;
    if (managed_instance) {
        const int notified = argc >= 5 && !strcmp(argv[3], BEBOX_MANAGER_NOTIFY_ARG);
        if (notified) {
#if defined(__APPLE__) && defined(BEBOX_HAVE_SDL3)
            plat_set_manager_parent(getppid());
#endif
            int fd;
            if (parse_int(BEBOX_MANAGER_NOTIFY_ARG, argv[4], 3, INT_MAX, &fd) != 0 ||
                fcntl(fd, F_SETFD, FD_CLOEXEC) == -1)
                return 2;
            g_manager_notify_fd = fd;
        }
        char name[BEBOX_INSTANCE_NAME_SIZE];
        struct stat config;
        if (chdir(argv[2]) != 0) {
            fprintf(stderr, "bebox: cannot open instance %s\n", argv[2]);
            bebox_report_startup("The instance folder could not be opened.");
            return 2;
        }
        /* Keep this exclusive lock for the life of the emulator process. */
        if (bebox_instance_lock(".") < 0) {
            fprintf(stderr, "bebox: %s\n", errno == EWOULDBLOCK
                ? "the instance is already running or being edited" : "could not lock the instance");
            bebox_report_startup("Close any other window using this instance, then try again.");
            return 2;
        }
        if (bebox_instance_read_name(".", name) != 0 ||
            lstat("bebox.cfg", &config) != 0 || !S_ISREG(config.st_mode)) {
            fprintf(stderr, "bebox: cannot open instance %s\n", argv[2]);
            return 2;
        }
        plat_set_instance_title(name);
        const int consumed = notified ? 4 : 2;
        argv[consumed] = argv[0];
        argv += consumed;
        argc -= consumed;
    }
    const int interactive_config_launch = argc == 1 ||
        (managed_instance && argc == 3 && !strcmp(argv[1], "-log"));
    const char *fault_log = getenv("BEBOX_HOST_FAULT_LOG");
    if (fault_log && *fault_log && plat_install_host_fault_log(fault_log) != 0) {
        fprintf(stderr, "bebox: cannot open host fault record %s (%s)\n", fault_log, strerror(errno));
        return 2;
    }

    bebox_options opt;
    bebox_cfg     cfg;

    bebox_cfg_init(&cfg);

    /* Command-line options override the loaded settings. */
    const char *cfg_path = "bebox.cfg";
    int explicit_config = 0;
    int default_missing = 0;
    int try_pending = 0;

    /* The last -config or -noconfig wins. */
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-noconfig") == 0) {
            cfg_path = NULL;
        } else if (strcmp(argv[i], "-config") == 0 && i + 1 < argc) {
            cfg_path = argv[++i];
            explicit_config = 1;
        }
    }

    if (cfg_path) {
        if (bebox_cfg_parse_file(&cfg, cfg_path) == 0) {
            printf("settings from %s\n", cfg_path);
        } else if (cfg.err_kind == BEBEX_CFG_ERR_MISSING && !explicit_config) {
            default_missing = 1;
        } else {
            char msg[512];
            fprintf(stderr, "%s\n", bebox_cfg_error_text(&cfg, msg, sizeof msg));
            bebox_report_startup(msg);
            if (cfg.err_kind == BEBEX_CFG_ERR_UNKNOWN_OPTION) usage();
            return 2;
        }
    }
    if (managed_instance && cfg_path && !instance_resume &&
        (instance_cold_start || !bebox_instance_has_checkpoint("."))) {
        char pending[PATH_MAX];
        if (bebox_setup_pending_path(cfg_path, pending, sizeof pending) == 0) {
            bebox_cfg draft = cfg;
            if (bebox_cfg_parse_file(&draft, pending) == 0) {
                cfg = draft;
                try_pending = 1;
            } else if (draft.err_kind != BEBEX_CFG_ERR_MISSING) {
                fprintf(stderr, "settings: could not read the changes for the next cold start\n");
                bebox_report_startup("Could not read the pending settings. Open instance Settings to recover.");
                return 1;
            }
        }
    }

    int rc = parse_args(argc, argv, &opt, &cfg);
    if (rc > 0) return 0;            /* -h */
    if (rc < 0) return 2;            /* bad option */
    const int disk_only = !instance_resume && (instance_disk_start || cfg.boot_disk_only);

    if (default_missing && !opt.cdscan && !opt.cdextract && !opt.bfsls && opt.n_bfsget == 0) {
        if (bebox_cfg_create_default(cfg_path) == 0) {
            puts("bebox.cfg did not exist: it has been created with every setting commented out.");
        } else if (argc == 1) {
            fprintf(stderr, "cannot create the settings file %s\n", cfg_path);
            return 2;
        }
    }

    int prepared_machine = managed_instance;
    if (!managed_instance && argc == 1 && !opt.headless && !opt.noui && opt.seconds < 0 &&
        !opt.romdir && !opt.romdump && !opt.cdide && !opt.hd[0] && !opt.hd[1] &&
        !bebox_instance_has_checkpoint(".")) {
        int has_scsi = 0;
        for (unsigned i = 0; i < sizeof opt.scsi / sizeof opt.scsi[0]; i++)
            has_scsi |= opt.scsi[i] != NULL;
        if (!has_scsi) {
            const int setup = plat_run_setup(cfg_path);
            if (setup < 0)
                puts("Set scsi0 or hd0 to a BeOS R4.5.2 disk image and start Blink603 again.");
            if (setup <= 0) return 0;
            bebox_cfg_init(&cfg);
            if (bebox_cfg_parse_file(&cfg, cfg_path) != 0 || parse_args(argc, argv, &opt, &cfg) != 0) {
                fprintf(stderr, "bebox: cannot load the new machine settings\n");
                return 2;
            }
            prepared_machine = 1;
        }
    }

    if (opt.log && *opt.log && plat_log_redirect(opt.log) != 0) {
        fprintf(stderr, "bebox: cannot write the log %s\n", opt.log);
        return 2;
    }

    /* Disk utilities run after log redirection and before guest initialization.
     * If both BFS commands are given, -bfsls takes precedence. */
    if (opt.cdscan) return bebox_cdscan(opt.cdscan, stdout) == 0 ? 0 : 1;
    if (opt.cdextract)
        return bebox_cdextract(opt.cdextract, opt.cdextract_first, opt.cdextract_count,
                               opt.cdextract_output, stdout) == 0 ? 0 : 1;
    if (opt.bfsls) {
        return bebox_cmd_bfsls(opt.bfsls, opt.bfsls_path);
    }
    if (opt.n_bfsget == 3) {
        return bebox_cmd_bfsget(opt.bfsget[0], opt.bfsget[1], opt.bfsget[2]);
    }
    if (opt.hobbit) {
        if (disk_only) opt.floppy = NULL;
        if (instance_resume || opt.resume_path || opt.suspend) {
            fputs("hobbit: -resume and -suspend are unavailable for this machine\n", stderr);
            return 2;
        }
        if (opt.hd[0] || opt.hd[1] || opt.cdide || opt.share) {
            fputs("hobbit: mount disk images with -scsi0 through -scsi6, or -floppy\n", stderr);
            return 2;
        }
        if (opt.serial_port[2] || opt.serial_port[3]) {
            fputs("hobbit: use -serial1 or -serial2 for this machine\n", stderr);
            return 2;
        }
        if (opt.dumpat || opt.dumpram || opt.hook || opt.romtrace || opt.trace ||
            opt.tracepc || opt.tracelimit || opt.hle_kernel || opt.hle_data) {
            fputs("hobbit: the selected PowerPC diagnostic option is unavailable for this machine\n", stderr);
            return 2;
        }
        const hobbit_run_options hobbit = {
            .ram_mb = (unsigned)opt.ram_mb,
            .scsi = {opt.scsi[0], opt.scsi[1], opt.scsi[2], opt.scsi[3],
                     opt.scsi[4], opt.scsi[5], opt.scsi[6]},
            .floppy = opt.floppy, .kernel = opt.hobbit_kernel,
            .config = managed_instance ? cfg_path : NULL, .try_pending = try_pending,
            .serial = opt.serial, .serial_port = {opt.serial_port[0], opt.serial_port[1]},
            .shot = opt.shot, .seconds = opt.seconds, .headless = opt.headless,
            .noui = opt.noui, .fast = opt.fast, .interrupted = bebox_interrupted,
            .report_startup = bebox_report_startup
        };
        bebox_install_stop_handlers();
        return hobbit_run(&hobbit);
    }
    if (opt.dumpat) {
        char *end;
        errno = 0;
        const unsigned long address = strtoul(opt.dumpat, &end, 16);
        if (end == opt.dumpat || *end != ',' || !end[1] || errno || address > UINT32_MAX ||
            (address & 3) || strlen(end + 1) > 4095) {
            fprintf(stderr, "bebox: -dumpat expects an aligned hexadecimal PC and file\n");
            return 2;
        }
        g_dump_at.pc = (uint32_t)address;
        g_dump_at.file = end + 1;
    }
    uint32_t hook_pc = 0, hook_value = 0;
    unsigned hook_register = 0;
    if (opt.hook && parse_register_hook(opt.hook, &hook_pc, &hook_register, &hook_value) != 0) {
        fprintf(stderr, "bebox: -hook expects an aligned hexadecimal PC, r0-r31 and a hexadecimal value\n");
        return 2;
    }
    if (opt.romtrace) {
        g_romtrace.file = fopen(opt.romtrace, "w");
        if (!g_romtrace.file) {
            fprintf(stderr, "romtrace: cannot write %s\n", opt.romtrace);
            return 1;
        }
        atexit(bebox_close_romtrace);
    }
    g_trace.enabled = opt.trace || opt.tracepc;
    g_trace.remaining = UINT64_MAX;
    if (opt.tracepc) {
        char *end;
        errno = 0;
        const unsigned long address = strtoul(opt.tracepc, &end, 16);
        if (end == opt.tracepc || *end || errno || address > UINT32_MAX || (address & 3)) {
            fprintf(stderr, "bebox: invalid hexadecimal PC for -tracepc\n");
            return 2;
        }
        g_trace.start_pc = (uint32_t)address;
        g_trace.waiting = 1;
    }
    if (opt.tracelimit) {
        char *end;
        errno = 0;
        const unsigned long long limit = strtoull(opt.tracelimit, &end, 10);
        if (end == opt.tracelimit || *end || errno || opt.tracelimit[0] == '-') {
            fprintf(stderr, "bebox: invalid count for -tracelimit\n");
            return 2;
        }
        if (limit) g_trace.remaining = limit;
    }

    const char *shot_flip = getenv("BEBOX_SHOT_VOODOO_FLIP");
    if (shot_flip && *shot_flip) {
        char *end;
        errno = 0;
        const unsigned long first = strtoul(shot_flip, &end, 10);
        unsigned long last = first;
        if (*end == '-' && end[1] >= '1' && end[1] <= '9')
            last = strtoul(end + 1, &end, 10);
        if (*shot_flip < '1' || *shot_flip > '9' || *end || errno || !first || last < first ||
            !opt.headless || !opt.shot || opt.seconds <= 0) {
            fprintf(stderr, "bebox: BEBOX_SHOT_VOODOO_FLIP requires a positive flip count or range,"
                            " -headless, -shot and -seconds\n");
            return 2;
        }
        g_flip_shot.path = opt.shot;
        g_flip_shot.first = first;
        g_flip_shot.last = last;
    }

    const int explicit_resume = opt.resume_path != NULL;
    const int required_resume = instance_resume || explicit_resume;
    const char *resume_path = instance_resume || !explicit_resume ? default_snapshot_path : opt.resume_path;
    native_state_info native_info;
    FILE *resume_file = NULL;
    if (instance_resume || (!instance_cold_start && !opt.noresume &&
        (explicit_resume || (!opt.headless && bebox_instance_has_checkpoint("."))))) {
        char error[256] = {0};
        int failure;
        resume_file = open_resume(resume_path, required_resume, &native_info, error, sizeof error, &failure);
        if (!resume_file && error[0]) fprintf(stderr, "state: %s\n", error);
        if (!resume_file && required_resume) return instance_resume ? failure : 1;
    }
    int resume = resume_file != NULL;
    const bebox_options startup_options = opt;
    if (!resume && disk_only) {
        opt.floppy = NULL;
        opt.cdide = NULL;
        for (unsigned i = 0; i < SCSI_MAX_ID; ++i)
            if (opt.scsi[i] && bebox_path_is_cd(opt.scsi[i]))
                opt.scsi[i] = BEBOX_EMPTY_SCSI_CD;
    }
    if (resume) {
        for (unsigned i = 0; i < SCSI_MAX_ID; ++i) {
            const native_cd_info *cd = &native_info.cd[i];
            if (cd->mode != NATIVE_CD_REPLACED || !bebox_guest_tools_is_pinned_path(cd->path)) continue;
            if (bebox_guest_tools_check_pin(".", cd->path) != 0) {
                fprintf(stderr, "state: missing or invalid Guest Tools ISO %s. Locate the original ISO from the instance manager.\n",
                        cd->path);
                fclose(resume_file);
                return instance_resume ? BEBOX_RESUME_MEDIA_UNAVAILABLE : 1;
            }
        }
    }
    if (resume) {
        opt.ram_mb = (int)native_info.ram_mb;
        opt.cpu_603e = native_info.clock_hz == BEBUS_CLOCK_HZ_603E;
        opt.bbvideo = native_info.bbvideo;
        opt.s3 = native_info.s3;
        opt.voodoo = native_info.tmu_count != 0;
        opt.voodoo1tmu = native_info.tmu_count == 1;
        opt.net = native_info.net;
    }

    char appdir[1024] = {0};
    if (plat_app_dir(appdir, sizeof(appdir)) == 0)
        printf("bebox: executable directory is %s\n", appdir);

    printf("bebox: ram %d MB, cpu %s, volume %d%%\n",
           opt.ram_mb, opt.cpu_603e ? "Dual603e-133" : "Dual603-66", opt.volume);

    for (int i = 0; i < 7; i++)
        if (opt.scsi[i])
            printf("bebox: scsi%d = %s\n", i, opt.scsi[i]);
    for (int i = 0; i < 2; i++)
        if (opt.hd[i])
            printf("bebox: hd%d = %s\n", i, opt.hd[i]);

    uint64_t initial_budget = opt.seconds < 0 ? UINT64_MAX :
        (uint64_t)(opt.seconds * (opt.cpu_603e ? BEBUS_CLOCK_HZ_603E : BEBUS_CLOCK_HZ_603));
    uint64_t remaining_budget = initial_budget;
    uint64_t total_clocks = 0;
    int restarted = 0;
    int hardware_trial = 0;
    const char *hardware_error = NULL;
    bebox_options rollback_options;
    bebox_restart_media restart_media = {0};
    g_live = (bebox_live_settings){.fast = opt.fast, .sound = !opt.nosound,
        .volume = opt.volume < 0 ? 0 : opt.volume > 100 ? 100 : opt.volume};
    g_live_enabled = opt.seconds < 0 && !opt.headless && !opt.noui;
    g_live_config = cfg_path && access(cfg_path, W_OK) == 0 ? cfg_path : NULL;

    machine m;
cold_boot:
    memset(g_activity, 0, sizeof g_activity);
    if (machine_init(&m, (unsigned)opt.ram_mb, NULL, 0) != 0) {
        if (resume_file) fclose(resume_file);
        fprintf(stderr, "bebox: cannot initialise the machine\n");
        goto cold_boot_failed;
    }
    const int kept_rom = restart_media.rom != NULL;
    if (kept_rom) {
        bebus_set_rom(&m.bus, restart_media.rom, BEBUS_ROM_SIZE);
        if (!hardware_trial) {
            free(restart_media.rom);
            restart_media.rom = NULL;
        }
    }
    const int kept_scsi = restart_media.has_scsi && !hardware_trial;
    if (kept_scsi) {
        machine_reattach_scsi_media(&m, &restart_media.scsi);
        restart_media.has_scsi = 0;
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (hardware_trial || !restart_media.ide[i].fh) continue;
        m.ide_media[i] = restart_media.ide[i];
        restart_media.ide[i] = (bebox_disk){0};
        ide_attach(&m.ide[i], &m.ide_media[i]);
    }
    m.ide_selected = !m.ide[0].present && m.ide[1].present;
    const char *rtc_epoch = getenv("BEBOX_RTC_EPOCH");
    if (rtc_epoch && *rtc_epoch) {
        char *end;
        errno = 0;
        const long long seconds = strtoll(rtc_epoch, &end, 10);
        const time_t epoch = (time_t)seconds;
        if (errno || *end || (long long)epoch != seconds) {
            fprintf(stderr, "bebox: invalid BEBOX_RTC_EPOCH\n");
            if (resume_file) fclose(resume_file);
            machine_free(&m);
            return 2;
        }
        m.rtc.fixed_calendar = epoch;
        m.rtc.use_fixed_calendar = 1;
    }
    bebox_load_nvram(&m.rtc);
    const int hle = !kept_rom && (opt.hle_boot || opt.hle_kernel || (!opt.romdir && !opt.romdump));
    if (opt.s3 && ((!resume && hle) || machine_enable_s3(&m) != 0)) {
        fprintf(stderr, "bebox: S3 Vision864 requires external BeBox firmware (-rom or -romdump)\n");
        if (resume_file) fclose(resume_file);
        machine_free(&m);
        goto cold_boot_failed;
    }
    const char *mmu_603 = getenv("BEBOX_MMU_603");
    /* Raw ROM dumps also carry legacy diagnostics that use compatibility mode. */
    m.cpu.mmu_603 = m.cpu1.mmu_603 = mmu_603 ? strcmp(mmu_603, "1") == 0 :
        hle || (opt.romdir && *opt.romdir && !opt.romdump);
    m.verbose = opt.verbose;
    m.scsi.verbose = opt.verbose;

    /* -bbvideo adds a second display adapter alongside the default Cirrus. */
    if (opt.bbvideo) {
        if (machine_enable_bbvideo(&m) != 0) {
            fprintf(stderr, "bebox: not enough memory for bbvideo\n");
            if (resume_file) fclose(resume_file);
            machine_free(&m);
            goto cold_boot_failed;
        }
        printf("bebox: bbvideo enabled (16 MB, 2D acceleration)\n");
    }
    machine_set_cpu_model(&m, opt.cpu_603e);
    if (!resume && (hle || (opt.romdir && *opt.romdir && !opt.romdump)))
        m.kbc.clock_hz = m.clock_hz;
    if (opt.voodoo || opt.voodoo1tmu) {
        if (machine_enable_voodoo(&m, opt.voodoo1tmu ? 1u : 2u) != 0) {
            fprintf(stderr, "bebox: cannot register Voodoo PCI function\n");
            if (resume_file) fclose(resume_file);
            machine_free(&m);
            goto cold_boot_failed;
        }
        printf("bebox: Voodoo PCI function enabled (%u TMU configuration)\n",
               m.voodoo_tmu_count);
    }
    /* The snapshot determines PCI hardware on resume. On cold start -tap
     * also enables the adapter, before HLE builds the PCI boot table. */
    if (opt.net || (!resume && opt.tap && *opt.tap)) machine_enable_net(&m);
    m.pci.verbose = opt.verbose;
    int booted_from_disk = 0;
    if (kept_rom) {
        puts("rom: preserved firmware for reset");
    } else if (!resume && !hle && opt.romdump) {
        FILE *f = fopen(opt.romdump, "rb");
        if (!f) {
            fprintf(stderr, "bebox: cannot open %s\n", opt.romdump);
            bebox_report_startup("Could not open the BeBox ROM dump. Choose a ROM in Boot Settings.");
            machine_free(&m);
            goto cold_boot_failed;
        }
        uint8_t *buf = malloc(BEBUS_ROM_SIZE);
        const size_t got = buf ? fread(buf, 1, BEBUS_ROM_SIZE, f) : 0;
        fclose(f);
        if (got == 0) {
            fprintf(stderr, "bebox: %s is empty\n", opt.romdump);
            bebox_report_startup("The BeBox ROM dump is empty. Choose a ROM in Boot Settings.");
            free(buf);
            machine_free(&m);
            goto cold_boot_failed;
        }
        bebus_set_rom(&m.bus, buf, got);
        /* Identify the boot dump by its 24-character nub tag. */
        {
            char nub[25];
            size_t k = 0;
            for (; k < 24 && 0x20 + k < got && buf[0x20 + k]; k++) {
                const unsigned char ch = buf[0x20 + k];
                nub[k] = (ch >= 0x20 && ch < 0x7f) ? (char)ch : '.';
            }
            nub[k] = 0;
            printf("rom: using dump %s (nub '%s')\n", opt.romdump, nub);
        }
        free(buf);
    } else if (!resume && !hle && opt.romdir && *opt.romdir) {
        char nubpath[4096], default_main[4096];
        const int nub_length = snprintf(nubpath, sizeof nubpath, "%s/bootnub.rom", opt.romdir);
        const int main_length = snprintf(default_main, sizeof default_main, "%s/bootmain.rom", opt.romdir);
        if (nub_length < 0 || (size_t)nub_length >= sizeof nubpath ||
            (!opt.bootmain && (main_length < 0 || (size_t)main_length >= sizeof default_main))) {
            fprintf(stderr, "bebox: firmware directory path is too long\n");
            machine_free(&m);
            goto cold_boot_failed;
        }
        const char *mainpath = opt.bootmain ? opt.bootmain : default_main;

        FILE *nf = fopen(nubpath, "rb");
        if (!nf) {
            fprintf(stderr, "cannot open %s\nbootnub.rom missing or wrong size\n", nubpath);
            bebox_report_startup("Could not open bootnub.rom. Locate the ROM folder in Boot Settings.");
            machine_free(&m);
            goto cold_boot_failed;
        }
        uint8_t nub[0x4000];
        const size_t ngot = fread(nub, 1, sizeof nub, nf);
        const int nub_extra = (fgetc(nf) != EOF);
        fclose(nf);
        if (ngot != sizeof nub || nub_extra) {
            fprintf(stderr, "bebox: bootnub.rom missing or wrong size\n");
            bebox_report_startup("bootnub.rom must be 16 KiB. Choose a ROM in Boot Settings.");
            machine_free(&m);
            goto cold_boot_failed;
        }

        FILE *mf = fopen(mainpath, "rb");
        if (!mf) {
            fprintf(stderr, "cannot open %s\n", mainpath);
            bebox_report_startup("Could not open bootmain.rom. Locate the ROM folder in Boot Settings.");
            machine_free(&m);
            goto cold_boot_failed;
        }
        memcpy(m.bus.rom, nub, sizeof nub);
        const size_t main_size = fread(m.bus.rom + sizeof nub, 1, BEBUS_ROM_SIZE - sizeof nub, mf);
        const int bad_main = ferror(mf);
        fclose(mf);
        if (bad_main || !main_size) {
            fprintf(stderr, "cannot read %s\n", mainpath);
            bebox_report_startup("Could not read bootmain.rom. Choose a ROM in Boot Settings.");
            machine_free(&m);
            goto cold_boot_failed;
        }
        m.bus.rom_present = 1;
        printf("rom: %s (%zu bytes)\n", opt.romdir, sizeof nub + main_size);
    } else if (!resume) {
        printf("rom: none, BeOS is booted by the emulator (-hle)\n");
        machine_install_hle_firmware(&m);
    }

    const bebox_disk *retained_disks[SCSI_MAX_ID + 3] = {
        &restart_media.floppy, &restart_media.ide[0], &restart_media.ide[1]
    };
    for (unsigned i = 0; i < SCSI_MAX_ID; ++i)
        retained_disks[3 + i] = &restart_media.scsi.disk[i];
    bebox_disk_reuse reuse = {retained_disks, sizeof retained_disks / sizeof retained_disks[0]};
    if (hardware_trial) m.startup_media = &reuse;
    int media_error = 0, media_in_use = 0;
    const char *failed_media = NULL;
    if (!kept_scsi) {
        for (int i = 0; i < SCSI_MAX_ID; i++) {
            const int result = resume ? native_state_attach_scsi(&m, i, opt.scsi[i], &native_info)
                                      : machine_attach_scsi(&m, i, opt.scsi[i]);
            if (result != 0) { media_error = 1; failed_media = opt.scsi[i]; }
            if (result == MACHINE_MEDIA_IN_USE) media_in_use = 1;
        }
    }
    /* HLE and guest PIO use the same opened media and optical offset.
     * A reset retains these handles even if a disk path has moved. */
    for (unsigned i = 0; i < 2; ++i) {
        if (m.ide[i].present) continue;
        const int result = i == 0 && opt.cdide && *opt.cdide
            ? machine_attach_ide_cd(&m, i, opt.cdide, (uint64_t)opt.cdoffset)
            : machine_attach_ide(&m, i, opt.hd[i]);
        if (result == MACHINE_IDE_TOO_LARGE && !resume && !hardware_trial) {
            bebox_report_startup("The IDE disk exceeds the 128 GiB limit.");
            machine_free(&m);
            goto cold_boot_failed;
        }
        if (result != 0) { media_error = 1; failed_media = i == 0 && opt.cdide ? opt.cdide : opt.hd[i]; }
        if (result == MACHINE_MEDIA_IN_USE) media_in_use = 1;
    }
    m.ide[0].slowide = m.ide[1].slowide = opt.slowide;
    if (restart_media.has_floppy && !hardware_trial) {
        machine_set_floppy_media(&m, &restart_media.floppy);
        restart_media.has_floppy = 0;
    } else {
        const char *floppy = resume ? native_info.floppy : opt.floppy;
        const int result = machine_attach_floppy(&m, floppy);
        if (result != 0) {
            if (result == MACHINE_MEDIA_IN_USE) {
                fprintf(stderr, "fdc: floppy image is already in use: %s\n", floppy);
                media_in_use = 1;
            } else {
                fprintf(stderr, "fdc: cannot open floppy image %s\n", floppy);
            }
            media_error = 1;
            if (!resume && !hardware_trial) {
                machine_free(&m);
                goto cold_boot_failed;
            }
        }
    }

    m.startup_media = NULL;
    if (media_in_use && !resume && !hardware_trial) {
        bebox_report_startup("A disk image is already in use by another mount.");
        machine_free(&m);
        goto cold_boot_failed;
    }
    if (!resume && managed_instance && !hardware_trial && failed_media) {
        char detail[BEBOX_MANAGER_REPORT_CAPACITY];
        const char *name = strrchr(failed_media, '/');
        snprintf(detail, sizeof detail, "Could not open %s. Locate it in instance Settings.",
                 name ? name + 1 : failed_media);
        bebox_report_startup(detail);
        machine_free(&m);
        goto cold_boot_failed;
    }
    if (hardware_trial && media_error) {
        hardware_error = media_in_use ? "A disk image is already in use. Previous settings were restored."
                                      : "A disk image could not be opened. Previous settings were restored.";
        machine_free(&m);
        goto cold_boot_failed;
    }

    /* With no ROM selected, search the configured disks for
     * the HLE kernel automatically. -hle also allows forcing this path. */
    if (!resume && hle && !opt.hle_kernel) {
        const unsigned scsi_count = sizeof opt.scsi / sizeof opt.scsi[0];
        const unsigned ide_count = sizeof opt.hd / sizeof opt.hd[0];
        const unsigned media_count = scsi_count + ide_count;

        bfs_volume vol;
        bfs_inode ki;
        int64_t ino = 0;
        unsigned boot_slot = media_count;
        /* Scan all hard disks before scanning optical media. Within
         * each class it scans SCSI IDs first, then IDE master and slave. */
        for (unsigned pass = 0; pass < 2 && boot_slot == media_count; ++pass) {
            for (unsigned slot = 0; slot < media_count; ++slot) {
                const int scsi = slot < scsi_count;
                const int use_cdide = slot == scsi_count && opt.cdide && *opt.cdide;
                bebox_disk *disk = scsi ? &m.scsi_media[slot] : &m.ide_media[slot - scsi_count];
                if (!disk->fh || (scsi && !m.scsi.tgt[slot].media_present)) continue;
                const int optical = use_cdide || disk->kind == BEBOX_MEDIA_CDROM;
                if (optical == (int)pass && bfs_find_boot(&vol, disk, &ki) == BFS_OK) {
                    boot_slot = slot;
                    booted_from_disk = !optical;
                    break;
                }
            }
        }
        if (boot_slot == media_count) {
            printf("hle: no BeOS volume with beos/system/kernel_joe on the disks\n");
            printf("hle: cannot boot\n");
            const int recover_install = !managed_instance && !disk_only && !hardware_trial && interactive_config_launch && cfg_path &&
                !opt.headless && !opt.noui &&
                opt.seconds < 0 && bebox_disk_writable(&m.scsi_media[0]) &&
                (!opt.scsi[3] || !strcmp(opt.scsi[3], BEBOX_EMPTY_SCSI_CD) || bebox_path_is_cd(opt.scsi[3]));
            machine_free(&m);
            if (recover_install &&
                plat_recover_install_cd(cfg_path, cfg.scsi[3], sizeof cfg.scsi[3]) > 0) {
                opt.scsi[3] = cfg.scsi[3];
                prepared_machine = 1;
                goto cold_boot;
            }
            bebox_report_startup(media_error ? "Check the configured disk or installation image."
                                            : "No bootable BeOS volume was found.");
            goto cold_boot_failed;
        }
        printf("hle: booting from volume '%s'%s\n", vol.sb.name, booted_from_disk ? "" : " (CD)");

        /* Initialize PCI configuration for ROM-free boot. */
        machine_pci_boot_init(&m);

        uint8_t *kbuf = (uint8_t *)malloc(ki.size ? ki.size : 1);
        uint32_t kgot = 0;
        if (!kbuf ||
            bfs_read_file(&vol, &ki, kbuf, ki.size, &kgot) != BFS_OK) {
            printf("hle: kernel_joe: cannot read (%u bytes)\n", ki.size);
            bebox_report_startup("Could not read the BeOS kernel from the boot image.");
            free(kbuf);
            machine_free(&m);
            goto cold_boot_failed;
        }
        printf("hle: kernel_joe: %u bytes from block %lld\n", kgot,
               (long long)ki.inode_num);

        uint8_t *dimg = NULL;
        uint32_t dlen = 0;
        if (opt.hle_data) {
            FILE *df = fopen(opt.hle_data, "rb");
            if (df) {
                fseek(df, 0, SEEK_END);
                const long dn = ftell(df);
                fseek(df, 0, SEEK_SET);
                dimg = (dn > 0) ? malloc((size_t)dn) : NULL;
                if (dimg) dlen = (uint32_t)fread(dimg, 1, (size_t)dn, df);
                fclose(df);
            }
        }

        const machine_boot_bus boot_bus = boot_slot < scsi_count ? MACH_BOOT_SCSI : MACH_BOOT_IDE;
        const unsigned boot_unit = boot_bus == MACH_BOOT_SCSI ? boot_slot : boot_slot - scsi_count;

        const int lrc = machine_load_kernel(&m, kbuf, kgot, dimg, dlen);
        free(dimg);
        const int resident_ok = lrc == 0 && machine_load_kernel_resident(&m, kbuf, kgot) == 0;

        /* The BFS module is optional and links back to the resident kernel. */
        if (resident_ok) {
            bfs_inode bi;
            if (bfs_resolve(&vol, "beos/system/add-ons/kernel/file_systems/bfs",
                            &ino) == BFS_OK &&
                bfs_inode_read(&vol, ino, &bi) == BFS_OK && bi.size) {
                uint8_t *bbuf = (uint8_t *)malloc(bi.size);
                uint32_t bgot = 0;
                if (bbuf &&
                    bfs_read_file(&vol, &bi, bbuf, bi.size, &bgot) == BFS_OK) {
                    if (machine_load_bfs_hle(&m, bbuf, bgot, kbuf, kgot, opt.bfs_data) != 0)
                        printf("hle: bfs module: cannot be placed in memory\n");
                    else
                        m.hle_bfs_loaded = 1;
                }
                free(bbuf);
            }
        }

        free(kbuf);
        if (resident_ok)
            machine_build_boot_params_at(&m, boot_bus, boot_unit, vol.volume_offset,
                                         vol.volume_bytes, vol.partition_id);

        printf("hle: kernel at %08x (TOC %08x), BFS module %s,"
               " %d PCI functions\n",
               m.hle_entry, m.hle_toc,
               m.hle_bfs_loaded ? "loaded" : "missing",
               m.pci_table_funcs);

        if (!resident_ok) {
            if (lrc == 0) fprintf(stderr, "hle: cannot place resident kernel metadata\n");
            bebox_report_startup("Could not load the PowerPC BeOS kernel. Check the boot image.");
            machine_free(&m);
            goto cold_boot_failed;
        }
    }

    if (!resume && hle && opt.hle_kernel) {
        FILE *kf = fopen(opt.hle_kernel, "rb");
        if (!kf) {
            fprintf(stderr, "bebox: cannot open %s\n", opt.hle_kernel);
            machine_free(&m);
            goto cold_boot_failed;
        }
        fseek(kf, 0, SEEK_END);
        const long kn = ftell(kf);
        fseek(kf, 0, SEEK_SET);
        uint8_t *kbuf = (kn > 0) ? malloc((size_t)kn) : NULL;
        const size_t kgot = kbuf ? fread(kbuf, 1, (size_t)kn, kf) : 0;
        fclose(kf);

        uint8_t *dimg = NULL;
        uint32_t dlen = 0;

        if (opt.hle_data) {
            FILE *df = fopen(opt.hle_data, "rb");
            if (df) {
                fseek(df, 0, SEEK_END);
                const long dn = ftell(df);
                fseek(df, 0, SEEK_SET);
                dimg = (dn > 0) ? malloc((size_t)dn) : NULL;
                if (dimg) {
                    dlen = (uint32_t)fread(dimg, 1, (size_t)dn, df);
                }
                fclose(df);
            }
        }

        if (!kgot) {
            fprintf(stderr, "bebox: %s is empty\n", opt.hle_kernel);
            free(kbuf); free(dimg);
            machine_free(&m);
            goto cold_boot_failed;
        }

        /* Keep the SCSI 0 boot descriptor for a manually supplied kernel. */
        if (!opt.hle_boot) machine_pci_boot_init(&m);

        const int lrc = machine_load_kernel(&m, kbuf, kgot, dimg, dlen);
        free(dimg);
        if (lrc != 0 || machine_load_kernel_resident(&m, kbuf, kgot) != 0) {
            if (lrc == 0) fprintf(stderr, "hle: cannot place resident kernel metadata\n");
            free(kbuf);
            machine_free(&m);
            goto cold_boot_failed;
        }

        if (opt.bfs_module) {
            FILE *bf = fopen(opt.bfs_module, "rb");
            if (!bf) {
                fprintf(stderr, "bebox: cannot open %s\n", opt.bfs_module);
            } else {
                fseek(bf, 0, SEEK_END);
                const long bn = ftell(bf);
                fseek(bf, 0, SEEK_SET);
                if (bn > 0) {
                    uint8_t *bbuf = malloc((size_t)bn);
                    if (bbuf && fread(bbuf, 1, (size_t)bn, bf) == (size_t)bn) {
                        if (machine_load_bfs_hle(&m, bbuf, (size_t)bn, kbuf, kgot,
                                         opt.bfs_data) == 0) {
                            printf("bebox: bfs module %s (%ld bytes) at %08x\n",
                                   opt.bfs_module, bn, m.hle_layout.bfs_resident);
                        } else {
                            fprintf(stderr, "bebox: bfs module: cannot be placed in memory\n");
                        }
                    }
                    free(bbuf);
                }
                fclose(bf);
            }
        }
        free(kbuf);
        machine_build_boot_params(&m, MACH_BOOT_SCSI, 0);
    }

    share_vol shv;
    share_reset(&shv);
    g_share = NULL;
    if (opt.share && *opt.share) {
        if (opt.hd[1]) {
            fprintf(stderr, "share: the IDE slave is already used by -hd1, -share ignored\n");
        } else if (share_scan(&shv, opt.share, (unsigned)opt.sharefree) != 0) {
            if (shv.too_many)
                fprintf(stderr, "share: %s has too many entries at its top level"
                                " (%u long name entries, max %u); put them in a sub-directory\n",
                        opt.share, shv.top_entries, SHARE_MAX_TOP_ENTRIES);
            else if (shv.too_large)
                fprintf(stderr, "share: %s is too large for a FAT16 volume (2 GB)\n", opt.share);
            else
                fprintf(stderr, "share: cannot read %s\n", opt.share);
        } else {
            if (shv.is_empty)
                fprintf(stderr, "share: %s is empty or cannot be read\n", opt.share);
            if (share_build(&shv) != 0 ||
                bebox_disk_open_writable_memory(&m.ide_media[1], shv.img_name, shv.img, shv.img_size) != 0) {
                fprintf(stderr, "share: cannot create bebox_share.img\n");
            } else {
                m.ide_media[1].memory_checkpoint_key = shv.checkpoint_key;
                ide_attach(&m.ide[1], &m.ide_media[1]);
                g_share = &shv;
                g_sharefree = (unsigned)opt.sharefree;
                m.ide_selected = !m.ide[0].present;
                share_print_summary(&shv, stdout);
                printf("ide: drive 1: %s, %llu sectors (%zu MB)\n",
                       shv.img_name, (unsigned long long)m.ide_media[1].blocks,
                       shv.img_size / 1048576);
            }
        }
    }

    if (resume) {
        const int restored = media_error ? NATIVE_LOAD_MEDIA_MISMATCH
                                         : native_state_load_result(resume_file, &m, &native_info);
        if (restored != 0) {
            fclose(resume_file);
            resume_file = NULL;
            const int failure = media_error ? BEBOX_RESUME_MEDIA_UNAVAILABLE :
                restored == NATIVE_LOAD_MEDIA_MISMATCH ? BEBOX_RESUME_MEDIA_MISMATCH : BEBOX_RESUME_CORRUPT;
            const char *reason = media_error ? "unavailable media" :
                restored == NATIVE_LOAD_MEDIA_MISMATCH ? "mismatched media" : "invalid state";
            fprintf(stderr, "state: cannot restore %s (%s)\n", resume_path, reason);
            machine_free(&m);
            share_free(&shv);
            if (required_resume) return instance_resume ? failure : 1;
            puts("state: starting with the configured hardware");
            opt = startup_options;
            resume = 0;
            initial_budget = opt.seconds < 0 ? UINT64_MAX :
                (uint64_t)(opt.seconds * (opt.cpu_603e ? BEBUS_CLOCK_HZ_603E : BEBUS_CLOCK_HZ_603));
            remaining_budget = initial_budget;
            goto cold_boot;
        }
        if (!m.bus.rom_present) machine_install_hle_firmware(&m);
    }
    /* Native saves carry their scheduler setting unless the CLI overrides it. */
    if (!resume || opt.slice_explicit)
        m.slice_clocks = opt.slice_clocks > 0 ? (uint32_t)opt.slice_clocks : 0;
    m.disable_ide_shortcut = !m.slice_clocks || opt.slowide;
    if (opt.verbose || opt.slice_explicit) {
        if (m.slice_clocks)
            fprintf(stderr, "bebox: slice rotation, %u clocks per CPU\n",
                    (unsigned)m.slice_clocks);
        else
            fputs("bebox: instruction stepping\n", stderr);
    }
    if (bebox_open_backends(&opt, &m, restarted) != 0) {
        if (resume_file) fclose(resume_file);
        hardware_error = "Could not open the configured network or serial backend.";
        bebox_report_startup(hardware_error);
        g_share = NULL;
        machine_free(&m);
        share_free(&shv);
        if (instance_resume && resume) return BEBOX_RESUME_BACKEND_FAILED;
        goto cold_boot_failed;
    }
    if (g_net) m.net_pump = bebox_net_pump;
    if (hardware_trial) {
        if (opt.share && opt.share[0] && (!g_share || !shv.root_bound)) {
            hardware_error = "Could not mount the shared folder. Previous settings were restored.";
            g_share = NULL;
            machine_free(&m);
            share_free(&shv);
            goto cold_boot_failed;
        }
        if (g_live_config &&
            bebox_setup_save_hardware_settings(g_live_config, &g_hardware_pending) != 0) {
            hardware_error = "The settings file could not be saved. Previous settings were restored.";
            machine_free(&m);
            share_free(&shv);
            goto cold_boot_failed;
        }
        bebox_release_restart_media(&restart_media);
        g_hardware = g_hardware_pending;
        apply_hardware_settings(&opt, &g_hardware);
        hardware_trial = 0;
        puts("settings: hardware settings applied");
    } else {
        g_hardware = hardware_settings(&opt, &m);
    }
    g_can_suspend = !media_error && (!g_share || shv.checkpoint_key);
    g_input_epoch_clocks = m.run_clocks;
    g_input_prior_clocks = total_clocks;
    if (opt.hook) {
        m.hook_enabled = 1;
        m.hook_pc = hook_pc;
        m.hook_register = hook_register;
        m.hook_value = hook_value;
    }
    if (g_dump_at.file && !g_dump_at.attempted) {
        m.dump_pc = g_dump_at.pc;
        m.dump_instruction = bebox_dump_instruction;
    }
    if (g_romtrace.file) {
        memset(g_romtrace.previous, 0, sizeof g_romtrace.previous);
        memset(g_romtrace.visited, 0, sizeof g_romtrace.visited);
        memset(g_romtrace.started, 0, sizeof g_romtrace.started);
        if (romtrace_room(1))
            fprintf(g_romtrace.file, "romtrace: nub '%.24s'\n", (char *)m.bus.rom + 0x20);
        m.cpu.bus.memory_trace = m.cpu1.bus.memory_trace = bebox_romtrace_memory;
    }
    if (g_trace.enabled || g_romtrace.file) {
        m.cpu.bus.instruction_trace = m.cpu1.bus.instruction_trace = bebox_trace_instruction;
        m.tracing = g_romtrace.file || !g_trace.waiting;
    }
    if (opt.hold_f1 > 0 && !resume && !restarted)
        m.hold_f1_clocks = (uint64_t)(opt.hold_f1 * m.clock_hz);

    /* Capture kernel dprintf and KDL output from ports without explicit backends. */
    FILE *serial_fp = NULL;
    if (opt.serial) {
        serial_fp = fopen(opt.serial, restarted ? "ab" : "wb");
        if (!serial_fp) {
            fprintf(stderr, "bebox: cannot create %s\n", opt.serial);
        } else {
            for (unsigned i = 0; i < 4; ++i)
                if (!opt.serial_port[i] || !*opt.serial_port[i]) m.uart[i].log_fp = serial_fp;
            printf("bebox: serial output to %s\n", opt.serial);
        }
    }

    if (opt.stoponpanic) {
        g_panic.interactive = !opt.headless && !opt.noui && opt.seconds < 0;
        for (unsigned i = 0; i < 4; i++) {
            if (g_bridge_available && i == GUEST_BRIDGE_UART) continue;
            m.uart[i].tx_observer = bebox_serial_panic;
            m.uart[i].tx_user = &m;
        }
    }

    printf("bebox: machine ready: %u MB RAM, pc=%08x\n",
           m.ram_mb, m.cpu.pc);
    if (hardware_error) {
        plat_video_offer("Hardware settings",
                         hardware_error, "OK", NULL, NULL);
        hardware_error = NULL;
    }

    plat_input_set_sink(&m.kbc, bebox_kbc_sink);
    plat_input_set_mouse_sink(&m.kbc, bebox_mouse_sink);
    if (g_live_enabled) plat_input_set_host_key(&m, bebox_host_key);
    m.poll_input = bebox_poll_input;
    const char *keys = restarted ? NULL : getenv("BEBOX_KEYS");
    if (keys && plat_input_script_load(keys) != 0)
        fprintf(stderr, "bebox: cannot parse BEBOX_KEYS=%s\n", keys);


    /* -noui still opens a guest window. Headless frame capture stays offscreen. */
    if (!opt.headless) {
        g_ui_rows = opt.noui ? 0 : HOST_UI_ROWS;
        if (g_ui_rows) plat_input_set_host_action(&m, bebox_host_action);
        if (g_ui_rows && opt.seconds < 0) {
            if (!resume && !restarted && !prepared_machine && !opt.nosplash)
                bebox_show_welcome(cfg_path);
        }
        m.present_frame = bebox_present_frame;
    } else if (g_flip_shot.path && m.voodoo_tmu_count) {
        m.voodoo.buffer_swapped = bebox_capture_flip;
        m.voodoo.buffer_swapped_user = &m;
    }

    bebox_install_stop_handlers();

    /* A timed recording has its own guest-clock consumer, even with -nosound. */
    g_audio_volume = g_live.volume;
    if (!restarted && opt.wav && *opt.wav && (opt.seconds >= 0 || !opt.nosound)) {
        if (wav_open(&g_wav, opt.wav) == 0) {
            g_capture_simulated_audio = opt.seconds >= 0;
            atexit(bebox_close_wav);
            if (opt.verbose) printf("bebox: recording sound to %s\n", opt.wav);
        } else {
            fprintf(stderr, "sound: cannot create %s\n", opt.wav);
            g_wav.failed = 1;
        }
    }
    if (g_capture_simulated_audio) {
        m.audio_tick = bebox_capture_audio;
        m.audio_tick_hz = CAPTURE_HZ;
        m.audio_session_clocks = total_clocks;
    }
    bebox_set_host_audio(&m);

    /* KDL polls the UART for input and can stall boot. BEBOX_SERIAL_IN queues
     * hex bytes for it, for example "6b 64 65 62 75 67 0d" for "kdebug\r". */
    {
        const char *sin = restarted ? NULL : getenv("BEBOX_SERIAL_IN");
        if (sin && *sin) {
            static uint8_t rxbuf[4096];
            int n = 0;
            const char *p = sin;
            while (*p && n < (int)sizeof(rxbuf)) {
                while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'
                       || *p == ',' || *p == ':') p++;
                if (!*p) break;
                char *end = NULL;
                unsigned long v = strtoul(p, &end, 16);
                if (end == p) { p++; continue; }
                rxbuf[n++] = (uint8_t)(v & 0xffu);
                p = end;
            }
            if (n > 0) {
                for (int i = 0; i < 4; i++)
                    machine_uart_set_rx_script(&m, (unsigned)i, rxbuf, n);
                printf("bebox: serial input %d bytes\n", n);
            }
        }
    }

    if (g_manager_notify_fd >= 0 && g_live_enabled) {
        bebox_present_frame(&m);
        if (!plat_video_window_ready()) {
            fputs("bebox: could not open the guest display\n", stderr);
            bebox_report_startup("The guest display could not open. See its run.log.");
            if (resume_file) fclose(resume_file);
            if (serial_fp) fclose(serial_fp);
            plat_audio_close();
            machine_free(&m);
            share_free(&shv);
            goto cold_boot_failed;
        }
    }
    if (resume_file) {
        if (instance_resume || !explicit_resume) consume_default_snapshot(resume_file);
        fclose(resume_file);
        resume_file = NULL;
        printf("state: resumed native checkpoint %s\n", resume_path);
    }
    if (try_pending) {
        if (bebox_setup_finish_pending(cfg_path, 1) != 0) {
            bebox_report_startup("Could not save the trial configuration. The previous settings are available.");
            plat_audio_close();
            if (serial_fp) fclose(serial_fp);
            machine_free(&m);
            share_free(&shv);
            goto cold_boot_failed;
        }
        try_pending = 0;
        puts("settings: pending hardware applied");
    }
    bebox_report_startup(NULL);
    int saved_checkpoint = 0;
run_machine:
    if (opt.seconds != 0) {
        g_interactive_pacing = opt.seconds < 0;
        g_pacing_active = 0;
        bebox_reset_pacing(&m);
        const uint32_t t_start = plat_ticks_ms();
        const uint64_t done = machine_run(&m, remaining_budget);
        total_clocks += done;
        if (g_capture_simulated_audio) bebox_capture_audio(&m, total_clocks);
        if (initial_budget != UINT64_MAX)
            remaining_budget = total_clocks < initial_budget ? initial_budget - total_clocks : 0;
        const char *restart_error = NULL;
        if (m.restart_requested) g_power_off_requested = 0;
        if ((m.restart_requested || g_power_off_requested) && !g_stop_requested) {
            if (bebox_sync_machine_disks(&m) != 0)
                restart_error = "Could not sync the disk images. The guest is still running.";
            else if (m.ide_media[1].memory_changed && share_writeback(&shv, stdout) != 0)
                restart_error = "Could not save the shared folder. The guest is still running.";
            else if (bebox_save_nvram(&m.rtc) != 0)
                restart_error = "Could not save NVRAM. The guest is still running.";
        }
        if (restart_error) {
            fprintf(stderr, "bebox: %s\n", restart_error);
            const char *title = g_power_off_requested ? "Could not power off" : "Could not restart";
            m.stop = m.restart_requested = 0;
            g_hardware_restart = g_power_off_requested = 0;
            if (g_live_enabled)
                (void)plat_video_offer(title, restart_error, "OK", NULL, NULL);
            plat_audio_pause(g_paused);
            if (!g_stop_requested && remaining_budget) goto run_machine;
        }
        if ((m.restart_requested || g_power_off_requested) && !g_stop_requested) {
            const int power_off = g_power_off_requested;
            if (power_off) puts("bebox: powered off");
            else puts(m.bus.rom_present ? "rom: restart" : "hle: restart");
            plat_audio_close();
            if (serial_fp) fclose(serial_fp);
            bebox_close_backends();
            plat_input_reset();
            memset(&g_panic, 0, sizeof g_panic);
            g_flip_shot.width = 0;
            g_paused = g_host_audio_enabled = 0;
            bebox_retain_restart_media(&restart_media, &m, !power_off, 1);
            machine_free(&m);
            share_free(&shv);
            resume = 0;
            restarted = 1;
            g_power_off_requested = 0;
            if (g_hardware_restart) {
                g_hardware_restart = 0;
                hardware_trial = 1;
                rollback_options = opt;
                apply_hardware_settings(&opt, &g_hardware_pending);
            }
            if (power_off && !bebox_wait_for_power()) {
                bebox_release_restart_media(&restart_media);
                plat_video_close();
                if (g_wav.fp) {
                    bebox_close_wav();
                    if (g_wav.failed) fprintf(stderr, "sound: cannot complete %s\n", opt.wav);
                }
                plat_input_script_load("");
                plat_log_flush();
                return g_wav.failed ? 1 : 0;
            }
            goto cold_boot;
        }
        if (g_suspend_requested) {
            g_suspend_requested = 0;
            g_paused = 1;
            plat_audio_pause(1);
            int result;
            do {
                result = g_can_suspend ? native_state_save(default_snapshot_path, &m)
                                       : NATIVE_SAVE_FAILED;
                if (result == NATIVE_SAVE_OK) {
                    printf("state: machine suspended in %s\n", default_snapshot_path);
                    saved_checkpoint = 1;
                    break;
                }
                const char *message = result == NATIVE_SAVE_DIRECTORY_UNSYNCED
                    ? "The checkpoint was replaced, but its directory could not be synced."
                    : "The checkpoint could not be saved. The guest is paused.";
                fprintf(stderr, "state: cannot suspend to %s: %s\n", default_snapshot_path, message);
                result = plat_video_offer_until("Could not suspend Blink603", message,
                                                "Retry", "Continue", bebox_interrupted);
            } while (result == 1 && !g_stop_requested);
            if (!saved_checkpoint && !g_stop_requested) {
                g_paused = result < 0;
                m.stop = 0;
                plat_audio_pause(g_paused);
                if (g_paused) bebox_poll_input(&m);
                goto run_machine;
            }
        }
        const double emulated_s = (double)total_clocks / m.clock_hz;
        printf("bebox: ran %llu instructions in %.2f emulated s\n",
               (unsigned long long)total_clocks, emulated_s);

        /* Both CPUs count instructions independently. Subtract their idle
         * instructions in the same units and divide by elapsed host time. */
        {
            const uint64_t total = m.cpu.insn_count + m.cpu1.insn_count;
            const uint64_t idle = m.cpu.idle_insns + m.cpu1.idle_insns;
            const uint64_t busy = (total > idle) ? (total - idle) : 0;
            const double host_s =
                (double)(plat_ticks_ms() - t_start) / 1000.0;
            printf("cpus: %.0f M instructions outside the idle loop,"
                   " %.1f M/s of host time\n",
                   (double)busy / 1e6,
                   host_s > 0.0 ? ((double)busy / 1e6) / host_s : 0.0);
        }
        printf("bebox: io %llu reads / %llu writes, %llu / %llu unmapped\n",
               (unsigned long long)m.io_stats.io_reads,
               (unsigned long long)m.io_stats.io_writes,
               (unsigned long long)m.io_stats.io_unmapped_reads,
               (unsigned long long)m.io_stats.io_unmapped_writes);
        printf("bebox: cpu0 pc=%08x msr=%08x\n", m.cpu.pc, m.cpu.msr);
        printf("bebox: pic0 icw1=%02x icw2=%02x imr=%02x init=%d\n",
               m.pic.pic[0].icw1, m.pic.pic[0].icw2,
               m.pic.pic[0].imr, m.pic.pic[0].init);
        printf("bebox: pit ch0 divisor=0x%04x mode=%u\n",
               m.pit.ch[0].divisor, m.pit.ch[0].mode);
        for (int i = 0; i < 2; i++)
            if (m.ide[i].present)
                printf("bebox: ide%d status=%02x cmd=%02x\n",
                       i, m.ide[i].status, m.ide[i].cmd);
        if (opt.verbose) machine_dump_state(&m);
    } else {
        printf("bebox: -seconds 0, initialization only\n");
    }

    if (serial_fp) {
        printf("bebox: serial tx: %llu %llu %llu %llu bytes\n",
               (unsigned long long)m.uart[0].tx_bytes,
               (unsigned long long)m.uart[1].tx_bytes,
               (unsigned long long)m.uart[2].tx_bytes,
               (unsigned long long)m.uart[3].tx_bytes);
        fclose(serial_fp);
        for (int i = 0; i < 4; i++) m.uart[i].log_fp = NULL;
    }

    /* -shot uses the same display routing as the live output. */
    if (opt.shot && !g_flip_shot.path) {
        display_mode mode;
        if (current_display(&m, &mode) != 0)
            fprintf(stderr, "bebox: -shot: no video mode set\n");
        else if (display_write_ppm(&m, &mode, opt.shot) != 0)
            fprintf(stderr, "bebox: -shot: cannot write %s\n", opt.shot);
        else
            printf("bebox: shot %s, %ux%u %u bpp\n", opt.shot,
                   mode.width, mode.height, mode.bpp);
    }

    if (opt.dumpram) {
        if (!m.bus.ram || !m.bus.ram_size) {
            fprintf(stderr, "bebox: -dumpram: no RAM\n");
        } else {
            FILE *rf = fopen(opt.dumpram, "wb");
            if (!rf) {
                fprintf(stderr, "bebox: -dumpram: cannot write %s\n", opt.dumpram);
            } else {
                const size_t n = fwrite(m.bus.ram, 1, m.bus.ram_size, rf);
                fclose(rf);
                if (n != m.bus.ram_size)
                    fprintf(stderr, "bebox: -dumpram: short write to %s\n", opt.dumpram);
                else
                    printf("bebox: ram %s, %u bytes\n", opt.dumpram,
                           (unsigned)m.bus.ram_size);
            }
        }
    }

    /* Shut down audio and video before freeing the machine they read from. */
    plat_audio_close();
    if (opt.verbose) {
        printf("bebox: audio volume %d%%, %u callback(s)\n",
               g_audio_volume, g_audio_calls);
    }
    if (g_wav.fp) {
        const uint32_t rec = wav_close(&g_wav);
        if (g_wav.failed) fprintf(stderr, "sound: cannot complete %s\n", opt.wav);
        if (opt.verbose)
            printf("bebox: wav %s, %u frames (%.2f s)\n",
                   opt.wav, rec, (double)rec / (double)PLAT_AUDIO_RATE);
    }
    plat_video_close();
    plat_input_script_load("");
    plat_input_reset();

    bebox_close_backends();

    int exit_status = g_wav.failed ? 1 : 0;
    if (g_dump_at.failed) {
        fprintf(stderr, "dumpat: cannot write %s\n", g_dump_at.file);
        exit_status = 1;
    }
    if (g_flip_shot.path && !g_flip_shot.saved) {
        fprintf(stderr, "bebox: could not capture Voodoo flips %lu through %lu in %s\n",
                g_flip_shot.first, g_flip_shot.last, g_flip_shot.path);
        exit_status = 1;
    }
    if (opt.suspend && !saved_checkpoint) {
        const int result = g_can_suspend ? native_state_save(default_snapshot_path, &m)
                                         : NATIVE_SAVE_FAILED;
        saved_checkpoint = result != NATIVE_SAVE_FAILED;
        if (result == NATIVE_SAVE_OK) {
            printf("state: machine suspended in %s\n", default_snapshot_path);
        } else {
            fprintf(stderr, "state: cannot suspend to %s%s\n", default_snapshot_path,
                    saved_checkpoint ? " (checkpoint replaced but directory sync failed)" : "");
            exit_status = 1;
        }
    }
    if (!saved_checkpoint && m.ide_media[1].memory_changed && share_writeback(&shv, stdout) != 0) {
        fprintf(stderr, "share: could not merge all guest changes\n");
        bebox_preserve_share(&shv);
        exit_status = 1;
    }
    if (bebox_save_nvram(&m.rtc) != 0) exit_status = 1;
    machine_free(&m);
    share_free(&shv);

    plat_log_flush();
    return exit_status;

cold_boot_failed:
    bebox_close_backends();
    if (hardware_trial) {
        if (!hardware_error)
            hardware_error = "The new machine could not start. Previous settings were restored.";
        fprintf(stderr, "settings: %s\n", hardware_error);
        hardware_trial = 0;
        opt = rollback_options;
        goto cold_boot;
    }
    bebox_release_restart_media(&restart_media);
    plat_video_close();
    return 1;
}
