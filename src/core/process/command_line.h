#pragma once

#include <string>
#include <vector>

namespace ww {

// Joins argv into one Windows command line that CommandLineToArgvW and the
// MSVC runtime split back into exactly the same arguments. Pure string logic,
// so it is tested on every platform.
std::string windowsCommandLine(const std::vector<std::string> &argv);

} // namespace ww
