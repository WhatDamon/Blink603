#include "runtime/session.h"
#include "config/instances.h"
#include "platform/plat.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char default_snapshot_path[] = BEBOX_INSTANCE_CHECKPOINT;

/* A published checkpoint owns the guest state even if the directory sync
 * failed. Continuing to run would let the disks diverge from that state. */
int bebox_suspend(machine *m, int enabled, int (*interrupted)(void), int *paused)
{
    int result;
    do {
        result = enabled ? native_state_save(default_snapshot_path, m) : NATIVE_SAVE_FAILED;
        if (result != NATIVE_SAVE_FAILED) break;
        fprintf(stderr, "state: cannot suspend to %s\n", default_snapshot_path);
        if (!interrupted || interrupted()) return result;
        const int choice = plat_video_offer_until("Could not suspend Blink603",
            "The checkpoint could not be saved. The guest is paused.", "Retry", "Continue", interrupted);
        if (choice != 1) {
            *paused = choice < 0;
            return result;
        }
    } while (!interrupted());
    if (result == NATIVE_SAVE_OK) {
        printf("state: machine suspended in %s\n", default_snapshot_path);
    } else if (result == NATIVE_SAVE_DIRECTORY_UNSYNCED) {
        const char *message = "The guest is suspended, but the checkpoint directory could not be synced. "
                              "The checkpoint may be lost if the host loses power.";
        fprintf(stderr, "state: %s\n", message);
        if (interrupted && !interrupted())
            plat_video_offer_until("Suspended with a warning", message, "Close", NULL, interrupted);
    }
    return result;
}

FILE *bebox_open_resume(const char *path, int explicit_resume, native_state_info *info,
                         char *error, size_t size, int *failure)
{
    *failure = BEBOX_RESUME_UNAVAILABLE;
    FILE *file = fopen(path, "rb");
    if (!file) {
        if (explicit_resume || errno != ENOENT)
            snprintf(error, size, "cannot open %s: %s", path, strerror(errno));
        return NULL;
    }
    const int probed = native_state_probe_result(file, info);
    if (probed == 0) return file;
    *failure = probed == NATIVE_LOAD_UNSUPPORTED ? BEBOX_RESUME_UNSUPPORTED : BEBOX_RESUME_CORRUPT;
    snprintf(error, size, "%s: %s", path, probed == NATIVE_LOAD_UNSUPPORTED
             ? "unsupported native checkpoint" : "invalid native checkpoint");
    fclose(file);
    return NULL;
}

/* Consume the automatic save only after its state has been installed. */
int bebox_consume_snapshot(FILE *file)
{
    struct stat opened, named;
    if (fstat(fileno(file), &opened) == 0 && lstat(default_snapshot_path, &named) == 0 &&
        S_ISREG(named.st_mode) && named.st_dev == opened.st_dev && named.st_ino == opened.st_ino &&
        unlink(default_snapshot_path) == 0) return 0;
    fprintf(stderr, "state: could not consume %s\n", default_snapshot_path);
    return -1;
}
