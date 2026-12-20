#include "platform/fs/native_file_system.h"

#include <cstring>
#include <filesystem>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ww {

namespace {
constexpr std::size_t kMaxFileBytes = 32 * 1024 * 1024; // pictures (scramble-vN.png) can be large

bool fail(std::string *error, const std::string &message)
{
    if (error)
        *error = message;
    return false;
}
}

#ifdef _WIN32

namespace {
std::wstring widen(const std::string &utf8)
{
    if (utf8.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                      nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

std::string lastError(const char *what)
{
    return std::string(what) + " failed (error " + std::to_string(GetLastError()) + ")";
}
}

bool NativeFileSystem::read(const std::string &path, std::string *content, std::string *error)
{
    HANDLE file = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return fail(error, GetLastError() == ERROR_FILE_NOT_FOUND ? "file not found"
                                                                  : lastError("open"));
    if (GetFileType(file) != FILE_TYPE_DISK) { // a pipe or a device could block or never end
        CloseHandle(file);
        return fail(error, "not an ordinary file");
    }
    std::string data;
    char buffer[65536];
    DWORD n = 0;
    bool ok = true;
    while (ReadFile(file, buffer, sizeof buffer, &n, nullptr) && n > 0) {
        data.append(buffer, n);
        if (data.size() > kMaxFileBytes) {
            ok = false;
            break;
        }
    }
    CloseHandle(file);
    if (!ok)
        return fail(error, "file is larger than 32 MiB");
    *content = std::move(data);
    return true;
}

bool NativeFileSystem::writeAtomic(const std::string &path, const std::string &content,
                                   std::string *error)
{
    const std::wstring target = widen(path);
    const std::wstring tmp = target + L".tmp" + std::to_wstring(GetCurrentProcessId());
    HANDLE file = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return fail(error, lastError("create temporary file"));
    DWORD written = 0;
    const bool ok = WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written,
                              nullptr) &&
                    written == content.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return fail(error, lastError("write"));
    }
    if (!MoveFileExW(tmp.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const std::string message = lastError("replace");
        DeleteFileW(tmp.c_str());
        return fail(error, message);
    }
    return true;
}

#else // POSIX

bool NativeFileSystem::read(const std::string &path, std::string *content, std::string *error)
{
    // O_NONBLOCK: opening a FIFO must not wait for a writer. Only ordinary
    // files are read: a FIFO or a device could block the wall or never end.
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        return fail(error, errno == ENOENT ? "file not found" : std::strerror(errno));
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        close(fd);
        return fail(error, "not an ordinary file");
    }
    std::string data;
    char buffer[65536];
    ssize_t n;
    while ((n = ::read(fd, buffer, sizeof buffer)) > 0) {
        data.append(buffer, static_cast<std::size_t>(n));
        if (data.size() > kMaxFileBytes) {
            close(fd);
            return fail(error, "file is larger than 32 MiB");
        }
    }
    const int readErrno = errno;
    close(fd);
    if (n < 0)
        return fail(error, std::strerror(readErrno));
    *content = std::move(data);
    return true;
}

bool NativeFileSystem::writeAtomic(const std::string &path, const std::string &content,
                                   std::string *error)
{
    const std::string tmp = path + ".tmp" + std::to_string(getpid());
    // A new file of our own: never through a link someone left at that name.
    unlink(tmp.c_str());
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return fail(error, std::string("create temporary file: ") + std::strerror(errno));
    std::size_t done = 0;
    while (done < content.size()) {
        const ssize_t n = ::write(fd, content.data() + done, content.size() - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            const std::string message = std::string("write: ") + std::strerror(errno);
            close(fd);
            unlink(tmp.c_str());
            return fail(error, message);
        }
        done += static_cast<std::size_t>(n);
    }
    if (fsync(fd) != 0 || close(fd) != 0) {
        const std::string message = std::string("fsync: ") + std::strerror(errno);
        unlink(tmp.c_str());
        return fail(error, message);
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        const std::string message = std::string("rename: ") + std::strerror(errno);
        unlink(tmp.c_str());
        return fail(error, message);
    }
    // Make the rename itself durable.
    const auto slash = path.find_last_of('/');
    const std::string dir = slash == std::string::npos ? "." : (slash == 0 ? "/" : path.substr(0, slash));
    const int dirFd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirFd >= 0) {
        fsync(dirFd);
        close(dirFd);
    }
    return true;
}

FILE *openPrivateFile(const std::string &path, bool append)
{
    int flags = O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC;
    if (append) {
        flags |= O_APPEND;
    } else {
        unlink(path.c_str()); // then a new file, never one someone else left there
        flags |= O_EXCL;
    }
    const int fd = open(path.c_str(), flags, 0600);
    if (fd < 0)
        return nullptr;
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != geteuid()) {
        close(fd);
        errno = EPERM;
        return nullptr;
    }
    FILE *file = fdopen(fd, append ? "a" : "w");
    if (!file)
        close(fd);
    return file;
}

bool readOwnFile(const std::string &path, std::string *content, std::string *error)
{
    struct stat info{};
    if (lstat(path.c_str(), &info) != 0)
        return fail(error, std::strerror(errno));
    if (!S_ISREG(info.st_mode))
        return fail(error, "not an ordinary file (a link is not followed)");
    if (info.st_uid != geteuid())
        return fail(error, "not owned by the user WonderWall runs as");
    if (info.st_mode & S_IWOTH)
        return fail(error, "writable by every user");
    NativeFileSystem fs;
    return fs.read(path, content, error);
}

int openLockFile(const std::string &path)
{
    const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != geteuid()) {
        close(fd); // someone else's file at our name: not ours to lock
        errno = EPERM;
        return -1;
    }
    return fd;
}

#endif

} // namespace ww

namespace ww {

bool NativeFileSystem::remove(const std::string &path, std::string *error)
{
    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(std::u8string(path.begin(), path.end())), ec); // UTF-8; missing is fine
    if (ec) {
        if (error)
            *error = path + ": " + ec.message();
        return false;
    }
    return true;
}

bool NativeFileSystem::makeFolders(const std::string &path, std::string *error)
{
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(std::u8string(path.begin(), path.end())), ec);
    return ec ? fail(error, path + ": " + ec.message()) : true;
}

bool NativeFileSystem::list(const std::string &path, std::vector<Entry> *entries, std::string *error)
{
    entries->clear();
    std::error_code ec;
    std::filesystem::directory_iterator it(std::filesystem::path(std::u8string(path.begin(), path.end())), ec);
    if (ec)
        return fail(error, path + ": " + ec.message());
    for (; it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (ec)
            return fail(error, path + ": " + ec.message());
        const auto status = it->symlink_status(ec); // a link is not followed
        if (ec)
            continue;
        const bool folder = std::filesystem::is_directory(status);
        if (!folder && !std::filesystem::is_regular_file(status))
            continue;
        const std::u8string name = it->path().filename().u8string();
        entries->push_back({std::string(name.begin(), name.end()), folder});
    }
    return true;
}

} // namespace ww
