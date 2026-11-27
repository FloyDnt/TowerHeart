#pragma once

#include "cli_common.hpp"
#include "description.hpp"

namespace th::cli {

// the subcommands of `thcli lab` that write a copy of a file (lab_edit.cpp)
int labRewrite(const Args& args);
int labSet(const Args& args);
int labGet(const Args& args);
int labCopy(const Args& args);
int labAdd(const Args& args);
int labRemove(const Args& args);

extern const Description kLabRewriteDescription;
extern const Description kLabSetDescription;
extern const Description kLabGetDescription;
extern const Description kLabCopyDescription;
extern const Description kLabRemoveDescription;
extern const Description kLabAddDescription;

/// The game root a record of lab is found under.
inline constexpr Argument kLabRoot{.name = "root", .kind = Kind::GameRoot, .meaning = "the folder of the installation"};
/// A record of lab: a file and a chunk of it.
inline constexpr Argument kLabRecord{
    .name = "record",
    .kind = Kind::FileChunk,
    .spelling = "<file>|<chunk>",
    .meaning = "a record: a file below the root, or a copy given by its full path, and the chunk of a record in it"};

} // namespace th::cli
