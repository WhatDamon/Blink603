// Clipboard endpoint for BeOS PowerPC. Only the dedicated second serial port is used.
#include <Application.h>
#include <Clipboard.h>
#include <Message.h>
#include <SerialPort.h>

#include <string.h>

#include "guest_link.h"

class GuestBridge : public BApplication {
public:
    GuestBridge()
        : BApplication("application/x-vnd.Blink603-Bridge"),
          opened(false), enabled(false), session(0), lastSequence(0),
          outgoing(0), clipboardCount(0), lastHello(0), nextDiscovery(0), txSize(0), txOffset(0), replyType(0)
    {
        memset(&frame, 0, sizeof frame);
    }

    void ReadyToRun()
    {
        if (port.Open("serial2") < 0) {
            PostMessage(B_QUIT_REQUESTED);
            return;
        }
        port.SetBlocking(false);
        port.SetDataRate(B_115200_BPS);
        port.SetDataBits(B_DATA_BITS_8);
        port.SetStopBits(B_STOP_BITS_1);
        port.SetParityMode(B_NO_PARITY);
        port.SetFlowControl(B_NOFLOW_CONTROL);
        nonce = (unsigned)system_time();
        if (!nonce) nonce = 1;
        opened = true;
        SetPulseRate(20000);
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
        if (!txSize && replyType) {
            Queue(replyType, replySequence);
            replyType = 0;
        }
        if (!txSize && system_time() >= nextDiscovery) {
            txSize = guest_link_encode(tx, GUEST_LINK_DISCOVER, nonce, 0, 0, 0);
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
    unsigned replySequence;
};

int main()
{
    GuestBridge app;
    app.Run();
    return 0;
}
