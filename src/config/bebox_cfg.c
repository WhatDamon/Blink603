/* Machine configuration parser. */

#include "config/bebox_cfg.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NAME_MAX_LEN 0x81

typedef enum {
    K_FLAG,
    K_DURATION,
    K_INT,
    K_STR,
    K_CPU,
} opt_kind;

typedef struct {
    const char *name;
    opt_kind    kind;
    size_t      offset;
    size_t      size;
} opt_entry;

#define FLAG(n, f)  { n, K_FLAG, offsetof(bebox_cfg, f), 0 }
#define INT(n, f)   { n, K_INT,  offsetof(bebox_cfg, f), 0 }
#define STR(n, f)   { n, K_STR,  offsetof(bebox_cfg, f), sizeof(((bebox_cfg *)0)->f) }

static const opt_entry g_opts[] = {
    FLAG("nosound",     nosound),
    FLAG("fast",        fast),
    FLAG("voodoo",      voodoo),
    FLAG("voodoo1tmu",  voodoo1tmu),
    FLAG("hle",         hle),
    FLAG("boot_disk_only", boot_disk_only),
    FLAG("603e",        cpu_603e),
    FLAG("bbvideo",     bbvideo),
    FLAG("s3",          s3),
    FLAG("net",         net),
    FLAG("nat",         nat),
    FLAG("headless",    headless),
    FLAG("noui",        noui),
    FLAG("nosplash",    nosplash),
    FLAG("stoponpanic", stoponpanic),
    FLAG("slowide",     slowide),
    { "cpu",        K_CPU,  0, 0 },
    INT("ram",          ram_mb),
    INT("volume",       volume),
    { "seconds", K_DURATION, offsetof(bebox_cfg, seconds), 0 },
    STR("log",          log),
    STR("shot",         shot),
    STR("dumpram",      dumpram),
    STR("serial",       serial),
    STR("serial1",      serial_port[0]),
    STR("serial2",      serial_port[1]),
    STR("serial3",      serial_port[2]),
    STR("serial4",      serial_port[3]),
    STR("share",        share),
    INT("sharefree",    sharefree),
    STR("cdide",        cdide),
    STR("floppy",       floppy),
    INT("cdoffset",     cdoffset),
    STR("tap",          tap),
    STR("netforward",   netforward),
    STR("joystick",     joystick),
    STR("romdump",      romdump),
    STR("rom",          rom),
    STR("hobbit_kernel", hobbit_kernel),
    STR("wav",          wav),
    STR("hd0",          hd[0]),
    STR("hd1",          hd[1]),
    STR("scsi0",        scsi[0]),
    STR("scsi1",        scsi[1]),
    STR("scsi2",        scsi[2]),
    STR("scsi3",        scsi[3]),
    STR("scsi4",        scsi[4]),
    STR("scsi5",        scsi[5]),
    STR("scsi6",        scsi[6]),
};

static const size_t g_opt_count = sizeof(g_opts) / sizeof(g_opts[0]);

void bebox_cfg_init(bebox_cfg *c)
{
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->ram_mb  = 32;
    c->seconds = -1;
    c->volume  = 100;
    c->err_kind = BEBEX_CFG_ERR_NONE;
}

static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s == '\0') return s;
    char *e = s + strlen(s) - 1;
    while (e > s && isspace((unsigned char)*e)) *e-- = '\0';
    return s;
}

/* Strip paired ASCII double quotes, as in log = "out.log". */
static char *strip_quotes(char *s)
{
    size_t n = strlen(s);
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        s[n - 1] = '\0';
        return s + 1;
    }
    return s;
}

static void set_err(bebox_cfg *c, bebox_cfg_error kind, int line,
                    const char *file, const char *name)
{
    c->err_kind = kind;
    c->err_line = line;
    if (file != c->err_file)
        snprintf(c->err_file, sizeof(c->err_file), "%s", file ? file : "");
    snprintf(c->err_name, sizeof(c->err_name), "%s", name ? name : "");
}

/* Boolean values use lowercase yes and no. */
static int parse_bool(const char *v, int *out)
{
    if (strcmp(v, "yes") == 0) { *out = 1; return 0; }
    if (strcmp(v, "no") == 0)  { *out = 0; return 0; }
    return -1;
}

