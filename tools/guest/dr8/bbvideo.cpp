// Native BeOS DR8 graphics add-on for the Blink603 framebuffer.
#include <OS.h>
#include <PCI.h>
#include <GraphicsCard.h>

enum { ID, WIDTH, HEIGHT, DEPTH, PITCH, ENABLE, START, VRAM, PALETTE_INDEX, PALETTE_RGB, CAPS };
static volatile uchar *ports;
static void *pixels;
static pci_info primary, video;
static long primaryCommand, videoCommand, videoBar;

struct Mode {
    ulong mask;
    short width, height, bits;
};

#define RES(w,h) { B_8_BIT_##w##x##h, w, h, 8 }, { B_32_BIT_##w##x##h, w, h, 32 }
static const Mode modes[] = {
    RES(640,480), RES(800,600), RES(1024,768), RES(1152,900), RES(1280,1024), RES(1600,1200)
};
static const Mode *current;

static void logLine(const char *s)
{
    while (*s) ports[15] = *s++;
    ports[15] = 10;
}

static void put(uchar index, ulong value)
{
    ports[0] = index;
    __eieio();
    for (int i = 1; i <= 4; ++i) {
        ports[i] = (uchar)value;
        value >>= 8;
    }
    __eieio();
}

static ulong get(uchar index)
{
    ports[0] = index;
    __eieio();
    ulong value = 0;
    for (int i = 4; i; --i) value = (value << 8) | ports[i];
    return value;
}

static long config(pci_info *p, long offset, long size)
{
    return read_pci_config(p->bus, p->device, p->function, offset, size);
}

static void configure(pci_info *p, long offset, long size, long value)
{
    write_pci_config(p->bus, p->device, p->function, offset, size, value);
}

static void restore()
{
    put(ENABLE, 0);
    configure(&video, 4, 2, videoCommand & ~2);
    configure(&video, 16, 4, videoBar);
    configure(&video, 4, 2, videoCommand);
    configure(&primary, 4, 2, primaryCommand);
    pixels = 0;
}

// DR8 maps only the boot display's PCI memory window into app_server.
// Keep its VGA I/O available and let bbvideo decode that window while open.
static long openCard(graphics_card_spec *spec)
{
    if (pixels || !spec || !spec->io_base || !spec->screen_base ||
        spec->vendor_id != 0x1013 || spec->device_id != 0xa8) return B_ERROR;
    int found = 0;
    pci_info p;
    for (int i = 0; i < 32 && get_nth_pci_info(i, &p) >= 0; ++i) {
        if (p.vendor_id == 0xbebe && p.device_id == 1) {
            video = p;
            found |= 1;
        }
        if (p.vendor_id == spec->vendor_id && p.device_id == spec->device_id &&
            p.u.h0.base_registers[0] == (ulong)spec->screen_base) {
            primary = p;
            found |= 2;
        }
    }
    if (found != 3 || primary.u.h0.base_register_sizes[0] != 0x01000000 ||
        video.u.h0.base_register_sizes[0] != 0x01000000) return B_ERROR;
    ports = (volatile uchar *)spec->io_base + 0xbb0;
    if (get(ID) != 0x42425631 || get(VRAM) != 0x01000000) return B_ERROR;
    primaryCommand = config(&primary, 4, 2);
    videoCommand = config(&video, 4, 2);
    videoBar = config(&video, 16, 4);
    long base = config(&primary, 16, 4) & 0xff000000;
    if (!base || !(primaryCommand & 2)) return B_ERROR;
    configure(&video, 4, 2, videoCommand & ~2);
    configure(&primary, 4, 2, primaryCommand & ~2);
    configure(&video, 16, 4, base);
    configure(&video, 4, 2, videoCommand | 2);
    if ((config(&video, 16, 4) & 0xff000000) != base || !(config(&video, 4, 2) & 2) ||
        (config(&primary, 4, 2) & 2)) {
        logLine("DR8: PCI mapping failed");
        restore();
        return B_ERROR;
    }
    pixels = spec->screen_base;
    current = &modes[0];
    logLine("DR8: bbvideo mapped");
    return B_NO_ERROR;
}

// The register trigger is synchronous. Publish the complete command before
// ringing it, including the two optional cursor planes in the same VRAM page.
static long submit(ulong op, long a = 0, long b = 0, long c = 0, long d = 0,
                   ulong e = 0, long f = 0, long g = 0, long h = 0, long j = 0, long k = 0)
{
    volatile ulong *page = (volatile ulong *)((uchar *)pixels + 0xfff000);
    page[0] = op;
    page[1] = a; page[2] = b; page[3] = c; page[4] = d; page[5] = e;
    page[6] = f; page[7] = g; page[8] = h; page[9] = j; page[10] = k;
    __eieio();
    ports[5] = 0;
    __eieio();
    return B_NO_ERROR;
}

