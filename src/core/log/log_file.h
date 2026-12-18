#pragma once

// `--log FILE`: every log line also goes to a file, with a UTC timestamp,
// so a kiosk can be diagnosed afterwards (also over SSH). When the file
// passes `maxBytes` it is renamed to FILE.1 (replacing the previous one) and
// a new file is started, so the log never fills the disk.

#include <cstddef>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>

namespace ww {

class LogFile
{
public:
    LogFile() = default;
    LogFile(const LogFile &) = delete;
    LogFile &operator=(const LogFile &) = delete;
    ~LogFile();

    bool open(const std::filesystem::path &path, std::size_t maxBytes = 1u << 20, std::string *error = nullptr);
    bool isOpen() const noexcept { return file_ != nullptr; }
    // One line (no newline needed); "2026-12-16T18:04:05Z " is put in front.
    // Safe to call from more than one thread (the watchdog writes too).
    void write(const std::string &line);
    void close();

    // The timestamp format, exposed for tests.
    static std::string timestamp(std::time_t when);

private:
    void rotate();

    std::mutex mutex_;
    std::FILE *file_ = nullptr;
    std::filesystem::path path_;
    std::size_t maxBytes_ = 0;
    std::size_t size_ = 0;
};

} // namespace ww
