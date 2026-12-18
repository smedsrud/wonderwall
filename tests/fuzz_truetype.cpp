// libFuzzer: any bytes as a font file must never crash the TrueType reader.
#include "core/ui/truetype.h"

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    ww::ui::TrueTypeFont font;
    if (font.load(std::vector<std::uint8_t>(data, data + size))) {
        for (char32_t cp : {U'A', U'g', U'\u00e5', U'\u20ac', U'\U0001F600'})
            (void)font.render(cp, 1 + static_cast<int>(size % 97));
        (void)font.advance(U'0', 40);
    }
    return 0;
}
