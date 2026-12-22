#pragma once

// `wonderwall config ...`: everything Admin View can change, as terminal
// commands, so a wall can be configured over SSH. Each change is checked
// exactly like Admin View's Save (shared ww::edit functions) and written
// atomically; a running WonderWall sees the new profile file and applies it.
//
//   wonderwall --profile P config show
//   wonderwall --profile P config split 2 side-by-side
//
// Pure logic over the FileSystem interface, so it is unit tested; the
// platforms only print the result.

#include "core/storage/profile_store.h"

#include <iosfwd>
#include <string>
#include <vector>

namespace ww::cli {

struct Result
{
    int exitCode = 0;  // 0 ok, 1 refused or failed, 2 usage error
    std::string out;   // for stdout
    std::string err;   // for stderr
    bool saved = false; // the profile file was rewritten
};

// `args` are the words after "config".
Result config(const std::vector<std::string> &args, FileSystem &fs, const std::string &profilePath,
              const std::string &settingsPath, std::istream *in = nullptr); // in: the new PIN is read here (null: stdin)

std::string usage();

// `wonderwall --help`: everything a user can do from a terminal, the keys and
// the files. `platformOptions` lists the start options of this platform
// (lines of "  --option   what it does").
std::string programHelp(const std::string &platformOptions, const std::string &environment = {});

} // namespace ww::cli