static long cursor(uchar *xorBits, uchar *andBits, long w, long h, long x, long y)
{
    if (!andBits || !xorBits || w < 1 || h < 1 || w > 64 || h > 64) return B_ERROR;
    volatile uchar *dst = (volatile uchar *)pixels + 0xfff100;
    long bytes = ((w + 7) / 8) * h;
    for (long i = 0; i < bytes; ++i) {
        dst[i] = andBits[i];
        dst[bytes + i] = xorBits[i];
    }
    return submit(5, w, h, x, y);
}

static long move(long x, long y) { return submit(6, x, y); }
static long show(bool on) { return submit(7, on); }
static long fill8(long l, long t, long r, long b, uchar index) { return submit(1, l, t, r, b, index); }
static long fill32(long l, long t, long r, long b, ulong color) { return submit(1, l, t, r, b, color); }
static long invert(long l, long t, long r, long b) { return submit(3, l, t, r, b); }
static long copyRect(long x, long y, long dx, long dy, long w, long h)
{
    return submit(2, x, y, dx, dy, w, h);
}

static long line8(long x1, long x2, long y1, long y2, uchar index, bool clip,
                  short l, short t, short r, short b)
{
    return submit(4, x1, y1, x2, y2, index, clip, l, t, r, b);
}

static long line32(long x1, long x2, long y1, long y2, ulong color, bool clip,
                   short l, short t, short r, short b)
{
    return submit(4, x1, y1, x2, y2, color, clip, l, t, r, b);
}

#pragma export on
long control_graphics_card(ulong command, void *data)
{
    if (command == B_OPEN_GRAPHICS_CARD) return openCard((graphics_card_spec *)data);
    if (!pixels) return B_ERROR;
    unsigned i;
    switch (command) {
    case B_CLOSE_GRAPHICS_CARD:
        restore();
        break;
    case B_GET_GRAPHICS_CARD_INFO: {
        graphics_card_info *info = (graphics_card_info *)data;
        info->version = 2;
        info->id = 0;
        info->frame_buffer = pixels;
        info->rgba_order[0] = 'a';
        info->rgba_order[1] = 'r';
        info->rgba_order[2] = 'g';
        info->rgba_order[3] = 'b';
        info->flags = 0;
        info->bits_per_pixel = current->bits;
        info->bytes_per_row = current->width * (current->bits / 8);
        info->width = current->width;
        info->height = current->height;
        break;
    }
    case B_GET_GRAPHICS_CARD_HOOKS: {
        graphics_card_hook *hooks = (graphics_card_hook *)data;
        for (i = 0; i < B_HOOK_COUNT; ++i) hooks[i] = 0;
        ulong caps = get(CAPS);
        if (caps & 2) {
            hooks[0] = (graphics_card_hook)cursor;
            hooks[1] = (graphics_card_hook)move;
            hooks[2] = (graphics_card_hook)show;
        }
        if (caps & 1) {
            hooks[3] = (graphics_card_hook)line8;
            hooks[4] = (graphics_card_hook)line32;
            hooks[5] = (graphics_card_hook)fill8;
            hooks[6] = (graphics_card_hook)fill32;
            hooks[7] = (graphics_card_hook)copyRect;
            hooks[11] = (graphics_card_hook)invert;
        }
        break;
    }
    case B_GET_SCREEN_SPACES:
        *(ulong *)data = 0;
        for (i = 0; i < sizeof modes / sizeof modes[0]; ++i) *(ulong *)data |= modes[i].mask;
        break;
    case B_CONFIG_GRAPHICS_CARD: {
        graphics_card_config *cfg = (graphics_card_config *)data;
        for (i = 0; i < sizeof modes / sizeof modes[0]; ++i) {
            if (cfg->space != modes[i].mask) continue;
            current = &modes[i];
            put(ENABLE, 0);
            put(WIDTH, current->width);
            put(HEIGHT, current->height);
            put(DEPTH, current->bits);
            put(START, 0);
            put(ENABLE, 1);
            logLine("DR8: display enabled");
            return B_NO_ERROR;
        }
        return B_ERROR;
    }
    case B_SET_INDEXED_COLOR: {
        indexed_color *c = (indexed_color *)data;
        put(PALETTE_INDEX, c->index);
        put(PALETTE_RGB, ((ulong)c->color.red << 16) | ((ulong)c->color.green << 8) | c->color.blue);
        break;
    }
    case B_GET_REFRESH_RATES: {
        refresh_rate_info *r = (refresh_rate_info *)data;
        r->min = r->max = r->current = 60;
        break;
    }
    default:
        return B_ERROR;
    }
    return B_NO_ERROR;
}
#pragma export off
