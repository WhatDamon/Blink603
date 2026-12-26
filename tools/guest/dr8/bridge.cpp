// BeOS DR8 uses a text clipboard and the original Serial Kit.
#include <Application.h>
#include <Clipboard.h>
#include <SerialPort.h>
#include <OS.h>
#include <string.h>
#include "guest_link.h"

static guest_link_frame frame;
static unsigned char wire[GUEST_LINK_WIRE_LIMIT];
static unsigned char previous[GUEST_LINK_TEXT_LIMIT + 1];
static unsigned session, received, outgoing;
static int watching;
static double lastHello;

static int sendFrame(BSerialPort& port, int type, unsigned id, unsigned sequence,
                     const unsigned char *data, size_t length)
{
    size_t size = guest_link_encode(wire, type, id, sequence, data, length);
    size_t sent = 0;
    double deadline = system_time() + 3000000;
    // DR8 can interleave consecutive FIFO loads when a write spans 16 bytes.
    // Give each batch time to drain at 115200 baud, including the final one.
    while (sent < size) {
        long n = port.Write(wire + sent, size - sent > 16 ? 16 : size - sent);
        if (n > 0) {
            sent += n;
            deadline = system_time() + 3000000;
        } else if (system_time() >= deadline) return 0;
        snooze(2000);
    }
    return 1;
}

static void clipboard(BSerialPort& port, int baseline)
{
    if (!be_clipboard->Lock()) return;
    long count = 0;
    const unsigned char *text = (const unsigned char *)be_clipboard->FindText(&count);
    if (text && count > 0 && text[count - 1] == 0) --count;
    int changed = 0;
    if (text && count > 0 && count <= GUEST_LINK_TEXT_LIMIT && guest_link_valid_text(text, count)) {
        changed = strlen((const char *)previous) != count || memcmp(previous, text, count);
        memcpy(previous, text, count);
        previous[count] = 0;
    } else previous[0] = 0;
    be_clipboard->Unlock();
    if (changed && !baseline)
        sendFrame(port, GUEST_LINK_TEXT, session, ++outgoing, previous, count);
}

static void handle(BSerialPort& port)
{
    const unsigned char *payload = guest_link_payload(&frame);
    if (frame.type == GUEST_LINK_HELLO && frame.session && frame.length == 1) {
        if (session != frame.session) {
            received = outgoing = watching = 0;
            session = frame.session;
        }
        if (!watching && payload[0] == 1) clipboard(port, 1);
        watching = payload[0] == 1;
        lastHello = system_time();
        sendFrame(port, GUEST_LINK_READY, session, frame.sequence, 0, 0);
        return;
    }
    if (!session || frame.session != session || !frame.sequence || frame.type != GUEST_LINK_TEXT) return;
    if (frame.sequence != received && guest_link_valid_text(payload, frame.length) && be_clipboard->Lock()) {
        memcpy(previous, payload, frame.length);
        previous[frame.length] = 0;
        be_clipboard->Clear();
        be_clipboard->AddText((const char *)previous);
        be_clipboard->Commit();
        be_clipboard->Unlock();
        received = frame.sequence;
    }
    sendFrame(port, received == frame.sequence ? GUEST_LINK_ACK : GUEST_LINK_REJECT,
              session, frame.sequence, 0, 0);
}

int main()
{
    BApplication app('B6D8');
    BSerialPort port;
    if (port.Open("serial2") < 0) return 1;
    port.SetBlocking(FALSE);
    port.SetDataRate(B_115200_BPS);
    port.SetDataBits(B_DATA_BITS_8);
    port.SetStopBits(B_STOP_BITS_1);
    port.SetParityMode(B_NO_PARITY);
    port.SetFlowControl(B_NOFLOW_CONTROL);
    unsigned nonce = ((unsigned)system_time()) | 1;
    double discover = 0;
    const unsigned char version[] = BLINK603_GUEST_TOOLS_VERSION "-dr8";
    for (;;) {
        unsigned char bytes[512];
        long n = port.Read(bytes, sizeof bytes);
        for (long i = 0; i < n; ++i)
            if (guest_link_receive(&frame, bytes[i])) handle(port);
        double now = system_time();
        if (now >= discover) {
            sendFrame(port, GUEST_LINK_DISCOVER, nonce, 0, version, sizeof version - 1);
            discover = now + 1000000;
        }
        if (now - lastHello > 5000000) session = watching = 0;
        if (watching) clipboard(port, 0);
        snooze(20000);
    }
}
