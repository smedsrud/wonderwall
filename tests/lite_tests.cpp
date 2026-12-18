// The lite build (WONDERWALL_LITE): TV static is the only scramble look, in
// every way of choosing one. core_tests covers the full build.
#include "core/admin/admin_view.h"
#include "core/cli/config_cli.h"
#include "core/image/image.h"
#include "core/layout/layout_model.h"
#include "core/supervisor/supervisor.h"
#include "core/version.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace ww;

namespace {
int checks = 0;

void require(bool condition, const char *message)
{
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

AdminView::Action pressScramble(AdminView &view)
{
    for (const auto &b : view.buttons())
        if (b.id == "scramble") {
            const int x = b.rect.x + 4, y = b.rect.y + 4;
            auto action = view.handle({ui::InputEvent::Kind::MouseDown, x, y});
            view.handle({ui::InputEvent::Kind::MouseUp, x, y});
            return action;
        }
    require(false, "Admin View has the scramble button");
    return {};
}
}

int main()
{
    static_assert(image::kMaxStoyLook == 0, "lite_tests is for the lite build");
    image::StoyStyle style{};
    require(image::parseStoyStyle("static", &style) && style == image::StoyStyle::Static, "static is a look");
    for (const char *look : {"v1", "v2", "v3", "v4"})
        require(!image::parseStoyStyle(look, &style), "the pictures and the crawl are not");
    require(image::stoyLookList() == "static", "messages and help name only static");
    require(version().find("lite") != std::string::npos, "the version says it is the lite build");

    LayoutModel layout = LayoutModel::standardThreeCell();
    std::string error;
    require(layout.setScramble(1, "static", &error), "a cell can be scrambled with static");
    require(!layout.setScramble(1, "v2", &error) && error.find("static") != std::string::npos, "not with a picture");

    require(parseCommand("scramble on static").kind == Command::Kind::Stoy, "scramble on static");
    require(parseCommand("scramble on v1").kind == Command::Kind::Invalid, "scramble on v1 is refused");

    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    AdminView view(profile, Settings(), {0, 0, 1280, 800});
    pressScramble(view);
    require(view.profile().layout.findCell(view.selectedCell())->scramble == "static", "Admin View: off -> static");
    pressScramble(view);
    require(view.profile().layout.findCell(view.selectedCell())->scramble.empty(), "then straight back to off");

    require(cli::programHelp("", "").find("scramble-v1.png") == std::string::npos, "--help names no picture files");
    std::printf("All %d WonderWall lite checks passed.\n", checks);
    return 0;
}
