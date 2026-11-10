#pragma once

#include "cli_common.hpp"

namespace th::cli {

// the subcommands of `thcli lab` that write a copy of a file (lab_edit.cpp)
int labRewrite(const Args& args);
int labSet(const Args& args);
int labGet(const Args& args);
int labCopy(const Args& args);
int labAdd(const Args& args);
int labRemove(const Args& args);
/// The lines of `thcli help` about these subcommands.
void helpLabEdit();

} // namespace th::cli
