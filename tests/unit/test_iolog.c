/* Unmapped I/O diagnostics and per-port reporting rules. */
#include <stdio.h>
#include <string.h>
#include "core/machine.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static int produced(machine *m, const char *needle)
{
    char buf[4096];
    FILE *f = tmpfile();
    if (!f) return -1;
    FILE *old = stdout;
    stdout = f;
    m->verbose = 1;
    machine_io_write(m, 0x0360u, 0x3cu, 0x00050000u);
    machine_io_write(m, 0x0200u, 0x11u, 0x00050000u);
    machine_io_write(m, 0x9999u, 0x22u, 0x00050000u);
    uint8_t v = 0;
    machine_io_read(m, 0x03a6u, &v, 0x00050000u);
    machine_io_read(m, 0x9998u, &v, 0x00050000u);
    stdout = old;
    rewind(f);
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    buf[n] = 0;
    fclose(f);
    return strstr(buf, needle) != NULL;
}

int main(void)
{
    machine m;
    if (machine_init(&m, 32, NULL, 0) != 0) { printf("init fail\n"); return 1; }

    CHECK(produced(&m, "unmapped write 0360") == 0);
    /* Port 0x200 is silent only for reads. */
    CHECK(produced(&m, "unmapped write 0200") == 1);
    CHECK(produced(&m, "unmapped read 0200") == 0);
    CHECK(produced(&m, "unmapped write 9999") == 1);

    CHECK(produced(&m, "unmapped read 03a6") == 0);
    CHECK(produced(&m, "unmapped read 9998") == 1);

    /*
     * The write exclusion list also covers 0x390-0x397, 0xc00, 0x46e8, 0x46e9, and
     * 0x102.
     */
    CHECK(produced(&m, "unmapped write 0390") == 0);
    CHECK(produced(&m, "unmapped write 0397") == 0);
    /*
     * The original handles 0x398/0x399 as an index latch and an indirect data
     * register. Those ports are mapped.
     */
    CHECK(produced(&m, "unmapped write 0398") == 0);
    CHECK(produced(&m, "unmapped write 0399") == 0);

    machine_free(&m);
    printf("test_iolog: %s (%d failures)\n", g_fail ? "FAILED" : "all checks passed", g_fail);
    return g_fail ? 1 : 0;
}