int bebox_parse_duration(const char *value, double *seconds)
{
    char *end;
    errno = 0;
    const double duration = strtod(value, &end);
    if (end == value || *end || errno == ERANGE || !isfinite(duration) ||
        duration < -1 || duration > INT32_MAX) return -1;
    *seconds = duration;
    return 0;
}

static int apply(bebox_cfg *c, const char *name, const char *value, int line)
{
    char lname[NAME_MAX_LEN + 1];

    /* Config keys are case-insensitive. */
    size_t i = 0;
    for (; name[i] && i < NAME_MAX_LEN; i++)
        lname[i] = (char)tolower((unsigned char)name[i]);
    lname[i] = '\0';

    if (i >= NAME_MAX_LEN) {
        set_err(c, BEBEX_CFG_ERR_NAME_TOO_LONG, line, c->err_file, name);
        return -1;
    }

    for (size_t k = 0; k < g_opt_count; k++) {
        const opt_entry *o = &g_opts[k];
        if (strcmp(o->name, lname) != 0) continue;

        unsigned char *base = (unsigned char *)c + o->offset;

        switch (o->kind) {
        case K_FLAG: {
            int b = 0;
            if (parse_bool(value, &b) != 0) {
                set_err(c, BEBEX_CFG_ERR_BOOL, line, c->err_file, lname);
                return -1;
            }
            *(int *)base = b;
            return 0;
        }
        case K_DURATION:
            if (bebox_parse_duration(value, (double *)base) == 0) return 0;
            set_err(c, BEBEX_CFG_ERR_DURATION, line, c->err_file, lname);
            return -1;
        case K_INT:
            /* An empty value is zero. Trailing text after the number is ignored. */
            *(int *)base = (int)strtol(value, NULL, 10);
            return 0;
        case K_CPU: {
            const int cpu_603e = strcmp(value, "603e") == 0;
            const int hobbit = strcmp(value, "hobbit") == 0;
            if (!cpu_603e && !hobbit && strcmp(value, "603")) {
                set_err(c, BEBEX_CFG_ERR_CPU, line, c->err_file, lname);
                return -1;
            }
            c->cpu_603e = cpu_603e;
            c->hobbit = hobbit;
            return 0;
        }
        case K_STR:
            snprintf((char *)base, o->size, "%s", value);
            if (strcmp(lname, "log") == 0) c->log_set = 1;
            return 0;
        }
    }

    /* The CLI prints usage for unknown settings. */
    set_err(c, BEBEX_CFG_ERR_UNKNOWN_OPTION, line, c->err_file, lname);
    return -1;
}

int bebox_cfg_parse_string(bebox_cfg *c, const char *text, const char *filename)
{
    if (!c || !text) return -1;

    c->err_kind = BEBEX_CFG_ERR_NONE;
    c->err_line = 0;
    snprintf(c->err_file, sizeof(c->err_file), "%s", filename ? filename : "");

    const char *p = text;
    int line = 0;

    while (*p) {
        line++;

        /* Accept both LF and CRLF line endings. */
        const char *eol = p;
        while (*eol && *eol != '\n') eol++;
        size_t len = (size_t)(eol - p);

        char buf[2048];
        if (len >= sizeof(buf)) len = sizeof(buf) - 1;
        memcpy(buf, p, len);
        buf[len] = '\0';
        if (len && buf[len - 1] == '\r') buf[len - 1] = '\0';

        p = (*eol == '\n') ? eol + 1 : eol;

        char *s = trim(buf);
        if (*s == '\0') continue;
        if (*s == '#' || *s == ';') continue;

        char *eq = strchr(s, '=');
        if (!eq) {
            set_err(c, BEBEX_CFG_ERR_SYNTAX, line, filename, s);
            return -1;
        }

        *eq = '\0';
        char *name  = trim(s);
        char *value = trim(eq + 1);
        value = strip_quotes(value);

        if (*name == '\0') {
            set_err(c, BEBEX_CFG_ERR_SYNTAX, line, filename, s);
            return -1;
        }

        if (apply(c, name, value, line) != 0) return -1;
    }

    return 0;
}

