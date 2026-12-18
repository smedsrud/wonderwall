#pragma once

#include <string>

namespace ww {

// "0.1.0 (build 123, development, abc1234)" for a CI build; "0.1.0 (local build)"
// otherwise. Shown in Admin View and the log so it is clear which build runs.
const std::string &version();

} // namespace ww
