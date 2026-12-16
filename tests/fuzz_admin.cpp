// libFuzzer: random clicks, drags and keys must never break Admin View or
// produce an invalid profile.
#include "core/admin/admin_view.h"

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    ww::Settings settings;
    settings.apps = {{"a", "A", {"a"}}, {"b", "B", {"b"}}};
    ww::Profile profile;
    profile.layout = ww::LayoutModel::standardThreeCell();
    const int width = 640 + (size > 0 ? data[0] * 8 : 0);
    const int height = 480 + (size > 1 ? data[1] * 4 : 0);
    ww::AdminView view(profile, settings, {0, 0, width, height});
    for (std::size_t i = 2; i + 4 < size; i += 5) {
        ww::ui::InputEvent event;
        event.kind = static_cast<ww::ui::InputEvent::Kind>(data[i] % 4);
        event.x = (data[i + 1] << 8 | data[i + 2]) % (width + 40) - 20;
        event.y = (data[i + 3] << 8 | data[i + 4]) % (height + 40) - 20;
        event.key = static_cast<ww::ui::Key>(data[i] % 9);
        const auto action = view.handle(event);
        if (!view.profile().layout.validate())
            __builtin_trap();
        if (action.kind == ww::AdminView::Action::Kind::Save && !action.profile.validate())
            __builtin_trap();
    }
    ww::ui::DisplayList list;
    view.render(&list);
    return 0;
}
