#include "hobbit.h"

#include "vendor/src/core/hobbit/HobbitMachine.h"
#include "vendor/src/core/hobbit/HobbitVolume.h"
#include "vendor/src/core/host/SerialBackend.h"
#include "vendor/src/core/host/VideoSink.h"
#include "vendor/src/core/isa/Fdc82077.h"
#include "vendor/src/core/isa/Kbc8042.h"
#include "vendor/src/core/storage/DiskImage.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace bebox;

void report(char *error, size_t size, const char *message)
{
    if (error && size)
        std::snprintf(error, size, "%s", message);
}

class SerialPort final : public SerialBackend {
public:
    SerialPort(const blink_hobbit_config &config, unsigned port)
        : tx_(config.serial), rx_(config.serial_rx), user_(config.user), port_(port)
    {
    }

    void Transmit(u8 byte) override
    {
        if (tx_)
            tx_(user_, port_, byte);
    }

    int Receive() override
    {
        uint8_t byte = 0;
        return rx_ && rx_(user_, port_, &byte) == 1 ? byte : -1;
    }

private:
    decltype(blink_hobbit_config::serial) tx_;
    decltype(blink_hobbit_config::serial_rx) rx_;
    void *user_;
    unsigned port_;
};

class Frame final : public VideoSink {
public:
    unsigned width = 0;
    unsigned height = 0;
    std::vector<uint32_t> pixels;

    void FrameReady(const u32 *source, int w, int h, int stride,
        int top, int bottom) override
    {
        if (width != static_cast<unsigned>(w) || height != static_cast<unsigned>(h)) {
            pixels.resize(static_cast<size_t>(w) * h);
            width = w;
            height = h;
            top = 0;
            bottom = h;
        }
        for (int y = top; y < bottom; ++y) {
            const u32 *row = source + static_cast<size_t>(y) * stride;
            auto dest = pixels.data() + static_cast<size_t>(y) * w;
            std::transform(row, row + w, dest, [](u32 rgb) {
                return rgb | 0xff000000u;
            });
        }
    }

    void Clear()
    {
        width = 0;
        height = 0;
        pixels.clear();
    }
};

std::string path(const char *value)
{
    return value ? value : "";
}

} // namespace

int blink_hobbit_check_disk(const char *image_path, char *error, size_t size)
{
    report(error, size, "");
    if (!image_path || !*image_path) {
        report(error, size, "Choose a Hobbit hard disk image.");
        return -1;
    }
    try {
        std::string reason;
        // The manager copies the disk. A QCOW2 backing path may be relative
        // to the original directory, so the wizard imports raw images.
        auto image = bebox::RawImage::Open(image_path, true, reason);
        if (!image) {
            report(error, size, reason.c_str());
            return -1;
        }
        bebox::HobbitVolume volume(*image);
        bebox::HobbitVolume::Entry entry;
        if (!volume.Mount(reason) || !volume.Lookup("system/kernel", entry, reason)) {
            report(error, size, reason.c_str());
            return -1;
        }
        std::vector<bebox::u8> kernel;
        if (entry.size < 52 || entry.size > 32u * 1024u * 1024u ||
            !volume.ReadFile(entry, kernel, reason) || kernel.size() < 52 ||
            std::memcmp(kernel.data(), "\x7f" "ELF", 4) != 0 ||
            kernel[4] != 1 || kernel[5] != 2 || bebox::LoadBE16(kernel.data() + 18) != 0x039d) {
            report(error, size, "No bootable Hobbit kernel was found in this disk.");
            return -1;
        }
        return 0;
    } catch (const std::exception &exception) {
        report(error, size, exception.what());
        return -1;
    }
}

struct blink_hobbit {
    explicit blink_hobbit(const blink_hobbit_config &options)
        : serial{SerialPort(options, 0), SerialPort(options, 1)},
          has_serial(options.serial || options.serial_rx)
    {
        config.model = bebox::MachineConfig::kHobbit;
        if (options.ram_mb)
            config.ramMB = options.ram_mb;
        config.floppyImage = path(options.floppy);
        config.hobbitKernelPath = path(options.kernel);
        config.nvramPath = path(options.nvram);
        for (unsigned id = 0; id < 7; ++id) {
            if (options.scsi[id] && *options.scsi[id]) {
                config.scsi[id].kind = bebox::MachineConfig::ScsiTarget::kDisk;
                config.scsi[id].image = options.scsi[id];
            }
        }
    }

    SerialPort serial[2];
    bool has_serial;
    Frame frame;
    bebox::MachineConfig config;
    std::unique_ptr<bebox::HobbitMachine> machine;
};

