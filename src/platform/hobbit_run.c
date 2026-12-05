#include "platform/hobbit_run.h"
#include "platform/host_ui.h"
#include "platform/plat.h"
#include "platform/serial_backend.h"
#include "hobbit/hobbit.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    blink_hobbit *guest;
    const hobbit_run_options *options;
    FILE *serial;
    plat_serial *ports[2];
    char floppy[4096];
    int stop, restart, paused, fast, windowed;
    const char *screenshot_notice;
    uint64_t screenshot_expiry;
} hobbit_host;

static int hobbit_key(void *user, uint8_t byte)
{
    return blink_hobbit_key(user, byte);
}

static int hobbit_mouse(void *user, int x, int y, unsigned buttons)
{
    return blink_hobbit_mouse(user, x, y, buttons);
}

static void hobbit_tx(void *user, unsigned port, uint8_t byte)
{
    hobbit_host *host = user;
    if (port >= 2) return;
    if (host->ports[port]) plat_serial_tx(host->ports[port], byte);
    else if (host->serial && !host->options->serial_port[port])
        fputc(byte, host->serial);
}

static int hobbit_rx(void *user, unsigned port, uint8_t *byte)
{
    hobbit_host *host = user;
    return port < 2 && host->ports[port] && plat_serial_rx(host->ports[port], byte);
}

static int hobbit_set_floppy(void *user, unsigned id, const char *path, char *error, size_t size)
{
    hobbit_host *host = user;
    (void)id;
    if (path && strlen(path) >= sizeof host->floppy) {
        snprintf(error, size, "The floppy image path is too long.");
        return -1;
    }
    if (blink_hobbit_floppy(host->guest, path, error, size) != 0) return -1;
    snprintf(host->floppy, sizeof host->floppy, "%s", path ? path : "");
    return 0;
}

static int write_shot(blink_hobbit *guest, FILE *file)
{
    unsigned w, h;
    const uint32_t *frame;
    if (!blink_hobbit_frame(guest, &w, &h, &frame) || !w || !h || w > 2048 || h > 2048) {
        errno = ENODATA;
        return -1;
    }
    if (fprintf(file, "P6\n%u %u\n255\n", w, h) < 0) return -1;
    uint8_t row[2048 * 3];
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            const uint32_t pixel = frame[(size_t)y * w + x];
            row[3 * x] = (uint8_t)(pixel >> 16);
            row[3 * x + 1] = (uint8_t)(pixel >> 8);
            row[3 * x + 2] = (uint8_t)pixel;
        }
        if (fwrite(row, 3, w, file) != w) return -1;
    }
    return 0;
}

static int save_shot(blink_hobbit *guest, const char *path)
{
    const char suffix[] = ".blink603-shot.XXXXXX";
    const char *slash = strrchr(path, '/');
    const size_t directory = slash ? (size_t)(slash - path) + 1 : 0;
    char *temporary = malloc(directory + sizeof suffix);
    if (!temporary) return -1;
    memcpy(temporary, path, directory);
    memcpy(temporary + directory, suffix, sizeof suffix);

    const int fd = mkstemp(temporary);
    if (fd < 0) {
        const int saved_errno = errno;
        free(temporary);
        errno = saved_errno;
        return -1;
    }

    int result = -1;
    FILE *file = fdopen(fd, "wb");
    if (file) {
        result = write_shot(guest, file);
        const int write_error = errno;
        if (fclose(file) != 0) result = -1;
        else if (result != 0) errno = write_error;
    } else {
        const int open_error = errno;
        close(fd);
        errno = open_error;
    }
    if (result == 0) result = rename(temporary, path);

    const int saved_errno = errno;
    if (result != 0) unlink(temporary);
    free(temporary);
    errno = saved_errno;
    return result;
}

