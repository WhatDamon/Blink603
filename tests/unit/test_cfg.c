/* Machine configuration parsing and validation. */

#include "config/bebox_cfg.h"
#include "config/instances.h"
#include "config/display_preferences.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <sys/stat.h>

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static int parse(const char *text, bebox_cfg *c)
{
    bebox_cfg_init(c);
    return bebox_cfg_parse_string(c, text, "bebox.cfg");
}

static void test_accepts_and_applies(void)
{
    bebox_cfg c;

    CHECK(parse("ram = 64\n", &c) == 0);
    CHECK(c.ram_mb == 64);

    CHECK(parse("cpu = 603e\n", &c) == 0);
    CHECK(c.cpu_603e == 1);

    CHECK(parse("cpu = 603\n", &c) == 0);
    CHECK(c.cpu_603e == 0);

    CHECK(parse("nosound = yes\n", &c) == 0);
    CHECK(c.nosound == 1);

    CHECK(parse("nosound = no\n", &c) == 0);
    CHECK(c.nosound == 0);
}

static void test_requires_equals(void)
{
    bebox_cfg c;
    CHECK(parse("ram 64\n", &c) != 0);
    CHECK(c.err_line == 1);
    CHECK(strcmp(c.err_file, "bebox.cfg") == 0);
}

static void test_bool_validation(void)
{
    bebox_cfg c;
    CHECK(parse("nosound = maybe\n", &c) != 0);
    CHECK(c.err_line == 1);

    /*
     * The original rejects uppercase YES even though configuration keys are
     * case-insensitive.
     */
    CHECK(parse("nosound = YES\n", &c) != 0);
}

static void test_cpu_validation(void)
{
    bebox_cfg c;
    CHECK(parse("cpu = 604\n", &c) != 0);
    CHECK(c.err_line == 1);
}

static void test_hobbit_config(void)
{
    bebox_cfg c;
    CHECK(parse("", &c) == 0 && !c.hobbit && !c.cpu_603e && !c.hobbit_kernel[0]);
    CHECK(parse("603e = yes\n", &c) == 0 && !c.hobbit && c.cpu_603e);
    CHECK(parse("cpu = 603e\ncpu = hobbit\nhobbit_kernel = \"boot files/kernel\"\n", &c) == 0);
    CHECK(c.hobbit && !c.cpu_603e && !strcmp(c.hobbit_kernel, "boot files/kernel"));
    CHECK(parse("cpu = hobbit\ncpu = 603\n", &c) == 0 && !c.hobbit && !c.cpu_603e);
    CHECK(parse("cpu = hobbit\ncpu = 603e\n", &c) == 0 && !c.hobbit && c.cpu_603e);
}

