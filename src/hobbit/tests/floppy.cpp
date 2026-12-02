#include "core/isa/DmaChannels.h"
#include "core/isa/Fdc82077.h"

#include <cstdio>
#include <memory>
#include <string>

namespace {

using namespace bebox;

class TestDisk final : public DiskImage {
public:
    u64 Size() const override { return 1474560; }
    bool IsReadOnly() const override { return false; }
    bool Read(u64, void *, size_t) override { return true; }
    bool Write(u64, const void *, size_t) override { return true; }
    std::string Path() const override { return "test disk"; }
    const char *Format() const override { return "memory"; }
};

class TestDma final : public DmaChannels {
public:
    u32 Transfer(int, void *, u32 length, bool &terminal) override
    {
        terminal = true;
        ++transfers;
        return length;
    }

    bool IsMasked(int) const override { return false; }
    int transfers = 0;
};

bool test_eject_during_read()
{
    Scheduler scheduler;
    TestDma dma;
    constexpr u64 clock = 100000000;
    Fdc82077 controller(scheduler, clock, dma);
    controller.SetResetPolling(false);
    controller.IoWrite8(0x3f2, 0x2d); // select unit 1 and enable it
    std::string error;
    if (!controller.InsertDisk(1, std::make_unique<TestDisk>(), false, error))
        return false;

    const u8 read_sector[] = {0x06, 1, 0, 0, 1, 2, 18, 0x1b, 0xff};
    for (u8 byte : read_sector)
        controller.IoWrite8(0x3f5, byte);
    if (controller.IoRead8(0x3f4) != 0x10)
        return false;

    controller.EjectDisk(1);
    if (controller.IoRead8(0x3f4) != 0xd0
        || controller.IoRead8(0x3f5) != 0x41
        || controller.IoRead8(0x3f5) != 0x01)
        return false;

    scheduler.SetNow(clock);
    scheduler.RunDue(clock);
    return dma.transfers == 0;
}

} // namespace

int main()
{
    if (test_eject_during_read())
        return 0;
    std::fputs("eject should abort the pending floppy DMA read\n", stderr);
    return 1;
}
