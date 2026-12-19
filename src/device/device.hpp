#pragma once
#include "protocol.hpp"
#include <condition_variable>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

namespace ja11 {
// HIDAPI's macOS manager is scheduled on the run loop of the thread that
// initializes it. Run all USB jobs and hid_exit on that same long-lived thread.
class UsbWorker {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::packaged_task<void()>> jobs;
    bool stopping = false;
    std::thread thread;
    void run();
public:
    UsbWorker();
    ~UsbWorker();

    std::future<Preset> readActivePreset();
    std::future<Preset> applyPreset(Preset preset);

    template<class F>
    auto submit(F work) {
        std::packaged_task<std::invoke_result_t<F>()> task(std::move(work));
        auto result = task.get_future();
        {
            std::lock_guard lock(mutex);
            jobs.emplace_back([task = std::move(task)]() mutable { task(); });
        }
        ready.notify_one();
        return result;
    }
};

bool devicePresent();
std::unique_ptr<Link> openDevice();
}
