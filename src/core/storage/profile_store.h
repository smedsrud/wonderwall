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

} // namespace ww
