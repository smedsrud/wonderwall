#include "core/log/watchdog.h"

namespace ww {

namespace {
long long nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace

Watchdog::Watchdog(Report report, std::chrono::milliseconds limit)
    : report_(std::move(report)), limit_(limit), lastBeat_(nowMs()), thread_([this] { run(); })
{
}

Watchdog::~Watchdog()
{
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

void Watchdog::beat(const char *phase) noexcept
{
    phase_.store(phase, std::memory_order_relaxed);
    lastBeat_.store(nowMs(), std::memory_order_release);
}

void Watchdog::run()
{
    long long stalledSince = 0; // the beat the stall was reported for; 0: none
    const char *stalledIn = "";
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        wake_.wait_for(lock, std::chrono::milliseconds(500));
        if (stop_)
            break;
        const long long beat = lastBeat_.load(std::memory_order_acquire);
        const long long idle = nowMs() - beat;
        if (!stalledSince && idle > limit_.count()) {
            stalledSince = beat;
            stalledIn = phase_.load(std::memory_order_relaxed);
            report_("watchdog: the main loop has not moved for " + std::to_string(idle / 1000) +
                    " s; it was busy with: " + stalledIn);
        } else if (stalledSince && beat != stalledSince) {
            report_("watchdog: the main loop moves again after " + std::to_string((beat - stalledSince) / 1000) +
                    " s (it was busy with: " + stalledIn + ")");
            stalledSince = 0;
        }
    }
}

} // namespace ww
