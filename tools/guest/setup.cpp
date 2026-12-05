// Native BeOS PowerPC front end for the Guest Tools installation script.
#include <Alert.h>
#include <Application.h>
#include <Entry.h>
#include <Path.h>
#include <Roster.h>

#include <stdio.h>
#include <string.h>

static const char* kTitle = "Blink603 Guest Tools";

static int Alert(const char* text, const char* first, const char* second = 0,
                 const char* third = 0, alert_type type = B_INFO_ALERT)
{
    BAlert* alert = new BAlert(kTitle, text, first, second, third, B_WIDTH_AS_USUAL, type);
    alert->SetShortcut(0, 27);
    if (third) alert->SetShortcut(1, 'r');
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

int main()
{
    BApplication app("application/x-vnd.Blink603-Setup");
    char command[2000];
    if (!ScriptCommand(command, sizeof command)) {
        Alert("Open Setup directly from the mounted BLINK603_TOOLS disc.", "Close", 0, 0, B_STOP_ALERT);
        return 1;
    }
    char message[1024];
    if (RunInstaller(command, " bridge --status", message, sizeof message) &&
        strcmp(message, "unavailable\n") != 0) {
        const int component = Alert("Choose a Guest Tools component.", "Cancel", "bbvideo", "Clipboard Service");
        if (component <= 0) return 0;
        if (component == 2) {
            const char* description = strcmp(message, "autostart\n") == 0
                ? "Clipboard Service is installed and starts with BeOS. Choose how it should start."
                : "Clipboard Service connects BeOS to the Blink603 clipboard through serial port 2.";
            const int startup = Alert(description, "Cancel", "Start Now", "Start with BeOS");
            if (startup <= 0) return 0;
            const bool ok = RunInstaller(command, startup == 1 ? " bridge --manual" : " bridge --autostart",
                                         message, sizeof message);
            Alert(*message ? message : "Could not install Clipboard Service.", "Close", 0, 0,
                  ok ? B_INFO_ALERT : B_STOP_ALERT);
            return ok ? 0 : 1;
        }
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
        const int button = Alert("bbvideo is installed and a previous driver is available.", "Cancel", "Restore Previous", "Update");
        if (button <= 0) return 0;
        action = button == 1 ? " bbvideo --rollback" : " bbvideo --upgrade";
    } else if (strcmp(message, "installed\n") == 0) {
        if (Alert("bbvideo is installed. Updating saves a copy of the current driver.", "Cancel", "Update") != 1)
            return 0;
        action = " bbvideo --upgrade";
    } else {
        Alert("The installation status is unrecognized.", "Close", 0, 0, B_STOP_ALERT);
        return 1;
    }

    const bool ok = RunInstaller(command, action, message, sizeof message);
    Alert(*message ? message : "The installer returned no details.", "Close", 0, 0,
          ok ? B_INFO_ALERT : B_STOP_ALERT);
    return ok ? 0 : 1;
}
