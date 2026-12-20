// libFuzzer entry point: pictures (logo, scramble looks) are files someone
// else may have put next to the profile, and are untrusted.
#include "core/image/image.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const std::string_view png(reinterpret_cast<const char *>(data), size);
    ww::image::Rgba image;
    std::string error;
    if (ww::image::decodePng(png, &image, &error, 1024)) {
        const ww::image::Rgba small = ww::image::scaleToFit(image, 64, 48);
        (void)ww::image::toBgra(small, ww::ui::Color{});
    }
    return 0;
}
