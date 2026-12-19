#pragma once

// Real, atomic file access for ww::FileSystem. POSIX (Linux, macOS) or Win32.
// Paths are UTF-8.

#include "core/storage/profile_store.h"

namespace ww {

class NativeFileSystem final : public FileSystem
{
public:
    bool read(const std::string &path, std::string *content, std::string *error) override;
    bool writeAtomic(const std::string &path, const std::string &content,
                     std::string *error) override;
    bool remove(const std::string &path, std::string *error) override;
    bool list(const std::string &path, std::vector<Entry> *entries, std::string *error) override;
    bool makeFolders(const std::string &path, std::string *error) override;
};

} // namespace ww
