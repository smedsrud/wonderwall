// libFuzzer entry point: news feeds come from the network and are untrusted.
#include "core/feed/rss.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const std::string_view xml(reinterpret_cast<const char *>(data), size);
    ww::feed::Feed feed;
    std::string error;
    (void)ww::feed::parse(xml, &feed, &error);
    return 0;
}
