/*
 * BEBOX_KEYS accepts a comma-separated list of <seconds>:<hex scan code>[:<hold
 * seconds>] entries. In the original under Wine, "3:1c" sends Enter at three
 * seconds to dismiss the BeOS safe-mode dialog.
 */

#include "platform/plat.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void test_accepts(void)
{
    CHECK(plat_input_script_load("3:1c") == 0);
    CHECK(plat_input_script_load("3:1c:0.2") == 0);
    CHECK(plat_input_script_load("1:1c,5:39") == 0);
    CHECK(plat_input_script_load("0.5:1c:0.05,2.25:39:0.1") == 0);
    CHECK(plat_input_script_load("") == 0);
}

static void test_rejects(void)
{
    CHECK(plat_input_script_load(NULL) != 0);
    CHECK(plat_input_script_load("garbage") != 0);
    CHECK(plat_input_script_load("3") != 0);
}

static void test_reload_is_idempotent(void)
{
    /* A new script replaces the queued events to prevent duplicate keystrokes. */
    CHECK(plat_input_script_load("1:1c,2:39") == 0);
    CHECK(plat_input_script_load("1:1c,2:39") == 0);
    CHECK(plat_input_script_load("7:1c") == 0);
}

static int record_key(void *user, uint8_t byte)
{
    uint8_t **cursor = user;
    *(*cursor)++ = byte;
    return 1;
}

static void test_replay(void)
{
    uint8_t bytes[16] = {0};
    uint8_t *cursor = bytes;
    plat_input_set_sink(&cursor, record_key);
    CHECK(plat_input_script_load("2:39,1:1c:0.5") == 0);
    plat_input_script_advance(0.9);
    CHECK(cursor == bytes);
    plat_input_script_advance(1);
    CHECK(cursor == bytes + 1 && bytes[0] == 0x1c);
    plat_input_script_advance(2);
    const uint8_t want[] = {0x1c, 0xf0, 0x1c, 0x39, 0xf0, 0x39};
    CHECK(cursor == bytes + sizeof want && memcmp(bytes, want, sizeof want) == 0);
    plat_input_script_advance(10);
    CHECK(cursor == bytes + sizeof want);
    plat_input_script_load("");
    plat_input_reset();
}

int main(void)
{
    test_accepts();
    test_rejects();
    test_reload_is_idempotent();
    test_replay();

    if (failures) {
        fprintf(stderr, "test_keys: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_keys: all checks passed\n");
    return 0;
}
