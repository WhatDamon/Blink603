// Guest Daemon endpoint for BeOS PowerPC on the second serial port.
#include <Application.h>
#include <Clipboard.h>
#include <Message.h>
#include <Messenger.h>
#include <Roster.h>
#include <SerialPort.h>

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "guest_link.h"

static const char shutdownRequest[] = "/boot/home/config/blink603-tools/ShutdownRequest";
static const char bridgeSignature[] = BLINK603_GUEST_DAEMON_SIGNATURE;
static const char toolsVersion[] = BLINK603_GUEST_TOOLS_DISC_ID;
enum { BRIDGE_SHUTDOWN_FAILED = 'b6sf' };

static int DaemonCommand(const char* command)
{
    const bool running = be_roster->IsRunning(bridgeSignature);
    if (strcmp(command, "--running") == 0) return running ? 0 : 1;
    BMessenger daemon(bridgeSignature);
    if (strcmp(command, "--stop") == 0) {
        if (!running) return 0;
        BMessage quit(B_QUIT_REQUESTED);
        if (daemon.SendMessage(&quit, (BHandler*)0, 500000) == B_OK) {
            for (int i = 0; i < 20; ++i) {
                if (!be_roster->IsRunning(bridgeSignature)) return 0;
                snooze(100000);
            }
        }
        fprintf(stderr, "Could not stop Guest Daemon. Restart BeOS and try again.\n");
        return 1;
    }
    if (strcmp(command, "--ready") && strcmp(command, "--connection")) return 2;
    BMessage request(BLINK603_GUEST_DAEMON_STATUS), reply;
    bool connected = false;
    if (daemon.SendMessage(&request, &reply, 200000, 200000) != B_OK ||
        reply.FindBool("connected", &connected) != B_OK) return 1;
    if (strcmp(command, "--connection") == 0) {
        const char* version = 0;
        reply.FindString("version", &version);
        printf("Guest Daemon %s is running. %s\n", version ? version : "(older build)",
               connected ? "Connected to Blink603." : "Waiting for Blink603 on serial port 2.");
    }
    return 0;
}

static bool OpenPort(BSerialPort& port)
{
    if (port.Open("serial2") < 0) return false;
    port.SetBlocking(false);
    port.SetDataRate(B_115200_BPS);
    port.SetDataBits(B_DATA_BITS_8);
    port.SetStopBits(B_STOP_BITS_1);
    port.SetParityMode(B_NO_PARITY);
    port.SetFlowControl(B_NOFLOW_CONTROL);
    return true;
}

