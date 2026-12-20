#pragma once

// Real, atomic file access for ww::FileSystem. POSIX (Linux, macOS) or Win32.
// Paths are UTF-8.

#include "core/storage/profile_store.h"

#include <cstdio>
#include <string>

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

#ifndef _WIN32
// For files in folders others may share (/tmp, a common profile folder).
// Each refuses links and files owned by another user.

// A file for writing, readable only by this user: `append` adds to it,
// otherwise a new file replaces whatever was at that name. nullptr on failure.
FILE *openPrivateFile(const std::string &path, bool append);

// Reads `path` only if it is an ordinary file (not a link), owned by this
// user and not writable by every user.
bool readOwnFile(const std::string &path, std::string *content, std::string *error);

// A lock file of this user's own, opened for flock(); -1 on failure.
int openLockFile(const std::string &path);
#endif

} // namespace ww
