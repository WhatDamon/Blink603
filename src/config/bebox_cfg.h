#ifndef BEBOX_CFG_H
#define BEBOX_CFG_H

#include <stddef.h>

typedef enum {
    BEBEX_CFG_ERR_NONE = 0,
    BEBEX_CFG_ERR_SYNTAX,
    BEBEX_CFG_ERR_BOOL,            /* Boolean value other than lowercase yes or no. */
    BEBEX_CFG_ERR_CPU,
    BEBEX_CFG_ERR_UNKNOWN_OPTION,
    BEBEX_CFG_ERR_OPEN,
    BEBEX_CFG_ERR_MISSING,
    BEBEX_CFG_ERR_DURATION,
    BEBEX_CFG_ERR_NAME_TOO_LONG,
} bebox_cfg_error;

typedef struct {
    int   ram_mb;
    int   cpu_603e;      /* 0 = Dual603-66, 1 = Dual603e-133 */
    int   hobbit;        /* Hobbit machine instead of PowerPC */
    double seconds;       /* -1 for interactive execution */
    int   headless;
    int   volume;
    char  wav[1024];     /* WAV recording destination. */
    int   nosound;
    int   fast;
    int   voodoo, voodoo1tmu;
    int   hle, boot_disk_only;
    int   bbvideo, s3;
    int   net, nat;
    int   log_set;       /* Whether log appeared in the configuration. */
    int   noui;
    int   nosplash;
    int   stoponpanic;
    int   slowide;
    int   cdoffset, sharefree;

    char  log[1024];
    char  shot[1024];
    char  dumpram[1024];
    char  serial[1024];
    char  serial_port[4][1024];
    char  share[1024];
    char  cdide[1024];
    char  floppy[1024];
    char  tap[256];
    char  netforward[256];
    char  joystick[64];
    char  romdump[1024];
    char  rom[1024];
    char  hobbit_kernel[1024];
    char  hd[2][1024];
    char  scsi[7][1024];

    bebox_cfg_error err_kind;
    int             err_line;
    char            err_file[256];
    char            err_name[160];
} bebox_cfg;

/* Initialize to the default machine settings. */
void bebox_cfg_init(bebox_cfg *c);

/* Parse a finite emulation duration, bounded to an int32 number of seconds. */
int bebox_parse_duration(const char *value, double *seconds);

/* Return 0 on success. */
int bebox_cfg_parse_file(bebox_cfg *c, const char *path);

/* Create a commented default file only if the path does not already exist. */
int bebox_cfg_create_default(const char *path);

/* Persist a disabled Tools offer in an existing settings file. */
int bebox_cfg_disable_welcome(const char *path);

/* Parse in-memory text using the same rules as bebox_cfg_parse_file.
 * filename is used in error messages. */
int bebox_cfg_parse_string(bebox_cfg *c, const char *text,
                           const char *filename);

const char *bebox_cfg_error_text(const bebox_cfg *c, char *buf, size_t len);

#endif /* BEBOX_CFG_H */