static bool SaveShutdownRequest(unsigned session, unsigned sequence)
{
    unlink(shutdownRequest);
    const int fd = open(shutdownRequest, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return false;
    char record[32];
    const int length = sprintf(record, "%u %u\n", session, sequence);
    const bool saved = write(fd, record, length) == length;
    const bool closed = close(fd) == 0;
    if (!saved || !closed) unlink(shutdownRequest);
    return saved && closed;
}

// The finish script runs after BeOS has closed ordinary applications.
static int ReportShutdownFinish()
{
    FILE* file = fopen(shutdownRequest, "r");
    if (!file) return 0;
    unsigned session = 0, sequence = 0;
    const bool valid = fscanf(file, "%u %u", &session, &sequence) == 2 && session && sequence;
    fclose(file);
    unlink(shutdownRequest);
    if (!valid) return 0;

    BSerialPort port;
    if (!OpenPort(port)) return 1;
    unsigned char wire[GUEST_LINK_WIRE_LIMIT];
    const size_t size = guest_link_encode(wire, GUEST_LINK_SHUTDOWN_FINISH, session, sequence, 0, 0);
    size_t offset = 0;
    const bigtime_t deadline = system_time() + 500000;
    while (offset < size && system_time() < deadline) {
        const ssize_t n = port.Write(wire + offset, size - offset);
        if (n > 0) offset += n;
        else snooze(10000);
    }
    if (offset == size) snooze(30000);
    return offset == size ? 0 : 1;
}

static int32 RequestShutdown(void*)
{
    if (system("/bin/shutdown") == 0) return 0;
    be_app->PostMessage(BRIDGE_SHUTDOWN_FAILED);
    return 1;
}

class GuestBridge : public BApplication {
public:
    GuestBridge()
        : BApplication(bridgeSignature),
          opened(false), enabled(false), session(0), lastSequence(0),
          outgoing(0), clipboardCount(0), lastHello(0), nextDiscovery(0), txSize(0), txOffset(0),
          replyType(0), shutdownSession(0), shutdownSequence(0), shutdownTime(0),
          shutdownReply(0), shutdownReplyPending(false)
    {
        memset(&frame, 0, sizeof frame);
    }

    void ReadyToRun()
    {
        if (!OpenPort(port)) {
            fprintf(stderr, "Could not open serial port 2.\n");
            PostMessage(B_QUIT_REQUESTED);
            return;
        }
        unlink(shutdownRequest);
        nonce = (unsigned)system_time();
        if (!nonce) nonce = 1;
        opened = true;
        SetPulseRate(20000);
    }

    void MessageReceived(BMessage* message)
    {
        if (message->what == BLINK603_GUEST_DAEMON_STATUS) {
            BMessage reply(B_REPLY);
            if (opened) {
                reply.AddBool("connected", lastHello && system_time() - lastHello <= 5000000);
                reply.AddString("version", toolsVersion + sizeof BLINK603_GUEST_TOOLS_DISC_PREFIX - 1);
                message->SendReply(&reply);
            }
        } else if (message->what == BRIDGE_SHUTDOWN_FAILED) {
            unlink(shutdownRequest);
            shutdownReply = GUEST_LINK_REJECT;
            shutdownTime = 0;
            shutdownReplyPending = true;
        } else {
            BApplication::MessageReceived(message);
        }
    }

    void Pulse()
    {
        if (!opened) return;
        if (lastHello && system_time() - lastHello > 5000000) {
            lastHello = 0;
            enabled = false;
            session = 0;
            txSize = txOffset = 0;
            replyType = 0;
        }
        unsigned char buffer[512];
        const ssize_t count = port.Read(buffer, sizeof buffer);
        for (ssize_t i = 0; i < count; ++i) {
            if (guest_link_receive(&frame, buffer[i])) Receive();
        }
        if (!txSize && shutdownReplyPending) {
            // The command can report failure after the ordinary link timed out.
            txSize = guest_link_encode(tx, shutdownReply, shutdownSession, shutdownSequence, 0, 0);
            shutdownReplyPending = false;
        }
        if (!txSize && replyType) {
            Queue(replyType, replySequence);
            replyType = 0;
        }
        if (!txSize && system_time() >= nextDiscovery) {
            txSize = guest_link_encode(tx, GUEST_LINK_DISCOVER, nonce, GUEST_LINK_CAP_SHUTDOWN, 0, 0);
            const unsigned char* version = (const unsigned char*)toolsVersion + sizeof BLINK603_GUEST_TOOLS_DISC_PREFIX - 1;
            txSize += guest_link_encode(tx + txSize, GUEST_LINK_DISCOVER, nonce, GUEST_LINK_CAP_SHUTDOWN,
                                        version, sizeof BLINK603_GUEST_TOOLS_VERSION - 1);
            nextDiscovery = system_time() + 1000000;
        }
        if (!txSize && enabled) PollClipboard();
        if (txSize) {
            // Keep each write small enough for the BeOS serial driver to buffer.
            const size_t room = txSize - txOffset;
            const ssize_t written = port.Write(tx + txOffset, room < 128 ? room : 128);
            if (written > 0) txOffset += written;
            if (txOffset == txSize) txSize = txOffset = 0;
        }
    }

private:
    void Queue(int type, unsigned sequence, const unsigned char* data = 0, size_t length = 0)
    {
        if (!txSize) txSize = guest_link_encode(tx, type, session, sequence, data, length);
    }

    void Reply(int type, unsigned sequence)
    {
        if (!txSize) Queue(type, sequence);
        else {
            replyType = type;
            replySequence = sequence;
        }
    }

    void Receive()
    {
        if (frame.type == GUEST_LINK_HELLO && frame.session && frame.length == 1) {
            if (session != frame.session) {
                session = frame.session;
                lastSequence = outgoing = 0;
                enabled = false;
                txSize = txOffset = 0;
                replyType = 0;
            }
            const bool watching = guest_link_payload(&frame)[0] == 1;
            if (watching && !enabled && be_clipboard->Lock()) {
                clipboardCount = be_clipboard->LocalCount();
                be_clipboard->Unlock();
            }
            enabled = watching;
            lastHello = system_time();
            Reply(GUEST_LINK_READY, frame.sequence);
            return;
        }
        if (frame.type == GUEST_LINK_SHUTDOWN && session && frame.session == session &&
            frame.sequence && !frame.length) {
            StartShutdown(frame.sequence);
            return;
        }
        if (frame.type != GUEST_LINK_TEXT || !session || frame.session != session || !frame.sequence) return;
        if (frame.sequence == lastSequence) {
            Reply(GUEST_LINK_ACK, frame.sequence);
            return;
        }
        if (!guest_link_valid_text(guest_link_payload(&frame), frame.length) || !be_clipboard->Lock()) {
            Reply(GUEST_LINK_REJECT, frame.sequence);
            return;
        }
        bool committed = false;
        if (be_clipboard->Clear() == B_OK &&
            be_clipboard->Data()->AddData("text/plain", B_MIME_TYPE, guest_link_payload(&frame),
                                         frame.length, false) == B_OK)
            committed = be_clipboard->Commit() == B_OK;
        if (committed) {
            lastSequence = frame.sequence;
            clipboardCount = be_clipboard->LocalCount();
        }
        be_clipboard->Unlock();
        Reply(committed ? GUEST_LINK_ACK : GUEST_LINK_REJECT, frame.sequence);
    }

    void StartShutdown(unsigned sequence)
    {
        if (shutdownSession == session && shutdownSequence == sequence) {
            shutdownReplyPending = true;
            return;
        }
        if (shutdownTime && system_time() - shutdownTime < 20000000) {
            Reply(GUEST_LINK_REJECT, sequence);
            return;
        }
        if (!SaveShutdownRequest(session, sequence)) {
            Reply(GUEST_LINK_REJECT, sequence);
            return;
        }
        const thread_id thread = spawn_thread(RequestShutdown, "Blink603 shutdown", B_NORMAL_PRIORITY, 0);
        if (thread < B_OK || resume_thread(thread) != B_OK) {
            if (thread >= B_OK) kill_thread(thread);
            unlink(shutdownRequest);
            Reply(GUEST_LINK_REJECT, sequence);
            return;
        }
        shutdownSession = session;
        shutdownSequence = sequence;
        shutdownTime = system_time();
        shutdownReply = GUEST_LINK_ACK;
        shutdownReplyPending = true;
    }

    void PollClipboard()
    {
        if (be_clipboard->SystemCount() == clipboardCount || !be_clipboard->Lock()) return;
        clipboardCount = be_clipboard->LocalCount();
        const void* data;
        ssize_t size;
        if (be_clipboard->Data()->FindData("text/plain", B_MIME_TYPE, &data, &size) == B_OK && size > 0) {
            const unsigned char* text = (const unsigned char*)data;
            if (text[size - 1] == 0) --size;
            if (guest_link_valid_text(text, size)) Queue(GUEST_LINK_TEXT, ++outgoing, text, size);
        }
        be_clipboard->Unlock();
    }

    BSerialPort port;
    bool opened, enabled;
    unsigned session, lastSequence, outgoing, nonce;
    uint32 clipboardCount;
    bigtime_t lastHello, nextDiscovery;
    guest_link_frame frame;
    unsigned char tx[GUEST_LINK_WIRE_LIMIT];
    size_t txSize, txOffset;
    int replyType;
    unsigned replySequence, shutdownSession, shutdownSequence;
    bigtime_t shutdownTime;
    int shutdownReply;
    bool shutdownReplyPending;
};

int main(int argc, char** argv)
{
    if (argc == 2 && strcmp(argv[1], "--shutdown-finish") == 0)
        return ReportShutdownFinish();
    if (argc == 2) return DaemonCommand(argv[1]);
    GuestBridge app;
    app.Run();
    return 0;
}
