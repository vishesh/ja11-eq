#include "device/device.hpp"
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string_view>

int main(int argc, char** argv) {
    const bool hardware = argc == 2 && std::string_view(argv[1]) == "--connected";
    try {
        std::atomic_bool drained{false};
        {
            ja11::UsbWorker worker;
            auto owner = worker.submit([] { return std::this_thread::get_id(); }).get();
            for (int i = 0; i < 20; ++i) {
                worker.submit([&] {
                    if (owner != std::this_thread::get_id())
                        throw std::runtime_error("USB worker changed threads between polls.");
                    if (hardware && !ja11::devicePresent())
                        throw std::runtime_error("JA11 is missing during detection.");
                }).get();
                if (hardware) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (hardware) {
                worker.submit([] {
                    auto device = ja11::openDevice();
                    const auto preset = ja11::readCurve(*device);
                    std::cout << ja11::saveText(preset);
                }).get();
                if (!worker.submit(ja11::devicePresent).get())
                    throw std::runtime_error("JA11 is missing after reading.");
            }
            worker.submit([&] { drained = true; });
        }
        return drained ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
