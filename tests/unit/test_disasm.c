#include "cpu/ppc_disasm.h"

#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                          \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void test_operands(void)
{
    static const struct {
        uint32_t instruction;
        const char *text;
    } cases[] = {
        {0x38600005, "li r3,5"},
        {0x90650000, "stw r3,0(r5)"},
        {0x54600001, "rlwinm. r0,r3,0,0,0"},
        {0x60000000, "nop"},
    };

    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        char out[PPC_DISASM_MAX];
        ppc_disasm(0, cases[i].instruction, out, sizeof out);
        if (strcmp(out, cases[i].text) != 0)
            fprintf(stderr, "%#x: expected '%s', got '%s'\n",
                    cases[i].instruction, cases[i].text, out);
        CHECK(strcmp(out, cases[i].text) == 0);
    }
}

static void test_unknown(void)
{
    char out[PPC_DISASM_MAX];

    ppc_disasm(0, 0x00000000, out, sizeof(out));
    CHECK(strcmp(out, ".long 0x00000000") == 0);

    ppc_disasm(0, 0x7c000268, out, sizeof(out));
    CHECK(strcmp(out, ".long 0x7c000268") == 0);
}

static void test_branch_target(void)
{
    char out[PPC_DISASM_MAX];

    ppc_disasm(0xfff00154, 0x48000008, out, sizeof(out));
    CHECK(strcmp(out, "b 0xfff0015c") == 0);

    ppc_disasm(0xfff0015c, 0x48000000, out, sizeof(out));
    CHECK(strcmp(out, "b 0xfff0015c") == 0);

    ppc_disasm(0x1000, 0x48000009, out, sizeof(out));
    CHECK(strcmp(out, "bl 0x00001008") == 0);  
}

static void test_truncation(void)
{
    char small[12];
    memset(small, 0x7f, sizeof(small));
    ppc_disasm(0, 0x54600001, small, sizeof(small));   /* "rlwinm. r0,r3,0,0,0" */
    CHECK(strlen(small) == sizeof(small) - 1);
    CHECK(small[sizeof(small) - 1] == '\0');
}

int main(void)
{
    test_operands();
    test_unknown();
    test_branch_target();
    test_truncation();

    if (failures) {
        fprintf(stderr, "test_disasm: %d failure(s) out of %d checks\n",
                failures, checks);
        return 1;
    }
    printf("test_disasm: all %d checks passed\n", checks);
    return 0;
}
