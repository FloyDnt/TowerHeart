#include "sound_output.hpp"

namespace th::app {

// Built instead of sound_output.cpp when the multimedia module is not part of
// the Qt installation: the document still shows the clip and its waveform, and
// asking it to play says why nothing is heard.
struct SoundOutput::Impl
{
};

SoundOutput::SoundOutput() = default;
SoundOutput::~SoundOutput() = default;

bool SoundOutput::available()
{
    return false;
}

Status SoundOutput::start(u32, u16, Pull)
{
    return Error("playback is not in this build (Qt Multimedia was missing when it was made)");
}

void SoundOutput::stop() {}
void SoundOutput::suspend() {}
void SoundOutput::resume() {}
void SoundOutput::setVolume(float) {}

u64 SoundOutput::pendingFrames() const
{
    return 0;
}

u64 SoundOutput::heldFrames() const
{
    return 0;
}

bool SoundOutput::stopped() const
{
    return true;
}

} // namespace th::app
