// Run under DR8, independently of the clipboard service.
#include <Application.h>
#include <Clipboard.h>
#include <InterfaceDefs.h>
#include <OS.h>
#include <stdio.h>
#include <string.h>

int main()
{
    BApplication app('T8CP');
    if (set_screen_space(0, B_8_BIT_1024x768, FALSE) != 0) return 2;
    const char expected[] = "Blink603 \342\234\223";
    for (int n = 0; n < 200; ++n) {
        if (be_clipboard->Lock()) {
            long size = 0;
            const char *text = be_clipboard->FindText(&size);
            if (text && size >= sizeof expected - 1 && !memcmp(text, expected, sizeof expected - 1)) {
                be_clipboard->Clear();
                be_clipboard->AddText("Guest: Blink603 \342\234\223");
                be_clipboard->Commit();
                be_clipboard->Unlock();
                puts("CLIPBOARD_OK");
                return 0;
            }
            be_clipboard->Unlock();
        }
        snooze(100000);
    }
    return 1;
}
