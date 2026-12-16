// Tests the real atomic file access on the current OS (POSIX or Win32).
#include "platform/fs/native_file_system.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {
namespace fs = std::filesystem;

std::string utf8(const fs::path &p)
{
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

fs::path fromUtf8(const std::string &s)
{
    return fs::path(std::u8string(s.begin(), s.end()));
}

int checks = 0;
void require(bool condition, const char *message)
{
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}
}

int main()
{
    const fs::path dir = fs::temp_directory_path() / ("ww-fs-test-" + std::to_string(std::rand()));
    fs::create_directories(dir);
    // A non-ASCII directory name: profile paths are UTF-8 on every platform.
    const fs::path sub = dir / fromUtf8("profiler \xC3\xA6\xC3\xB8\xC3\xA5");
    fs::create_directories(sub);
    const std::string path = utf8(sub / "profile.json");

    ww::NativeFileSystem nfs;
    std::string content, error;
    require(!nfs.read(path, &content, &error) && error == "file not found", "missing file is reported");
    require(nfs.writeAtomic(path, "first", &error), "atomic write creates the file");
    require(nfs.read(path, &content, &error) && content == "first", "content reads back");
    require(nfs.writeAtomic(path, std::string(100000, 'x'), &error), "atomic write replaces the file");
    require(nfs.read(path, &content, &error) && content.size() == 100000, "replaced content reads back");
    std::size_t files = 0;
    for (const auto &entry : fs::directory_iterator(sub)) {
        (void)entry;
        ++files;
    }
    require(files == 1, "no temporary files are left behind");
    require(!nfs.writeAtomic(utf8(sub / "missing-dir" / "p.json"), "x", &error) && !error.empty(),
            "write into a missing directory fails with a reason");
    require(nfs.writeAtomic(path, std::string(3 * 1024 * 1024, 'p'), &error) && nfs.read(path, &content, &error) && content.size() == 3 * 1024 * 1024,
            "a 3 MiB picture can be read");
    require(nfs.writeAtomic(path, std::string(33 * 1024 * 1024, 'y'), &error), "large write");
    require(!nfs.read(path, &content, &error), "files over 32 MiB are refused when reading");

    fs::remove_all(dir);
    std::printf("All %d file system checks passed.\n", checks);
    return EXIT_SUCCESS;
}