static void hobbit_host_action(void *user, host_ui_action action)
{
    hobbit_host *host = user;
    switch (action) {
    case HOST_UI_PAUSE:
        host->paused = !host->paused;
        break;
    case HOST_UI_SETTINGS:
    case HOST_UI_HARDWARE: {
        bebox_live_settings runtime = {.fast = host->fast};
        const int result = plat_run_session_settings(host->options->config, &runtime,
            action == HOST_UI_SETTINGS, host->options->interrupted);
        if (result == 1) host->fast = runtime.fast;
        if (result == -2) host->stop = 1;
        break;
    }
    case HOST_UI_SPEED:
        host->fast = !host->fast;
        break;
    case HOST_UI_RESET:
        host->restart = 1;
        break;
    case HOST_UI_POWER:
        host->stop = 1;
        break;
    case HOST_UI_FULLSCREEN:
        plat_video_toggle_fullscreen();
        break;
    case HOST_UI_ABOUT:
        if (plat_video_about(host->options->interrupted) == -2) host->stop = 1;
        break;
    case HOST_UI_COPY_SCREENSHOT: {
        unsigned width, height;
        const uint32_t *frame;
        if (!blink_hobbit_frame(host->guest, &width, &height, &frame))
            host->screenshot_notice = "No guest frame to capture";
        else
            host->screenshot_notice = plat_video_copy_screenshot(frame, width, height) == 0
                ? "Screenshot copied" : "Could not copy screenshot";
        host->screenshot_expiry = plat_ticks_ns() + UINT64_C(3000000000);
        printf("hobbit: %s\n", host->screenshot_notice);
        break;
    }
    case HOST_UI_SCREENSHOT: {
        char path[48];
        for (unsigned i = 1; i <= 9999; ++i) {
            snprintf(path, sizeof path, "hobbit_%04u.ppm", i);
            FILE *file = fopen(path, "wbx");
            if (!file && errno == EEXIST) continue;
            if (!file) break;
            const int result = write_shot(host->guest, file);
            if (fclose(file) != 0 || result != 0) unlink(path);
            else printf("hobbit: shot %s\n", path);
            break;
        }
        break;
    }
    case HOST_UI_FLOPPY: {
        const plat_cd_slot slot = {.id = 1, .mounted = *host->floppy ? host->floppy : NULL};
        if (plat_run_cd_picker(&slot, 1, hobbit_set_floppy, host,
                               host->options->interrupted, 1) == -2)
            host->stop = 1;
        break;
    }
    default:
        break;
    }
}

static int hobbit_host_key(void *user, plat_host_key key)
{
    hobbit_host *host = user;
    if (key == PLAT_HOST_CLOSE) host->stop = 1;
    else if (key == PLAT_HOST_SPEED) host->fast = !host->fast;
    else if (key == PLAT_HOST_FULLSCREEN) plat_video_toggle_fullscreen();
    else return 0;
    return 1;
}

static int present_hobbit(hobbit_host *host)
{
    unsigned w = 640, h = 480;
    const uint32_t *frame = NULL;
    const int visible = blink_hobbit_frame(host->guest, &w, &h, &frame);
    if (!visible) { w = 640; h = 480; }
    if (!w || !h || w > 2048 || h > 2048) return -1;
    const int chrome = !host->options->noui;
    const plat_video_mode mode = {
        .width = (int)w, .height = (int)h, .bpp = 8,
        .ui_rows = chrome ? HOST_UI_ROWS : 0, .ui_top = chrome ? HOST_UI_TOP : 0,
    };
    if (plat_video_open(&mode) != 0) return -1;
    host->windowed = 1;
    int stride;
    uint32_t *pixels = plat_video_lock(&stride);
    if (!pixels) return -1;
    pixels += (size_t)mode.ui_top * stride;
    for (unsigned y = 0; y < h; ++y) {
        if (visible) memcpy(pixels, frame + (size_t)y * w, w * sizeof(*pixels));
        else memset(pixels, 0, w * sizeof(*pixels));
        pixels += stride;
    }
    plat_video_unlock();
    if (chrome) {
        host_ui_status status = {.hobbit = 1, .display = visible ? "Hobbit" : NULL, .width = w, .height = h,
                                 .bpp = 8, .settings_enabled = host->options->config != NULL, .paused = host->paused,
                                 .fast = host->fast,
                                 .notice = plat_ticks_ns() < host->screenshot_expiry ?
                                     host->screenshot_notice : NULL};
        status.activity[HOST_ACTIVITY_FLOPPY] = *host->floppy ? HOST_ACTIVITY_IDLE : HOST_ACTIVITY_ABSENT;
        for (unsigned i = 0; i < 7; ++i)
            if (host->options->scsi[i]) status.activity[HOST_ACTIVITY_SCSI] = HOST_ACTIVITY_IDLE;
        plat_video_present_ui(&status);
    } else {
        plat_video_present();
    }
    return 0;
}

