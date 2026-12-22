// Sound waveform PROM (82S130, board position J3, Atari 020967) for the synthesizer.
#pragma once
#include <stdint.h>
#include "platform.h"

namespace sm {
extern const uint8_t kProm82s130[512] ROM_DATA;
}  // namespace sm
