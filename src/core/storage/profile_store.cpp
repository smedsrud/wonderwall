#include "core/storage/profile_store.h"

namespace ww {

const char *sourceName(ProfileSource source) noexcept
{
    switch (source) {
    case ProfileSource::Profile: return "profile";
    case ProfileSource::LastGood: return "last-good";
    case ProfileSource::Default: return "default";
    }
    return "unknown";
}

std::string lastGoodPath(const std::string &profilePath)
{
    return profilePath + ".last-good";
}

Profile defaultProfile()
{
    Profile profile; // one empty cell, nothing started
    profile.restart = true;
    return profile;
}

namespace {
bool tryLoad(FileSystem &fs, const std::string &path, Profile *out, std::string *text,
             std::string *problem)
{
    std::string error;
    if (!fs.read(path, text, &error)) {
        *problem = path + ": " + error;
        return false;
    }
    if (!Profile::fromJson(*text, out, &error)) {
        *problem = path + ": " + error;
        return false;
    }
    return true;
}
}

LoadedProfile loadProfile(FileSystem &fs, const std::string &path)
{
    LoadedProfile result;
    std::string text, problem;
    if (tryLoad(fs, path, &result.profile, &text, &problem)) {
        result.source = ProfileSource::Profile;
        // Remember this profile as the one that works, unless it already is.
        std::string previous, ignored;
        if (!fs.read(lastGoodPath(path), &previous, &ignored) || previous != text) {
            std::string error;
            if (!fs.writeAtomic(lastGoodPath(path), text, &error))
                result.problems.push_back("could not update last-good copy: " + error);
        }
        return result;
    }
    result.problems.push_back(problem);

    std::string lastGoodText;
    if (tryLoad(fs, lastGoodPath(path), &result.profile, &lastGoodText, &problem)) {
        result.source = ProfileSource::LastGood;
        return result;
    }
    result.problems.push_back(problem);
    result.profile = defaultProfile();
    result.source = ProfileSource::Default;
    return result;
}

bool saveProfile(FileSystem &fs, const std::string &path, const Profile &profile,
                 std::string *error)
{
    if (!profile.validate(error))
        return false;
    const std::string text = profile.toJson();
    // The saved file must load back to exactly the same profile.
    Profile check;
    if (!Profile::fromJson(text, &check, error) || check.toJson() != text) {
        if (error && error->empty())
            *error = "profile does not round-trip";
        return false;
    }
    if (!fs.writeAtomic(path, text, error))
        return false;
    return fs.writeAtomic(lastGoodPath(path), text, error);
}

std::vector<std::string> ChangeWatch::read(FileSystem &fs) const
{
    std::vector<std::string> out;
    for (const auto &path : paths_) {
        std::string content, error;
        out.push_back(fs.read(path, &content, &error) ? "=" + content : std::string("missing"));
    }
    return out;
}

void ChangeWatch::reset(FileSystem &fs)
{
    contents_ = read(fs);
}

bool ChangeWatch::changed(FileSystem &fs)
{
    std::vector<std::string> now = read(fs);
    if (now == contents_)
        return false;
    contents_ = std::move(now);
    return true;
}

} // namespace ww