static void test_hobbit_settings(void)
{
    char library[] = "/tmp/bebox-hobbit-cfg.XXXXXX";
    const char *root = mkdtemp(library);
    CHECK(root != NULL);
    if (!root) return;

    char directory[sizeof library + sizeof "/test"], config[sizeof directory + sizeof "/bebox.cfg"];
    snprintf(directory, sizeof directory, "%s/test", root);
    snprintf(config, sizeof config, "%s/bebox.cfg", directory);
    CHECK(mkdir(directory, 0700) == 0);
    CHECK(bebox_instance_save_appearance(directory, "Test machine", BEBOX_ICON_AUTOMATIC) == 0);
    char name[BEBOX_INSTANCE_NAME_SIZE];
    bebox_instance_icon icon = BEBOX_ICON_CLASSIC;
    CHECK(bebox_instance_read_appearance(directory, name, &icon) == 0);
    CHECK(!strcmp(name, "Test machine") && icon == BEBOX_ICON_AUTOMATIC);
    for (unsigned preset = 1; preset < BEBOX_ICON_COUNT; ++preset) {
        CHECK(bebox_instance_save_appearance(directory, "Test machine", (bebox_instance_icon)preset) == 0);
        CHECK(bebox_instance_read_appearance(directory, name, &icon) == 0 && icon == preset);
    }
    CHECK(bebox_instance_save_appearance(directory, "", BEBOX_ICON_AUTOMATIC) != 0);
    CHECK(bebox_instance_read_name(directory, name) == 0 && !strcmp(name, "Test machine"));
    FILE *file = fopen(config, "w");
    CHECK(file != NULL);
    if (file) {
        CHECK(fputs("cpu = 603e\nram = 256\ns3 = yes\nvoodoo = yes\nvoodoo1tmu = yes\n"
                    "hobbit_kernel = \"boot files/kernel\"\n", file) >= 0);
        CHECK(fclose(file) == 0);
    }

    bebox_hardware_settings hardware = {0};
    bebox_live_settings runtime = {0};
    CHECK(bebox_setup_load_settings(config, &hardware, &runtime) == 0);
    CHECK(hardware.ram_mb == 256 && hardware.cpu_603e && !hardware.hobbit);
    hardware.hobbit = 1;
    hardware.cpu_603e = 0;
    CHECK(bebox_setup_save_settings(config, &hardware, &runtime) != 0);
    static const unsigned ram[] = {4, 8, 16, 20, 32};
    for (size_t i = 0; i < sizeof ram / sizeof ram[0]; ++i) {
        hardware.ram_mb = ram[i];
        CHECK(bebox_setup_save_settings(config, &hardware, &runtime) == 0);
        bebox_hardware_settings loaded = {0};
        CHECK(bebox_setup_load_settings(config, &loaded, &runtime) == 0);
        CHECK(loaded.hobbit && loaded.ram_mb == ram[i] && loaded.s3 && loaded.voodoo_tmu_count == 1);
    }
    hardware.ram_mb = 12;
    CHECK(bebox_setup_save_hardware_settings(config, &hardware) != 0);
    bebox_instance *items = NULL;
    size_t count = 0;
    CHECK(bebox_instances_list(root, &items, &count) == 0);
    CHECK(count == 1 && items[0].hobbit && items[0].ram_mb == 32 && items[0].icon == BEBOX_ICON_CLASSIC);
    free(items);

    char name_path[sizeof directory + sizeof "/name"];
    snprintf(name_path, sizeof name_path, "%s/name", directory);
    file = fopen(name_path, "w");
    CHECK(file != NULL);
    if (file) {
        CHECK(fputs("Test machine\nicon=future-preset\n", file) >= 0);
        CHECK(fclose(file) == 0);
        CHECK(bebox_instance_read_appearance(directory, name, &icon) == 0);
        CHECK(!strcmp(name, "Test machine") && icon == BEBOX_ICON_AUTOMATIC);
    }

    hardware.hobbit = 0;
    hardware.cpu_603e = 1;
    hardware.ram_mb = 20;
    CHECK(bebox_setup_save_hardware_settings(config, &hardware) != 0);
    hardware.ram_mb = 16;
    CHECK(bebox_setup_save_hardware_settings(config, &hardware) == 0);
    bebox_cfg cfg;
    bebox_cfg_init(&cfg);
    CHECK(bebox_cfg_parse_file(&cfg, config) == 0);
    CHECK(!cfg.hobbit && cfg.cpu_603e && cfg.ram_mb == 16);
    CHECK(cfg.s3 && cfg.voodoo && cfg.voodoo1tmu && !strcmp(cfg.hobbit_kernel, "boot files/kernel"));

    char disk[sizeof directory + sizeof "/beos.img"];
    snprintf(disk, sizeof disk, "%s/beos.img", directory);
    file = fopen(disk, "w");
    CHECK(file && fclose(file) == 0);
    CHECK(unlink(name_path) == 0);
    items = NULL;
    CHECK(bebox_instances_list(root, &items, &count) == 0);
    CHECK(count == 1 && items[0].invalid_name && !strcmp(items[0].name, "test"));
    free(items);
    CHECK(bebox_instance_save_appearance(directory, "Test machine", BEBOX_ICON_AUTOMATIC) == 0);
    file = fopen(config, "w");
    CHECK(file && fputs("cpu = invalid\n", file) >= 0 && fclose(file) == 0);
    items = NULL;
    CHECK(bebox_instances_list(root, &items, &count) == 0);
    CHECK(count == 1 && items[0].invalid_config && !items[0].missing_config);
    free(items);
    CHECK(unlink(config) == 0);
    items = NULL;
    CHECK(bebox_instances_list(root, &items, &count) == 0);
    CHECK(count == 1 && items[0].missing_config && !strcmp(items[0].name, "Test machine"));
    free(items);
    CHECK(unlink(disk) == 0);
    items = NULL;
    CHECK(bebox_instances_list(root, &items, &count) == 0 && count == 0);
    free(items);
    CHECK(unlink(name_path) == 0);
    CHECK(rmdir(directory) == 0);
    CHECK(rmdir(root) == 0);
}

/* Unknown keys trigger full usage output in the original. */
static void test_unknown_key_rejected(void)
{
    bebox_cfg c;
    CHECK(parse("frobnicate = 7\n", &c) != 0);
    CHECK(c.err_kind == BEBEX_CFG_ERR_UNKNOWN_OPTION);
}