blink_hobbit *blink_hobbit_create(const blink_hobbit_config *config,
    char *error, size_t size)
{
    report(error, size, "");
    if (!config) {
        report(error, size, "missing Hobbit configuration");
        return nullptr;
    }
    try {
        return new blink_hobbit(*config);
    } catch (const std::exception &exception) {
        report(error, size, exception.what());
    }
    return nullptr;
}

void blink_hobbit_destroy(blink_hobbit *hobbit)
{
    delete hobbit;
}

int blink_hobbit_boot(blink_hobbit *hobbit, char *error, size_t size)
{
    report(error, size, "");
    if (!hobbit) {
        report(error, size, "missing Hobbit instance");
        return -1;
    }
    try {
        std::string reason;
        if (hobbit->machine && !hobbit->machine->SavePersistentState(reason)) {
            report(error, size, reason.c_str());
            return -1;
        }
        // The old guest stays idle during initialization. If it fails, the
        // old guest still owns its disks and can resume with the same handles.
        auto machine = std::make_unique<bebox::HobbitMachine>(hobbit->config);
        if (!machine->Init(reason, hobbit->machine.get())) {
            report(error, size, reason.c_str());
            return -1;
        }
        if (hobbit->has_serial) {
            for (int port = 0; port < bebox::HobbitMachine::kSerialPorts; ++port)
                machine->SetSerialBackend(port, &hobbit->serial[port]);
        }
        machine->SetVideoSink(&hobbit->frame);
        hobbit->frame.Clear();
        hobbit->machine = std::move(machine);
        return 0;
    } catch (const std::exception &exception) {
        report(error, size, exception.what());
        return -1;
    }
}

int blink_hobbit_save(blink_hobbit *hobbit, char *error, size_t size)
{
    report(error, size, "");
    if (!hobbit || !hobbit->machine) {
        report(error, size, "Hobbit is not booted");
        return -1;
    }
    try {
        std::string reason;
        if (hobbit->machine->SavePersistentState(reason))
            return 0;
        report(error, size, reason.c_str());
    } catch (const std::exception &exception) {
        report(error, size, exception.what());
    }
    return -1;
}

void blink_hobbit_run(blink_hobbit *hobbit, uint64_t ticks)
{
    if (hobbit && hobbit->machine)
        hobbit->machine->RunFor(ticks);
}

uint64_t blink_hobbit_ticks_per_second(const blink_hobbit *hobbit)
{
    return hobbit ? uint64_t(bebox::HobbitMachine::kClockHz)
        * bebox::HobbitMachine::kTicksPerCycle : 0;
}

int blink_hobbit_frame(const blink_hobbit *hobbit, unsigned *w, unsigned *h,
    const uint32_t **pixels)
{
    const bool available = hobbit && !hobbit->frame.pixels.empty();
    if (w)
        *w = available ? hobbit->frame.width : 0;
    if (h)
        *h = available ? hobbit->frame.height : 0;
    if (pixels)
        *pixels = available ? hobbit->frame.pixels.data() : nullptr;
    return available;
}

int blink_hobbit_key(blink_hobbit *hobbit, uint8_t byte)
{
    return hobbit && hobbit->machine && hobbit->machine->Keyboard().InjectSet1(byte);
}

int blink_hobbit_mouse(blink_hobbit *hobbit, int dx, int dy_up, unsigned buttons)
{
    return hobbit && hobbit->machine && hobbit->machine->Keyboard().MouseMoved(
        std::clamp(dx, -255, 255), std::clamp(dy_up, -255, 255), 0, buttons & 7);
}

int blink_hobbit_floppy(blink_hobbit *hobbit, const char *image_path,
    char *error, size_t size)
{
    report(error, size, "");
    if (!hobbit) {
        report(error, size, "missing Hobbit instance");
        return -1;
    }
    try {
        if (!image_path) {
            if (hobbit->machine)
                hobbit->machine->Floppy()->EjectDisk(hobbit->machine->FloppyUnit());
            hobbit->config.floppyImage.clear();
            return 0;
        }
        std::string name(image_path);
        std::string reason;
        auto image = bebox::DiskImage::OpenForMount(name, false, reason,
            hobbit->machine ? hobbit->machine->Floppy()->Image(hobbit->machine->FloppyUnit())
                            : nullptr);
        if (!image) {
            report(error, size, reason.c_str());
            return -1;
        }
        if (hobbit->machine) {
            if (!hobbit->machine->Floppy()->InsertDisk(hobbit->machine->FloppyUnit(),
                    std::move(image), false, reason)) {
                report(error, size, reason.c_str());
                return -1;
            }
        } else if (!bebox::Fdc82077::SupportsImageSize(image->Size())) {
            report(error, size, "unsupported floppy image size");
            return -1;
        }
        hobbit->config.floppyImage = std::move(name);
        return 0;
    } catch (const std::exception &exception) {
        report(error, size, exception.what());
        return -1;
    }
}
