#include "ffmpeg.hpp"

#include <th/core/log.hpp>

#include <cstdarg>
#include <cstdio>
#include <mutex>

extern "C" {
#include <libavutil/error.h>
#include <libavutil/log.h>
}

namespace th::video {

namespace {

void logCallback(void* context, int level, const char* format, va_list args)
{
    if (level > av_log_get_level()) {
        return;
    }
    char text[1024] = {};
    int prefix = 1;
    if (av_log_format_line2(context, level, format, args, text, static_cast<int>(sizeof(text)), &prefix) < 0) {
        return;
    }
    std::string message(text);
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
        message.pop_back();
    }
    if (message.empty()) {
        return;
    }
    log::write(level <= AV_LOG_ERROR ? log::Level::Warning : log::Level::Debug, "video", std::move(message));
}

} // namespace

std::string errorText(int code)
{
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    if (av_strerror(code, text, sizeof(text)) < 0) {
        std::snprintf(text, sizeof(text), "FFmpeg error %d", code);
    }
    return text;
}

Error failed(const std::string& what, int code)
{
    return Error(what + ": " + errorText(code));
}

void installLogCallback()
{
    static std::once_flag once;
    std::call_once(once, [] {
        av_log_set_level(AV_LOG_WARNING);
        av_log_set_callback(logCallback);
    });
}

} // namespace th::video