int hobbit_run(const hobbit_run_options *opt)
{
    if (opt->ram_mb != 4 && opt->ram_mb != 8 && opt->ram_mb != 16 &&
        opt->ram_mb != 20 && opt->ram_mb != 32) {
        fputs("hobbit: memory must be 4, 8, 16, 20 or 32 MiB\n", stderr);
        return 2;
    }
    hobbit_host host = {.options = opt, .fast = opt->fast};
    char error[2048] = "";
    int status = 1;
    if (opt->floppy && strlen(opt->floppy) >= sizeof host.floppy) {
        fputs("hobbit: floppy image path is too long\n", stderr);
        return 2;
    }
    if (opt->floppy) strcpy(host.floppy, opt->floppy);
    if (opt->serial) {
        host.serial = fopen(opt->serial, "wb");
        if (!host.serial) {
            fprintf(stderr, "hobbit: cannot open serial log %s (%s)\n", opt->serial, strerror(errno));
            goto done;
        }
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (!opt->serial_port[i] || !strcmp(opt->serial_port[i], "off")) continue;
        char label[1024];
        host.ports[i] = plat_serial_open(opt->serial_port[i], 0, label, sizeof label);
        if (!host.ports[i]) {
            fprintf(stderr, "hobbit: cannot open serial port %u (%s)\n", i + 1, strerror(errno));
            goto done;
        }
        printf("hobbit: serial%u %s\n", i + 1, label);
    }
    blink_hobbit_config config = {.ram_mb = opt->ram_mb, .floppy = opt->floppy,
        .kernel = opt->kernel, .nvram = "hobbit_nvram.bin", .serial = hobbit_tx,
        .serial_rx = hobbit_rx, .user = &host};
    for (unsigned i = 0; i < 7; ++i) config.scsi[i] = opt->scsi[i];
    host.guest = blink_hobbit_create(&config, error, sizeof error);
    if (!host.guest || blink_hobbit_boot(host.guest, error, sizeof error) != 0) goto done;
    printf("hobbit: dual AT&T 92010, %u MiB RAM\n", opt->ram_mb);
    fflush(stdout);
    plat_input_set_sink(host.guest, hobbit_key);
    plat_input_set_mouse_sink(host.guest, hobbit_mouse);
    plat_input_set_host_action(&host, hobbit_host_action);
    plat_input_set_host_key(&host, hobbit_host_key);
    const char *keys = getenv("BEBOX_KEYS");
    if (keys && plat_input_script_load(keys) != 0) {
        snprintf(error, sizeof error, "Invalid BEBOX_KEYS input sequence.");
        goto done;
    }
    if (!opt->headless && (present_hobbit(&host) != 0 || !plat_video_window_ready())) {
        snprintf(error, sizeof error, "Cannot open the Hobbit display. Use -headless for a windowless run.");
        goto done;
    }
    if (opt->try_pending && bebox_setup_finish_pending(opt->config, 1) != 0) {
        snprintf(error, sizeof error, "Could not save the trial configuration. Open instance Settings.");
        goto done;
    }
    opt->report_startup(NULL);
    const uint64_t hz = blink_hobbit_ticks_per_second(host.guest);
    const uint64_t budget = opt->seconds < 0 ? UINT64_MAX : (uint64_t)(opt->seconds * hz);
    uint64_t advanced = 0;
    while (advanced < budget && !host.stop && !opt->interrupted()) {
        const uint32_t began = plat_ticks_ms();
        if (plat_input_poll() < 0 || host.stop) break;
        if (host.restart) {
            host.restart = 0;
            char restart_error[2048];
            if (blink_hobbit_boot(host.guest, restart_error, sizeof restart_error) == 0) {
                host.paused = 0;
            } else {
                fprintf(stderr, "hobbit: restart failed: %s\n", restart_error);
                if (host.windowed)
                    plat_video_offer("Hobbit restart failed", restart_error, "OK", NULL, NULL);
            }
        }
        if (!host.paused) {
            const uint64_t batch = hz / 60;
            const uint64_t ticks = budget - advanced < batch ? budget - advanced : batch;
            plat_input_script_advance((double)advanced / hz);
            blink_hobbit_run(host.guest, ticks);
            advanced += ticks;
        }
        if (!opt->headless && present_hobbit(&host) != 0) {
            snprintf(error, sizeof error, "Cannot open the Hobbit display. Use -headless for a windowless run.");
            goto done;
        }
        if (host.paused || (opt->seconds < 0 && !host.fast)) {
            const uint32_t elapsed = plat_ticks_ms() - began;
            if (elapsed < 16) plat_delay(16 - elapsed);
        }
    }
    const int shot_failed = opt->shot && save_shot(host.guest, opt->shot) != 0;
    if (shot_failed)
        fprintf(stderr, "hobbit: cannot save screenshot %s (%s)\n", opt->shot, strerror(errno));
    if (blink_hobbit_save(host.guest, error, sizeof error) != 0) goto done;
    status = shot_failed ? 1 : 0;

done:
    if (*error) {
        fprintf(stderr, "hobbit: %s\n", error);
        opt->report_startup(error);
    }
    plat_input_script_load("");
    plat_input_reset();
    if (host.windowed) plat_video_close();
    blink_hobbit_destroy(host.guest);
    if (host.serial && fclose(host.serial) != 0) status = 1;
    for (unsigned i = 0; i < 2; ++i) if (host.ports[i]) plat_serial_close(host.ports[i]);
    return status;
}
