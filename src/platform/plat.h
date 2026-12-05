#ifndef BEBOX_PLAT_H
#define BEBOX_PLAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Private instance-manager launch protocol. An empty report means ready. */
#define BEBOX_MANAGER_NOTIFY_ARG "-manager-notify"
enum { BEBOX_MANAGER_REPORT_CAPACITY = 192 };

/* Host video */

typedef struct {
    int      width;
    int      height;
    int      bpp;      /* Guest color depth: 8, 15, 16, or 32. */
    int      ui_rows;  /* Total extra rows for host controls. */
    int      ui_top;  /* Chrome rows above the guest; remaining rows go below. */
} plat_video_mode;

/* Configure the frame buffer. The window is created on first presentation.
 * Returns 0 on success. */
int plat_video_open(const plat_video_mode *mode);

/* Get the 32-bit ARGB buffer for software drawing. */
uint32_t *plat_video_lock(int *stride_px);
void      plat_video_unlock(void);

void plat_video_present(void);

/* Whether presentation created the normal guest window and texture. */
int plat_video_window_ready(void);
void plat_video_close(void);
int plat_video_toggle_fullscreen(void);
int plat_video_is_fullscreen(void);
/* Save only the 32-bit guest image. The caller owns the stream. */
int plat_video_write_bmp(FILE *file, uint32_t *pixels, int width, int height);
/* Copy a tightly packed native guest frame to the host clipboard as PNG. */
int plat_video_copy_screenshot(const uint32_t *pixels, unsigned width, unsigned height);

int plat_guest_text_dialog(char *draft, size_t size, int (*interrupted)(void));
int plat_guest_clipboard_focused(void);
size_t plat_guest_clipboard_read(char *text, size_t capacity);
int plat_guest_clipboard_write(const char *text);

/* Return 1 to accept, 2 to disable, 0 to dismiss, or -1 on failure. */
int plat_video_offer(const char *title, const char *message,
                       const char *accept, const char *dismiss, const char *disable);
int plat_video_offer_until(const char *title, const char *message, const char *accept,
                           const char *dismiss, int (*interrupted)(void));
int plat_video_about(int (*interrupted)(void));

/* Interactive first-run setup. Returns 1 on save, 0 on cancel, -1 if unavailable. */
int plat_run_setup(const char *config_path);
int plat_run_instance_manager(const char *executable);
void plat_set_instance_title(const char *name);
int plat_recover_install_cd(const char *config_path, char *image, size_t image_size);
struct bebox_live_settings;
/* Returns 1 on live apply, 0 on cancel,
 * -1 on failure, or -2 on interruption or parent close. */
int plat_run_live_settings(const char *config_path, struct bebox_live_settings *settings,
                           int (*interrupted)(void));
struct bebox_hardware_settings;
/* Returns 1 on Apply and restart and copies out the draft. Returns 0 on cancel,
 * -1 on failure, or -2 on interruption or parent close, leaving settings unchanged. */
int plat_run_hardware_settings(struct bebox_hardware_settings *settings,
                               int (*interrupted)(void));
int plat_run_session_settings(const char *config, struct bebox_live_settings *runtime,
                              int show_runtime, int (*interrupted)(void));

typedef struct {
    unsigned id;
    const char *mounted;
} plat_cd_slot;
/* Apply receives NULL for eject and returns zero on success. */
int plat_run_cd_picker(const plat_cd_slot *slots, unsigned count,
                       int (*apply)(void *, unsigned, const char *, char *, size_t),
                       void *user, int (*interrupted)(void), int floppy);
int plat_install_guest_tools(const plat_cd_slot *slots, unsigned count, const char *instance,
                             int (*apply)(void *, unsigned, const char *, char *, size_t),
                             void *user, int (*interrupted)(void));

/* Audio */

#define PLAT_AUDIO_RATE     44100
#define PLAT_AUDIO_CHANNELS 2
#define PLAT_AUDIO_SAMPLES  1024

