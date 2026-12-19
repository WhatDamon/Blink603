// Native BeOS PowerPC front end for the Guest Tools installation script.
#include <Alert.h>
#include <Application.h>
#include <Entry.h>
#include <Path.h>
#include <Roster.h>

#include <stdio.h>
#include <string.h>

#include "guest_link.h"

static const char* kTitle = BLINK603_GUEST_TOOLS_DISC_ID;

static int Alert(const char* text, const char* first, const char* second = 0,
                 const char* third = 0, alert_type type = B_INFO_ALERT)
{
    BAlert* alert = new BAlert(kTitle, text, first, second, third, B_WIDTH_FROM_WIDEST, type);
    alert->SetDefaultButton(alert->ButtonAt(0));
    alert->SetShortcut(0, 27);
    if (strcmp(second ? second : "", "Restore") == 0) alert->SetShortcut(1, 'r');
    return alert->Go();
}

static bool ScriptCommand(char* command, size_t capacity)
{
    app_info info;
    BPath path, directory;
    if (be_app->GetAppInfo(&info) != B_OK ||
        BEntry(&info.ref).GetPath(&path) != B_OK || path.GetParent(&directory) != B_OK)
        return false;

    BPath script(directory.Path(), "SCRIPTS/INSTALL.SH");
    if (BEntry(script.Path()).InitCheck() != B_OK || !BEntry(script.Path()).Exists()) {
        if (script.SetTo(directory.Path(), "SCRIPTS/INSTALL.SH;1") != B_OK || !BEntry(script.Path()).Exists())
            return false;
    }

    // Quote the image's path for the shell. Actions are chosen from static arguments.
    const char prefix[] = "/bin/sh ";
    strcpy(command, prefix);
    size_t length = sizeof prefix - 1;
    command[length++] = '\'';
    for (const char* c = script.Path(); *c; ++c) {
        if (length + 6 >= capacity) return false;
        if (*c == '\'') {
            memcpy(command + length, "'\\''", 4);
            length += 4;
        } else {
            command[length++] = *c;
        }
    }
    command[length++] = '\'';
    command[length] = 0;
    return true;
}

static bool RunInstaller(const char* base, const char* args, char* output, size_t capacity)
{
    output[0] = 0;
    char command[2048];
    if (strlen(base) + strlen(args) + sizeof " 2>&1" > sizeof command) return false;
    sprintf(command, "%s%s 2>&1", base, args);
    FILE* child = popen(command, "r");
    if (!child) {
        strcpy(output, "Could not launch the Guest Tools installer.");
        return false;
    }
    size_t used = 0;
    char chunk[256];
    while (fgets(chunk, sizeof chunk, child)) {
        size_t length = strlen(chunk);
        if (length >= capacity - used) length = capacity - used - 1;
        memcpy(output + used, chunk, length);
        used += length;
    }
    output[used] = 0;
    return pclose(child) == 0;
}

static int ManageDaemon(const char* command, char* message, size_t capacity)
{
    for (;;) {
        if (!RunInstaller(command, " bridge --status", message, capacity)) return 1;
        if (strcmp(message, "unavailable\n") == 0) return 0;
        const bool removeOnly = strcmp(message, "remove-only\n") == 0;
        const bool missing = strcmp(message, "missing\n") == 0;
        const bool autostart = strcmp(message, "autostart\n") == 0;
        const char* action = " bridge --install";
        if (removeOnly) {
            if (Alert("Guest Daemon cannot run on this BeOS release. Remove its files and startup entries?",
                      "Cancel", "Remove") != 1) return 0;
            action = " bridge --remove";
        } else if (missing) {
            if (Alert("Install Guest Daemon files?", "Cancel", "Install") != 1) return 0;
        } else {
            const int section = Alert(autostart ? "Guest Daemon starts with BeOS."
                                               : "Guest Daemon is installed.",
                                      "Close", "Run / Startup", "Update / Remove");
            if (section <= 0) return 0;
            if (section == 1) {
                const int choice = Alert("Choose what to change.", "Back", "Running Now", "At Startup");
                if (choice <= 0) continue;
                if (choice == 1) {
                    const int run = Alert("Control Guest Daemon for this session.", "Back", "Start Now", "Stop");
                    if (run <= 0) continue;
                    action = run == 1 ? " bridge --start" : " bridge --stop";
                } else {
                    if (Alert("Change the startup setting?", "Back", autostart ? "Disable" : "Enable") != 1)
                        continue;
                    action = autostart ? " bridge --disable-autostart" : " bridge --enable-autostart";
                }
            } else {
                const int choice = Alert("Manage the installed Guest Daemon.", "Back", "Update", "Remove");
                if (choice <= 0) continue;
                if (choice == 2) {
                    if (Alert("Remove Guest Daemon and its startup entries?", "Cancel", "Remove") != 1)
                        continue;
                    action = " bridge --remove";
                }
            }
        }
        const bool ok = RunInstaller(command, action, message, capacity);
        Alert(*message ? message : "Could not manage Guest Daemon.", "OK", 0, 0,
              ok ? B_INFO_ALERT : B_STOP_ALERT);
    }
}

