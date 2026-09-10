#pragma once

#include <th/core/result.hpp>

#include <string>

// Bits both FFmpeg translation units need: the error text of a return code and
// the log bridge. Private to the library - no FFmpeg type reaches a header of
// th_video, so nothing that links it needs the FFmpeg headers.

namespace th::video {

[[nodiscard]] std::string errorText(int code);

/// Error carrying what was attempted and what FFmpeg said about it.
[[nodiscard]] Error failed(const std::string& what, int code);

/// Routes the messages FFmpeg writes of its own accord into the log, once per
/// process, so the CLI and the tests keep their output to themselves.
void installLogCallback();

} // namespace th::video
