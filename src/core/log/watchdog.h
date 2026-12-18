#pragma once

// A watchdog for the platform's main loop: the loop says what it is doing
// (beat), a thread of its own notices when it has not moved for a while and
// says where it stopped, and says again when it moves on. A WonderWall that
// hangs then leaves the reason in its log instead of nothing.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace ww {

class Watchdog
{
public:
    using Report = std::function<void(const std::string &)>;

    // `report` is called from the watchdog's own thread.
    explicit Watchdog(Report report, std::chrono::milliseconds limit = std::chrono::seconds(3));
    ~Watchdog();
    Watchdog(const Watchdog &) = delete;
    Watchdog &operator=(const Watchdog &) = delete;

    // The loop is alive and about to do `phase` (a string literal).
    void beat(const char *phase) noexcept;

private:
    void run();

    Report report_;
    std::chrono::milliseconds limit_;
    std::atomic<long long> lastBeat_; // steady clock, milliseconds
    std::atomic<const char *> phase_{"starting"};
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    std::thread thread_;
};

} // namespace ww
