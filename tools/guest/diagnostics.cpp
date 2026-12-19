// Read-only report for BeOS PowerPC.
#include <Alert.h>
#include <Application.h>
#include <Message.h>
#include <Messenger.h>
#include <Roster.h>
#include <Screen.h>
#include <Volume.h>
#include <VolumeRoster.h>
#include <fs_info.h>
#include <sys/stat.h>

#include <stdio.h>
#include <string.h>

#include "guest_link.h"

static const char* DriverState(const char* path)
{
    struct stat file;
    return stat(path, &file) == 0 && S_ISREG(file.st_mode) ? "Present" : "Missing";
}

static const char* ColorDepth(color_space space)
{
    switch (space) {
    case B_GRAY1: return "1-bit grayscale";
    case B_GRAY8: return "8-bit grayscale";
    case B_CMAP8: return "8-bit indexed";
    case B_RGB15: case B_RGB15_BIG: case B_RGBA15: case B_RGBA15_BIG: return "15-bit RGB";
    case B_RGB16: case B_RGB16_BIG: return "16-bit RGB";
    case B_RGB24: case B_RGB24_BIG: return "24-bit RGB";
    case B_RGB32: case B_RGB32_BIG: case B_RGBA32: case B_RGBA32_BIG: return "32-bit RGB";
    default: return "Unknown color depth";
    }
}

static bool SharedDiskMounted()
{
    BVolumeRoster roster;
    BVolume volume;
    while (roster.GetNextVolume(&volume) == B_OK) {
        fs_info info;
        if (fs_stat_dev(volume.Device(), &info) == 0 &&
            strcmp(info.fsh_name, "dos") == 0 && strcasecmp(info.volume_name, "BEBOXSHARE") == 0)
            return true;
    }
    return false;
}

int main(int argc, char** argv)
{
    const bool print = argc == 2 && strcmp(argv[1], "--print") == 0;
    if (argc > 1 && !print) {
        fprintf(stderr, "Usage: DIAGNOSE [--print]\n");
        return 1;
    }

    BApplication app("application/x-vnd.Blink603-Diagnostics");
    char release[128] = "Unavailable";
    FILE* uname = popen("/bin/uname -srm", "r");
    if (uname) {
        char version[sizeof release];
        if (fgets(version, sizeof version, uname)) {
            version[strcspn(version, "\r\n")] = 0;
            if (*version) strcpy(release, version);
        }
        pclose(uname);
    }

    BScreen screen;
    char display[100] = "Unavailable";
    if (screen.IsValid()) {
        const BRect frame = screen.Frame();
        sprintf(display, "%ld x %ld, %s", (long)(frame.Width() + 1),
                (long)(frame.Height() + 1), ColorDepth(screen.ColorSpace()));
    }

    const char* signature = BLINK603_GUEST_DAEMON_SIGNATURE;
    const char* daemon = "Stopped";
    const char* daemonVersion = "";
    BMessage reply;
    if (be_roster->IsRunning(signature)) {
        daemon = "Running (older build or unavailable)";
        BMessage request(BLINK603_GUEST_DAEMON_STATUS);
        bool connected;
        if (BMessenger(signature).SendMessage(&request, &reply, 200000, 200000) == B_OK &&
            reply.FindBool("connected", &connected) == B_OK) {
            daemon = connected ? "Connected" : "Waiting on serial port 2";
            if (reply.FindString("version", &daemonVersion) != B_OK) daemonVersion = "(older build)";
        }
    } else if (strcmp(DriverState("/boot/home/config/blink603-tools/Bridge"), "Missing") == 0) {
        daemon = "Not installed";
    }

    char report[1024];
    struct stat voodoo;
    const char* driver = "/boot/home/config/add-ons/kernel/drivers/bin/thdfx";
    const char* r3Driver = "/boot/beos/system/add-ons/kernel/drivers/thdfx";
    if (strncmp(release, "BeOS 1 ", 7) == 0) driver = r3Driver;
    sprintf(report, "Blink603 Guest Diagnostics\n"
                    "Guest Tools disc: %s\n"
                    "Guest Daemon: %.63s %s\n\n"
                    "Operating system: %s\n"
                    "Display mode: %s\n"
                    "bbvideo add-on file: %s\n"
                    "Voodoo driver file: %s\n"
                    "Voodoo device (/dev/3dfx_0): %s\n"
                    "Glide library: %s\n"
                    "Mesa GL library: %s\n"
                    "glidereset: %s\n"
                    "BEBOXSHARE volume: %s",
            BLINK603_GUEST_TOOLS_DISC_ID, daemonVersion, daemon, release, display,
            DriverState("/boot/home/config/add-ons/app_server/bbvideo"),
            DriverState(driver),
            stat("/dev/3dfx_0", &voodoo) == 0 ? "Present" : "Missing",
            DriverState("/boot/home/config/lib/lib3DfxGlide2X.so"),
            DriverState("/boot/home/config/lib/libMesaGL.so"),
            DriverState("/boot/home/config/bin/glidereset"),
            SharedDiskMounted() ? "Mounted" : "Not mounted");

    if (print) puts(report);
    else (new BAlert("Blink603 Guest Diagnostics", report, "Close"))->Go();
    return 0;
}
