/* Inject failures before and after checkpoint publication at the runtime boundary. */
#include "runtime/session.h"
#include "platform/plat.h"

#include <stdio.h>

static int failures, saves, choices, warnings, result, answer;

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

int native_state_save(const char *path, machine *m)
{
    return ++saves == 1 ? result : NATIVE_SAVE_OK;
}

int native_state_probe_result(FILE *file, native_state_info *info)
{
    return NATIVE_LOAD_INVALID;
}

int plat_video_offer_until(const char *title, const char *message, const char *accept,
                           const char *dismiss, int (*interrupted)(void))
{
    if (dismiss) ++choices;
    else ++warnings;
    return answer;
}

static int active(void) { return 0; }

int main(void)
{
    int paused = 1;
    result = NATIVE_SAVE_DIRECTORY_UNSYNCED;
    answer = 1;
    CHECK(bebox_suspend(NULL, 1, active, &paused) == NATIVE_SAVE_DIRECTORY_UNSYNCED);
    CHECK(paused && saves == 1 && warnings == 1 && choices == 0);
    saves = 0;
    CHECK(bebox_suspend(NULL, 1, NULL, NULL) == NATIVE_SAVE_DIRECTORY_UNSYNCED);
    CHECK(saves == 1 && warnings == 1 && choices == 0);

    result = NATIVE_SAVE_FAILED;
    saves = 0;
    CHECK(bebox_suspend(NULL, 1, active, &paused) == NATIVE_SAVE_OK);
    CHECK(paused && saves == 2 && choices == 1);
    saves = 0;
    answer = 0;
    CHECK(bebox_suspend(NULL, 1, active, &paused) == NATIVE_SAVE_FAILED);
    CHECK(!paused && saves == 1 && choices == 2);
    saves = 0;
    answer = -1;
    CHECK(bebox_suspend(NULL, 1, active, &paused) == NATIVE_SAVE_FAILED);
    CHECK(paused && saves == 1 && choices == 3);
    return failures ? 1 : 0;
}
