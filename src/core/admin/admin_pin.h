#pragma once

// The four digits that open Admin View (F10). They are kept, hashed with a
// salt, in admin.pin next to the profile: the wall's user can write there on
// every platform, also where the catalog belongs to root. Without the file no
// PIN has been chosen, and Admin View asks for one the first time; a file
// that cannot be read keeps Admin View closed.
//
// What it protects against is somebody at the keyboard: after a few wrong
// PINs there is a wait. Four digits do not protect the file itself from
// somebody who can read it, and whoever can write it can replace it (which is
// also how a forgotten PIN is reset: `wonderwall config pin reset`).

#include "core/storage/profile_store.h"

#include <chrono>
#include <string>

namespace ww {

class AdminPin
{
public:
    using Clock = std::chrono::steady_clock;
    enum class State { NotChosen, Set, Broken };

    static constexpr std::size_t kDigits = 4;
    static constexpr int kFreeTries = 5; // then a wait, longer for every wrong one: 30 s, 60 s ... 5 min

    explicit AdminPin(FileSystem &fs) : fs_(fs) {}
    // admin.pin in the folder of `profilePath`.
    void useProfile(const std::string &profilePath) { path_ = pathFor(profilePath); }
    static std::string pathFor(const std::string &profilePath);
    static bool valid(const std::string &pin); // four digits

    State state() const; // reads the file, so a PIN set from a terminal counts at once
    bool choose(const std::string &pin, std::string *error);
    // Seconds until the next try is taken; 0: now.
    int wait(Clock::time_point now) const;
    // False for a wrong PIN, and while there is a wait (which is not a try).
    bool check(const std::string &pin, Clock::time_point now);

private:
    FileSystem &fs_;
    std::string path_ = "admin.pin";
    int wrong_ = 0;
    Clock::time_point next_{};
};

} // namespace ww
