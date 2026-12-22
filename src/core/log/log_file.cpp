#include "core/log/log_file.h"

#include <ctime>
#ifdef _WIN32
#include <share.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <system_error>

namespace ww {

namespace {
// The log names programs and addresses: only for the user WonderWall runs as
// (Windows: the folder's permissions decide), and never through a link, which
// could make WonderWall write in another file.
std::FILE *openAppend(const std::filesystem::path &path, [[maybe_unused]] bool empty = false)
{
#ifdef _WIN32
    return _wfsopen(path.c_str(), L"ab", _SH_DENYNO); // others may read it while we write
#else
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0)
        return nullptr;
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
        fchmod(fd, 0600) != 0 || // one from an earlier version could be read by everyone
        (empty && ftruncate(fd, 0) != 0)) {
        ::close(fd);
        return nullptr;
    }
    std::FILE *file = fdopen(fd, "ab");
    if (!file)
        ::close(fd);
    return file;
#endif
}
}

LogFile::~LogFile()
{
    close();
}

bool LogFile::open(const std::filesystem::path &path, std::size_t maxBytes, std::string *error)
{
    close();
    path_ = path;
    maxBytes_ = maxBytes;
    file_ = openAppend(path);
    if (!file_) {
        if (error)
            *error = "cannot open log file " + path.string() + " (it must be an ordinary file of this user, not a link)";
        return false;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    size_ = ec ? 0 : static_cast<std::size_t>(size);
    return true;
}

std::string LogFile::timestamp(std::time_t when)
{
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &when);
#else
    gmtime_r(&when, &utc);
#endif
    char text[32];
    if (std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%SZ", &utc) == 0)
        return "0000-00-00T00:00:00Z"; // the buffer is undefined then
    return text;
}

void LogFile::write(const std::string &line)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!file_)
        return;
    if (maxBytes_ > 0 && size_ >= maxBytes_)
        rotate();
    if (!file_)
        return;
    const std::string text = timestamp(std::time(nullptr)) + " " + line + "\n";
    // A log that cannot be written cannot report it either: nothing to do.
    (void)std::fwrite(text.data(), 1, text.size(), file_);
    (void)std::fflush(file_); // a crash or power cut keeps everything up to here
    size_ += text.size();
}

void LogFile::rotate()
{
    (void)std::fclose(file_);
    file_ = nullptr;
    std::error_code ec;
    std::filesystem::path old = path_;
    old += ".1";
    std::filesystem::remove(old, ec); // rename does not replace on Windows
    std::filesystem::rename(path_, old, ec);
    if (ec) {
        // Windows: someone has the log open (a viewer, tail). Keep a copy, then
        // start the file again, so it never grows without limit.
        std::error_code copyError;
        std::filesystem::copy_file(path_, old, std::filesystem::copy_options::overwrite_existing, copyError);
#ifdef _WIN32
        file_ = _wfsopen(path_.c_str(), L"wb", _SH_DENYNO);
#else
        file_ = openAppend(path_, true);
#endif
        if (file_) {
            (void)std::fclose(file_);
            file_ = nullptr;
        }
    }
    file_ = openAppend(path_);
    size_ = 0;
}

void LogFile::close()
{
    if (file_)
        (void)std::fclose(file_);
    file_ = nullptr;
}

} // namespace ww
