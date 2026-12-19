#pragma once

// Loading and saving profiles so that a kiosk never ends up with a black
// screen: a broken profile falls back to the last profile that worked, and
// if that is missing too, to a safe default (one empty cell) that opens
// Admin View. Saving is validated and atomic.
//
// File access goes through a tiny interface so the logic is unit tested;
// the platforms supply real, atomic implementations (src/platform/fs).

#include "core/profile/profile.h"

#include <string>
#include <vector>

namespace ww {

class FileSystem
{
public:
    virtual ~FileSystem() = default;
    virtual bool read(const std::string &path, std::string *content, std::string *error) = 0;
    // Replace `path` with `content` so that a crash or power loss leaves
    // either the old or the new file, never a partial one.
    virtual bool writeAtomic(const std::string &path, const std::string &content,
                             std::string *error) = 0;
    // Delete `path`; a file that is not there counts as deleted.
    virtual bool remove(const std::string &path, std::string *error) = 0;
    // The files and folders in `path` (not "." or ".."), names only; links
    // and anything else that is not a plain file or folder are left out.
    struct Entry
    {
        std::string name;
        bool folder = false;
    };
    virtual bool list(const std::string &path, std::vector<Entry> *entries, std::string *error)
    {
        (void)path;
        entries->clear();
        if (error)
            *error = "listing folders is not supported here";
        return false;
    }
    // Make folder `path` and any missing folders above it.
    virtual bool makeFolders(const std::string &path, std::string *error)
    {
        (void)path;
        if (error)
            *error = "making folders is not supported here";
        return false;
    }
};

enum class ProfileSource { Profile, LastGood, Default };
const char *sourceName(ProfileSource source) noexcept;

struct LoadedProfile
{
    Profile profile;
    ProfileSource source = ProfileSource::Default;
    std::vector<std::string> problems; // why the preferred file was not used

    bool needsAdmin() const noexcept { return source != ProfileSource::Profile; }
};

std::string lastGoodPath(const std::string &profilePath);
Profile defaultProfile();

LoadedProfile loadProfile(FileSystem &fs, const std::string &path);

// Validates, then writes `path` and the last-good copy atomically.
bool saveProfile(FileSystem &fs, const std::string &path, const Profile &profile,
                 std::string *error = nullptr);

// Notices when files are changed on disk, e.g. by `wonderwall config` over
// SSH or by an editor, so a running WonderWall can apply them.
class ChangeWatch
{
public:
    explicit ChangeWatch(std::vector<std::string> paths = {}) : paths_(std::move(paths)) {}
    void setPaths(std::vector<std::string> paths) { paths_ = std::move(paths); contents_.clear(); }
    // Remember what the files contain now (after loading or saving them).
    void reset(FileSystem &fs);
    // True once per change since the last reset(); then remembers it.
    bool changed(FileSystem &fs);

private:
    std::vector<std::string> read(FileSystem &fs) const;
    std::vector<std::string> paths_;
    std::vector<std::string> contents_;
};

} // namespace ww
