#include "core/admin/admin_pin.h"

#include "core/applet/applet.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <random>

namespace ww {

namespace {
constexpr const char *kFormat = "wonderwall-pin-1 "; // then the salt, a space and the hash

std::string hashOf(const std::string &salt, const std::string &pin)
{
    std::string hash = sha256Hex(salt + pin);
    for (int i = 0; i < 20000; ++i) // slow on purpose, but not to notice
        hash = sha256Hex(salt + hash);
    return hash;
}

bool hex(const std::string &text, std::size_t size)
{
    return text.size() == size && text.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool readPin(FileSystem &fs, const std::string &path, std::string *salt, std::string *hash, bool *missing)
{
    std::string text, error;
    *missing = false;
    if (!fs.read(path, &text, &error)) {
        *missing = error == "file not found";
        return false;
    }
    const std::string format = kFormat;
    if (text.rfind(format, 0) != 0 || text.size() < format.size() + 32 + 1 + 64)
        return false;
    *salt = text.substr(format.size(), 32);
    *hash = text.substr(format.size() + 33, 64);
    return hex(*salt, 32) && hex(*hash, 64);
}
}

std::string AdminPin::pathFor(const std::string &profilePath)
{
    const std::size_t slash = profilePath.find_last_of("/\\");
    return (slash == std::string::npos ? std::string() : profilePath.substr(0, slash + 1)) + "admin.pin";
}

bool AdminPin::valid(const std::string &pin)
{
    return pin.size() == kDigits && std::all_of(pin.begin(), pin.end(), [](char c) { return c >= '0' && c <= '9'; });
}

AdminPin::State AdminPin::state() const
{
    std::string salt, hash;
    bool missing = false;
    if (readPin(fs_, path_, &salt, &hash, &missing))
        return State::Set;
    return missing ? State::NotChosen : State::Broken;
}

bool AdminPin::choose(const std::string &pin, std::string *error)
{
    if (!valid(pin)) {
        *error = "a PIN is four digits";
        return false;
    }
    std::random_device random;
    std::string salt;
    for (int i = 0; i < 4; ++i) {
        char part[9];
        (void)std::snprintf(part, sizeof part, "%08x", static_cast<unsigned>(random()));
        salt += part;
    }
    return fs_.writeAtomic(path_, kFormat + salt + " " + hashOf(salt, pin) + "\n", error);
}

int AdminPin::wait(Clock::time_point now) const
{
    if (now >= next_)
        return 0;
    return static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(next_ - now).count()) + 1;
}

bool AdminPin::check(const std::string &pin, Clock::time_point now)
{
    if (wait(now) > 0)
        return false;
    std::string salt, hash;
    bool missing = false;
    if (valid(pin) && readPin(fs_, path_, &salt, &hash, &missing) && hashOf(salt, pin) == hash) {
        wrong_ = 0;
        next_ = {};
        return true;
    }
    if (++wrong_ >= kFreeTries)
        next_ = now + std::min(std::chrono::seconds(30) * (1 << std::min(wrong_ - kFreeTries, 4)), std::chrono::seconds(300));
    return false;
}

} // namespace ww