static void test_comments_and_blanks(void)
{
    bebox_cfg c;
    CHECK(parse("# hello\n\n   \nram = 32\n", &c) == 0);
    CHECK(c.ram_mb == 32);

    CHECK(parse("; note\nram = 32\n", &c) == 0);
    CHECK(c.ram_mb == 32);
}

static void test_trims_whitespace(void)
{
    bebox_cfg c;
    CHECK(parse("ram = 32    \n", &c) == 0);
    CHECK(c.ram_mb == 32);

    CHECK(parse("  ram   =   32  \n", &c) == 0);
    CHECK(c.ram_mb == 32);
}

/* Quotes are stripped from values such as log = "out.log". */
static void test_strips_quotes(void)
{
    bebox_cfg c;
    CHECK(parse("log = \"out.log\"\n", &c) == 0);
    CHECK(strcmp(c.log, "out.log") == 0);
}

/* The original interprets an empty RAM value as zero and clamps it to 16 MB. */
static void test_empty_value_is_zero(void)
{
    bebox_cfg c;
    CHECK(parse("ram =\n", &c) == 0);
    CHECK(c.ram_mb == 0);   /* The parser preserves zero. Its caller applies the clamp. */
}

static void test_last_wins(void)
{
    bebox_cfg c;
    CHECK(parse("ram = 16\nram = 128\n", &c) == 0);
    CHECK(c.ram_mb == 128);
}

static void test_keys_are_case_insensitive(void)
{
    bebox_cfg c;
    CHECK(parse("RAM = 64\n", &c) == 0);
    CHECK(c.ram_mb == 64);
}

/* The original accepts a numeric prefix as in ram = 32 junk. */
static void test_value_prefix_accepted(void)
{
    bebox_cfg c;
    CHECK(parse("ram = 32 junk\n", &c) == 0);
    CHECK(c.ram_mb == 32);
}

static void test_line_numbers(void)
{
    bebox_cfg c;
    CHECK(parse("ram = 32\n# c\nbogus line\n", &c) != 0);
    CHECK(c.err_line == 3);
}

static void test_retired_config_keys(void)
{
    bebox_cfg cfg;
    CHECK(parse("ToolsOffer = yes\n", &cfg) == -1);
    CHECK(cfg.err_kind == BEBEX_CFG_ERR_UNKNOWN_OPTION);
    CHECK(parse("nojit = yes\n", &cfg) == -1);
    CHECK(cfg.err_kind == BEBEX_CFG_ERR_UNKNOWN_OPTION);
}

static void test_display_preferences(void)
{
    char temp[] = "/tmp/blink603-display-XXXXXX";
    CHECK(mkdtemp(temp) != NULL);
    video_preferences prefs = bebox_instance_load_display(temp);
    CHECK(prefs.sizing == VIDEO_FIT && prefs.filter == VIDEO_AUTOMATIC);
    CHECK(bebox_instance_save_display(temp, (video_preferences){VIDEO_ORIGINAL, VIDEO_LINEAR}) == 0);
    prefs = bebox_instance_load_display(temp);
    CHECK(prefs.sizing == VIDEO_ORIGINAL && prefs.filter == VIDEO_LINEAR);
    char path[sizeof temp + sizeof "/display"];
    snprintf(path, sizeof path, "%s/display", temp);
    FILE *file = fopen(path, "w");
    CHECK(file != NULL);
    if (file) {
        CHECK(fputs("sizing=future\nfilter=nearest\n", file) >= 0);
        CHECK(fclose(file) == 0);
    }
    prefs = bebox_instance_load_display(temp);
    CHECK(prefs.sizing == VIDEO_FIT && prefs.filter == VIDEO_NEAREST);
    CHECK(unlink(path) == 0);
    CHECK(rmdir(temp) == 0);
}

int main(void)
{
    test_display_preferences();
    test_accepts_and_applies();
    test_requires_equals();
    test_bool_validation();
    test_cpu_validation();
    test_hobbit_config();
    test_hobbit_settings();
    test_unknown_key_rejected();
    test_comments_and_blanks();
    test_trims_whitespace();
    test_strips_quotes();
    test_empty_value_is_zero();
    test_last_wins();
    test_keys_are_case_insensitive();
    test_value_prefix_accepted();
    test_line_numbers();
    test_retired_config_keys();

    if (failures) {
        fprintf(stderr, "test_cfg: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_cfg: all checks passed\n");
    return 0;
}