int main()
{
    BApplication app("application/x-vnd.Blink603-Setup");
    char command[2000];
    if (!ScriptCommand(command, sizeof command)) {
        Alert("Open Setup directly from the mounted BLINK603_TOOLS disc.", "Close", 0, 0, B_STOP_ALERT);
        return 1;
    }
    char message[1024];
    const bool hasDaemon = RunInstaller(command, " bridge --status", message, sizeof message) &&
        strcmp(message, "unavailable\n") != 0;
    const int component = Alert("Blink603 Guest Tools " BLINK603_GUEST_TOOLS_VERSION "\nChoose a component.", "Cancel", "Display",
                                hasDaemon ? "Guest Daemon" : 0);
    if (component <= 0) return 0;
    if (component == 2) return ManageDaemon(command, message, sizeof message);

    const bool voodooInstalled = RunInstaller(command, " voodoo --status", message, sizeof message) &&
        strcmp(message, "installed\n") == 0;
    const bool experimental = strcmp(message, "available-r3\n") == 0;
    const bool hasVoodoo = voodooInstalled || experimental || strcmp(message, "available\n") == 0;
    const int driver = Alert("Choose a display driver.", "Cancel", "bbvideo", hasVoodoo ? "Voodoo" : 0);
    if (driver <= 0) return 0;
    if (driver == 2) {
        const char* action = " voodoo";
        if (voodooInstalled) {
            const int choice = Alert("Manage the installed Voodoo driver.", "Cancel", "Update", "Remove");
            if (choice <= 0) return 0;
            if (choice == 2) {
                if (Alert("Remove the installed Voodoo driver?", "Cancel", "Remove") != 1) return 0;
                action = " voodoo --remove";
            } else {
                const bool backup = BEntry("/boot/home/config/blink603-tools/voodoo.previous").Exists();
                const int update = Alert("Install from this disc or restore a previous installation?",
                                         "Cancel", "Install", backup ? "Restore" : 0);
                if (update <= 0) return 0;
                action = update == 2 ? " voodoo --rollback" : " voodoo --upgrade";
            }
        } else {
            const char* prompt = experimental
                ? "Install the experimental BeOS R3 Voodoo driver?\n\n"
                  "Keep your desktop display adapter and enable Voodoo after shutdown."
                : "Install Voodoo Graphics for Glide and Mesa 3D?\n\n"
                  "After shutdown, enable the Voodoo accelerator and keep your desktop display adapter.";
            if (Alert(prompt, "Cancel", "Install") != 1) return 0;
        }
        const bool ok = RunInstaller(command, action, message, sizeof message);
        Alert(*message ? message : "Could not change the Voodoo installation.", "Close", 0, 0,
              ok ? B_INFO_ALERT : B_STOP_ALERT);
        return ok ? 0 : 1;
    }
    if (!RunInstaller(command, " bbvideo --status", message, sizeof message)) {
        Alert(*message ? message : "Could not read bbvideo installation status.", "Close", 0, 0, B_STOP_ALERT);
        return 1;
    }

    const char* action;
    if (strcmp(message, "blocked\n") == 0) {
        Alert("An existing file blocks installation at the bbvideo driver path.", "Close", 0, 0, B_STOP_ALERT);
        return 1;
    } else if (strcmp(message, "missing\n") == 0) {
        if (Alert("Install the bbvideo display driver. Shut down BeOS afterward and select bbvideo in Blink603.", "Cancel", "Install") != 1)
            return 0;
        action = " bbvideo";
    } else if (strcmp(message, "rollback\n") == 0) {
        const int button = Alert("Update bbvideo or restore the previous driver.", "Cancel", "Restore", "Update");
        if (button <= 0) return 0;
        action = button == 1 ? " bbvideo --rollback" : " bbvideo --upgrade";
    } else if (strcmp(message, "installed\n") == 0) {
        const int button = Alert("Manage the installed bbvideo driver.", "Cancel", "Remove", "Update");
        if (button <= 0) return 0;
        if (button == 1 && Alert("Remove bbvideo? Select a working display adapter before the next boot.",
                                 "Cancel", "Remove") != 1) return 0;
        action = button == 1 ? " bbvideo --remove" : " bbvideo --upgrade";
    } else {
        Alert("The installation status is unrecognized.", "Close", 0, 0, B_STOP_ALERT);
        return 1;
    }

    const bool ok = RunInstaller(command, action, message, sizeof message);
    Alert(*message ? message : "The installer returned no details.", "Close", 0, 0,
          ok ? B_INFO_ALERT : B_STOP_ALERT);
    return ok ? 0 : 1;
}
