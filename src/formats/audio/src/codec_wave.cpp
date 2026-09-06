// The one implementation of the wave reader (PCM and IMA ADPCM). Compiled
// with warnings off: upstream code is kept exactly as released.

#include "codecs.hpp"

#define DR_WAV_IMPLEMENTATION
#include <dr_wav.h>
