// Built by the PowerPC guest compiler. Exercise the guest's real system clipboard.
#include <Application.h>
#include <Clipboard.h>
#include <Message.h>
#include <TextView.h>
#include <string.h>

int main()
{
    BApplication app("application/x-vnd.Blink603-ClipboardProbe");
    BTextView view(BRect(0, 0, 300, 160), "text", BRect(0, 0, 300, 160), 0);
    const char expected[] = "Blink603 \342\234\223";
    const char reply[] = "Guest: Blink603 \342\234\223";
    for (int i = 0; i < 400; ++i) {
        view.SelectAll();
        view.Paste(be_clipboard);
        if (!strcmp(view.Text(), expected)) {
            if (!be_clipboard->Lock()) return 2;
            bool ok = be_clipboard->Clear() == B_OK &&
                be_clipboard->Data()->AddData("text/plain", B_MIME_TYPE, reply, strlen(reply), false) == B_OK &&
                be_clipboard->Commit() == B_OK;
            be_clipboard->Unlock();
            return ok ? 0 : 3;
        }
        snooze(100000);
    }
    return 1;
}