int bebox_cfg_parse_file(bebox_cfg *c, const char *path)
{
    if (!c) return -1;

    FILE *f = fopen(path, "rb");
    if (!f) {
        set_err(c, errno == ENOENT ? BEBEX_CFG_ERR_MISSING : BEBEX_CFG_ERR_OPEN,
                0, path, "");
        return -1;
    }

    size_t cap = 8192, n = 0;
    char *text = malloc(cap);
    if (!text) {
        fclose(f);
        set_err(c, BEBEX_CFG_ERR_OPEN, 0, path, "");
        return -1;
    }

    for (;;) {
        if (n + 1024 >= cap) {
            char *bigger = realloc(text, cap * 2);
            if (!bigger) {
                free(text);
                fclose(f);
                set_err(c, BEBEX_CFG_ERR_OPEN, 0, path, "");
                return -1;
            }
            text = bigger;
            cap *= 2;
        }
        size_t got = fread(text + n, 1, cap - n - 1, f);
        n += got;
        if (got == 0) break;
    }
    text[n] = '\0';
    const int read_failed = ferror(f);
    fclose(f);
    if (read_failed) {
        free(text);
        set_err(c, BEBEX_CFG_ERR_OPEN, 0, path, "");
        return -1;
    }

    int rc = bebox_cfg_parse_string(c, text, path);
    free(text);
    return rc;
}

int bebox_cfg_create_default(const char *path)
{
    static const char defaults[] =
        "# BeBox emulator settings\n"
        "# Uncomment a setting to use it. Command-line arguments take precedence.\n"
        "# Select a BeOS R4.5.2 disk image to boot without a ROM.\n"
        "#scsi0 = beos.img\n"
        "#hd0 = beos.img\n"
        "\n"
        "#cpu = 603\n"
        "#ram = 32\n"
        "#nosound = no\n"
        "#volume = 100\n"
        "#noui = no\n"
        "#nosplash = no\n"
        "#bbvideo = no\n"
        "#s3 = no\n"
        "#voodoo = no\n"
        "#log = bebox.log\n";
    FILE *file = fopen(path, "wx");
    if (!file) return -1;
    const int write_failed = fputs(defaults, file) == EOF;
    const int close_failed = fclose(file) == EOF;
    return write_failed || close_failed ? -1 : 0;
}

static int append_setting(const char *path, const char *setting)
{
    if (!path || !*path) return -1;
    const int fd = open(path, O_WRONLY | O_APPEND | O_NONBLOCK);
    if (fd < 0) return -1;

    /* A single append preserves comments, formatting, aliases and unrelated
     * edits, including when the last line has no newline. Later keys win. */
    const size_t length = strlen(setting);
    struct stat info;
    ssize_t written = -1;
    if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode)) {
        do {
            written = write(fd, setting, length);
        } while (written < 0 && errno == EINTR);
    }
    const int closed = close(fd);
    return written == (ssize_t)length && closed == 0 ? 0 : -1;
}

int bebox_cfg_disable_welcome(const char *path)
{
    return append_setting(path, "\nnosplash = yes\n");
}

const char *bebox_cfg_error_text(const bebox_cfg *c, char *buf, size_t len)
{
    if (!c || !buf) return "";

    switch (c->err_kind) {
    case BEBEX_CFG_ERR_NONE:
        return "";
    case BEBEX_CFG_ERR_DURATION:
        snprintf(buf, len, "%s, line %d: invalid duration for seconds", c->err_file, c->err_line);
        break;
    case BEBEX_CFG_ERR_SYNTAX:
        snprintf(buf, len, "%s, line %d: \"name = value\" expected",
                 c->err_file, c->err_line);
        break;
    case BEBEX_CFG_ERR_BOOL:
        snprintf(buf, len, "%s, line %d: %s is yes or no",
                 c->err_file, c->err_line, c->err_name);
        break;
    case BEBEX_CFG_ERR_CPU:
        snprintf(buf, len, "%s, line %d: cpu is 603, 603e, or hobbit",
                 c->err_file, c->err_line);
        break;
    case BEBEX_CFG_ERR_UNKNOWN_OPTION:
        snprintf(buf, len, "%s, line %d: unknown option %s",
                 c->err_file, c->err_line, c->err_name);
        break;
    case BEBEX_CFG_ERR_OPEN:
    case BEBEX_CFG_ERR_MISSING:
        snprintf(buf, len, "cannot open the settings file %s", c->err_file);
        break;
    case BEBEX_CFG_ERR_NAME_TOO_LONG:
        snprintf(buf, len, "%s, line %d: name too long",
                 c->err_file, c->err_line);
        break;
    }
    return buf;
}
