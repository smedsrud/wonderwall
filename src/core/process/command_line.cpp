#include "core/process/command_line.h"

namespace ww {

namespace {
void appendQuoted(const std::string &arg, std::string *out)
{
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos) {
        *out += arg;
        return;
    }
    out->push_back('"');
    std::size_t backslashes = 0;
    for (const char c : arg) {
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        if (c == '"') {
            // Backslashes before a quote are doubled, plus one for the quote.
            out->append(backslashes * 2 + 1, '\\');
        } else {
            out->append(backslashes, '\\');
        }
        backslashes = 0;
        out->push_back(c);
    }
    // Backslashes before the closing quote are doubled.
    out->append(backslashes * 2, '\\');
    out->push_back('"');
}
}

std::string windowsCommandLine(const std::vector<std::string> &argv)
{
    std::string line;
    for (std::size_t i = 0; i < argv.size(); ++i) {
        if (i > 0)
            line.push_back(' ');
        if (i == 0 && argv[0].find('"') == std::string::npos) {
            // The program name follows simpler rules: quotes only, no escapes.
            if (argv[0].find_first_of(" \t") != std::string::npos || argv[0].empty())
                line += "\"" + argv[0] + "\"";
            else
                line += argv[0];
            continue;
        }
        appendQuoted(argv[i], &line);
    }
    return line;
}

} // namespace ww
