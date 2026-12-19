#include "device.hpp"
#include <hidapi.h>
#ifdef __APPLE__
#include <hidapi_darwin.h>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>

namespace ja11 {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
namespace {
class HidLink final : public Link {
    std::unique_ptr<hid_device, decltype(&hid_close)> device;
    Clock::time_point nextCommand{};
public:
    explicit HidLink(hid_device* handle) : device(handle, hid_close) {}

    void send(const Bytes& packet) override {
        std::this_thread::sleep_until(nextCommand);
        const int count = hid_write(device.get(), packet.data(), packet.size());
        // The Windows backend pads to the descriptor's output report length.
        if (count < static_cast<int>(packet.size()))
            throw std::runtime_error("USB write failed. Reconnect the JA11 and try again.");
        nextCommand = Clock::now() + 200ms;
    }

    Bytes receive(Register reg, int band) override {
        const auto deadline = Clock::now() + 1200ms;
        while (Clock::now() < deadline) {
            std::array<uint8_t, 65> buffer{};
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
            const int count = hid_read_timeout(device.get(), buffer.data(), buffer.size(),
                                               std::max(1, static_cast<int>(left.count())));
            if (count < 0) throw std::runtime_error("USB read failed. Reconnect the JA11 and try again.");
            if (count == 0) break;
            auto payload = responsePayload(std::span(buffer).first(count), reg, band);
            if (!payload.empty()) return payload;
        }
        throw std::runtime_error("JA11 timed out. Close other DAC controllers and try again.");
    }
    void waitForProgram() override { std::this_thread::sleep_for(850ms); }
};

std::set<std::string> devicePaths() {
    if (hid_init() != 0) throw std::runtime_error("Could not initialize USB HID access.");
#ifdef __APPLE__
    hid_darwin_set_open_exclusive(0);
#endif
    std::unique_ptr<hid_device_info, decltype(&hid_free_enumeration)> devices(
        hid_enumerate(0x2972, 0), hid_free_enumeration);
    std::set<std::string> paths;
    for (auto* d = devices.get(); d; d = d->next) {
        if ((d->product_id == 0x0101 || d->product_id == 0x0102) && d->path)
            paths.emplace(d->path);
    }
    return paths;
}
}

UsbWorker::UsbWorker() : thread(&UsbWorker::run, this) {}

UsbWorker::~UsbWorker() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    ready.notify_one();
    thread.join();
}

std::future<Preset> UsbWorker::readActivePreset() {
    return submit([] {
        auto device = openDevice();
        return readCurve(*device);
    });
}

std::future<Preset> UsbWorker::applyPreset(Preset preset) {
    return submit([preset] {
        auto device = openDevice();
        applyCurve(*device, preset);
        return preset;
    });
}

void UsbWorker::run() {
    for (;;) {
        std::packaged_task<void()> job;
        {
            std::unique_lock lock(mutex);
            ready.wait(lock, [this] { return stopping || !jobs.empty(); });
            if (jobs.empty()) break;
            job = std::move(jobs.front());
            jobs.pop_front();
        }
        job();
    }
    hid_exit();
}

bool devicePresent() { return !devicePaths().empty(); }

std::unique_ptr<Link> openDevice() {
    auto paths = devicePaths();
    if (paths.empty()) throw std::runtime_error("JA11 not found. Plug it in and try again.");
    std::unique_ptr<Link> result;
    std::string problem = "Cannot open the JA11. Check USB permissions and close other controllers.";
    for (const auto& path : paths) {
        auto handle = hid_open_path(path.c_str());
        if (!handle) continue;
        auto candidate = std::make_unique<HidLink>(handle);
        // A composite DAC can expose consumer controls as well as the EQ endpoint.
        // Identify the endpoint with a read before any change of device state.
        try { activeProgram(*candidate); }
        catch (const std::runtime_error& e) { problem = e.what(); continue; }
        if (result) throw std::runtime_error("Multiple JA11 controls found. Connect one DAC at a time.");
        result = std::move(candidate);
    }
    if (!result) throw std::runtime_error(problem);
    return result;
}
}
