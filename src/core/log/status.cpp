#include "core/log/status.h"

namespace ww {

std::string quoteFree(std::string text)
{
    for (char &c : text) {
        if (c == '"' || c == '\n' || c == '\r')
            c = ' ';
    }
    return text;
}

std::string statusHead(ProfileSource source, const std::string &problem, const std::string &settingsLine,
                       bool scrambled, image::StoyStyle look, const LayoutModel &layout)
{
    std::string text = std::string("profile ") + sourceName(source);
    if (!problem.empty())
        text += " error=\"" + quoteFree(problem) + "\"";
    text += "\n" + settingsLine + "\n";
    text += std::string("scramble ") + (scrambled ? std::string("on ") + image::stoyStyleName(look) : "off") + "\n";
    std::string cells;
    for (const auto &cell : layout.cells())
        if (!cell.scramble.empty())
            cells += " " + std::to_string(cell.id) + ":" + cell.scramble;
    return text + "scrambled cells" + (cells.empty() ? std::string(" none") : cells) + "\n";
}

std::string statusTicker(int cellId, const ui::TickerSource &ticker)
{
    return "ticker " + std::to_string(cellId) + " items=" + std::to_string(ticker.items().size()) + " status=\"" +
           quoteFree(ticker.status()) + "\"\n";
}

} // namespace ww
