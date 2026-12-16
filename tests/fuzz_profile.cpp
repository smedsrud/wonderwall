// libFuzzer entry point: profile files are untrusted input.
#include "core/json/json.h"
#include "core/profile/profile.h"
#include "core/settings/settings.h"

#include <cstddef>
#include <cstdint>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const std::string text(reinterpret_cast<const char *>(data), size);
    ww::json::Value value;
    if (ww::json::parse(text, &value)) {
        // Whatever parses must serialize and parse back to the same text.
        const std::string once = ww::json::serialize(value);
        ww::json::Value again;
        if (!ww::json::parse(once, &again) || ww::json::serialize(again) != once)
            __builtin_trap();
    }
    ww::Profile profile;
    if (ww::Profile::fromJson(text, &profile)) {
        ww::Profile again;
        if (!ww::Profile::fromJson(profile.toJson(), &again) || again.toJson() != profile.toJson())
            __builtin_trap();
        (void)profile.layout.cellRects({0, 0, 1920, 1080});
        (void)ww::lintProfile(profile);
    }
    ww::Settings settings;
    if (ww::Settings::fromJson(text, &settings)) {
        ww::Settings again;
        if (!ww::Settings::fromJson(settings.toJson(), &again) || again.toJson() != settings.toJson())
            __builtin_trap();
        ww::resolveApps(&profile, settings);
    }
    return 0;
}