/* Open a paused output device. The callback receives len bytes of native
 * int16_t interleaved stereo. Return 0 on success, -1 if unavailable. */
int  plat_audio_open(void (*cb)(int16_t *stream, int len));
void plat_audio_pause(int pause_on);
void plat_audio_close(void);

/* Input */

/* Poll host input. Returns 1 if a key event was forwarded, 0 otherwise,
 * or -1 if the host requested an exit. */
int  plat_input_poll(void);

/* The sink receives translated scan-code bytes, including the 0xf0
 * release prefix on host key-up events. */
void plat_input_set_sink(void *user, int (*sink)(void *, uint8_t));

/* Host mouse button bits: 0 left, 1 middle, 2 right. */
void plat_input_mouse(int *x, int *y, int *buttons);
void plat_input_set_mouse_sink(void *user, int (*sink)(void *, int, int, unsigned));

typedef enum { PLAT_HOST_SPEED, PLAT_HOST_SHARE_SYNC, PLAT_HOST_CLOSE, PLAT_HOST_FULLSCREEN } plat_host_key;
void plat_input_set_host_key(void *user, int (*handler)(void *, plat_host_key));

/* Clear input state before a guest restart. */
void plat_input_reset(void);

/* Parse the BEBOX_KEYS syntax: "<seconds>:<hex-code>[:<hold-seconds>],...".
 * Times are in guest seconds. An empty string clears the script. */
int  plat_input_script_load(const char *spec);
void plat_input_script_advance(double seconds);

/* Threads */

typedef struct plat_thread plat_thread;
typedef struct plat_mutex  plat_mutex;
typedef struct plat_cond   plat_cond;

plat_thread *plat_thread_start(int (*fn)(void *), void *arg);
void         plat_thread_join(plat_thread *t);

plat_mutex *plat_mutex_new(void);
void        plat_mutex_lock(plat_mutex *m);
void        plat_mutex_unlock(plat_mutex *m);
void        plat_mutex_free(plat_mutex *m);

plat_cond *plat_cond_new(void);
void       plat_cond_signal(plat_cond *c);
void       plat_cond_broadcast(plat_cond *c);
void       plat_cond_free(plat_cond *c);

/* Monotonic host time. */
uint64_t plat_ticks_ns(void);
uint32_t plat_ticks_ms(void);
void     plat_sleep_ms(unsigned ms);
void     plat_delay(unsigned ms);

/* Networking */

typedef struct plat_net plat_net;

/* Open a Linux TAP interface or an explicit UDP endpoint. */
plat_net *plat_net_open(const char *name);
/* Use the Linux bebox TAP when present, or the local UDP fallback. */
plat_net *plat_net_open_default(void);
plat_net *plat_net_open_nat(const char *forwards);

/* Receive without blocking. Returns bytes received, 0 if no frame is
 * available, or -1 on error. */
int plat_net_recv(plat_net *n, void *buf, size_t len);

/* Transmit a frame. Returns bytes sent, or -1 on error. */
int plat_net_send(plat_net *n, const void *buf, size_t len);

void plat_net_close(plat_net *n);

/* Paths */

/* The user's Documents directory, with an optional subdirectory. */
int plat_user_dir(char *out, size_t len, const char *sub);

/* The directory containing the running executable. */
int plat_app_dir(char *out, size_t len);

/* Directory enumeration includes "." and ".." when returned by the OS. */
typedef struct plat_dir plat_dir;
plat_dir *plat_dir_open(const char *path);
int       plat_dir_next(plat_dir *d, char *name, size_t len, int *is_dir);
void      plat_dir_close(plat_dir *d);

/* List mount points as NUL-separated paths. The root directory is first. */
int plat_list_drives(char *out, size_t len);

/* Redirect stdout and stderr to the same log file. */
int plat_log_redirect(const char *path);
/* Install once on the main thread before starting device threads. The path
 * must name a new file. Returns -1 with errno on failure. */
int plat_install_host_fault_log(const char *path);
void plat_log_flush(void);

#endif /* BEBOX_PLAT_H */
