#include "synth.h"

#include "platform.h"
#include "rom_data.h"

namespace sm {

namespace {
// Node voltages in mV for a 3.5 V TTL high, from the resistor values on the
// audio sheet (see synth.h).  PROM nibble bit i = output O(i+1).
const int16_t kWaveMv[16] ROM_DATA = {0,    149,  308,  457,  564,  714,  872,  1022,
                                      1239, 1389, 1547, 1696, 1804, 1953, 2111, 2261};
// UN4 QA (bit 0, 100K), QB (bit 1, 47K), QC (bit 2, 100K) into 47K||47K.
const int16_t kNoiseMv[8] ROM_DATA = {0, 418, 888, 1306, 418, 835, 1306, 1723};
const int16_t kNoiseMean = 862;  // average of the table: the shift register bits are ~50 % ones
// Volume gain, Q16: sum of the selected ladder conductances against 18K.
// Index = volume nibble (D0 = 68K ... D3 = 8.2K).
const uint16_t kVolQ16[16] ROM_DATA = {0,     13717, 23130, 29331, 32768, 36597, 39789, 42214,
                                       45024, 46593, 48015, 49173, 49913, 50840, 51711, 52442};

inline int16_t romI16(const int16_t* p) { return *p; }
inline uint16_t romU16(const uint16_t* p) { return *p; }
inline int16_t clamp(int32_t v, int16_t lim) { return (int16_t)(v > lim ? lim : v < -lim ? -lim : v); }
}  // namespace

Synth::Synth() : a0_(0), a1_(0), level_(100) {
  act_ = 0;
  reset();
}

void Synth::reset() {
  a0_ = a1_ = 0;
  frac_ = cnt_ = n_ = p_ = 0;
  mute_ = false;
  recalc();
}

void Synth::setAudio0(uint8_t v) {
  a0_ = v;
  recalc();
}

void Synth::setAudio1(uint8_t v) {
  a1_ = v;
  recalc();
}

void Synth::setLevel(uint16_t percent) {
  level_ = percent > 400 ? 400 : percent;
  recalc();
}

void Synth::setMute(bool mute) {
  if (mute == mute_) return;
  mute_ = mute;
  recalc();
}

// Everything that depends only on the latches is folded into a parameter set
// here (main context), so the sample ISR is lookups and adds.  The set is
// double buffered and switched with one byte store.
void Synth::recalc() {
  Params& p = prm_[act_ ^ 1];
  uint8_t idx = (a0_ >> 4) & 3;  // 62.5 kHz << idx
  uint8_t preset = a1_ >> 4;
  // CKA per sample = (62500 << idx) / (16 - preset) / 31250, in 8.8
  p.inc = (uint16_t)((512u << idx) / (uint16_t)(16 - preset));
  p.wfBase = (uint8_t)((a0_ & 0x0F) << 5);
  p.en = mute_ ? 0 : (uint8_t)(((a0_ >> 6) & 1) | ((a0_ >> 6) & 2));
  // Scale: mV -> 9-bit PWM counts (512 per 5 V), times volume and level, Q16.
  uint32_t k = (uint32_t)romU16(&kVolQ16[a1_ & 0x0F]) * level_ / 100u;  // <= 209768
  k = k * 1024u / 10000u;                                                 // x 512 / 5000 mV
  // AC coupling (0.1 uF into 23.5K, ahead of the 4066 switches): each
  // capacitor stays charged to its running signal's mean, so the source is
  // centred on the waveform's average.
  int32_t sum = 0;
  for (uint8_t i = 0; i < 32; ++i) sum += romI16(&kWaveMv[ROM_BYTE(&kProm82s130[p.wfBase | i]) & 0x0F]);
  int16_t mean = (int16_t)(sum / 32);
  // The two sources meet at the Q5 base through 8.2K each: with both switches
  // closed each contributes half.
  uint8_t half = p.en == 3 ? 1 : 0;
  int16_t lim = half ? 127 : 255;
  for (uint8_t v = 0; v < 16; ++v) {
    int32_t mv = (int32_t)(romI16(&kWaveMv[v]) - mean) >> half;
    p.wave[v] = clamp((mv * (int32_t)k) >> 16, lim);
  }
  for (uint8_t v = 0; v < 8; ++v) {
    int32_t mv = (int32_t)(romI16(&kNoiseMv[v]) - kNoiseMean) >> half;
    p.noise[v] = clamp((mv * (int32_t)k) >> 16, lim);
  }
  act_ ^= 1;
  {
    CritSection cs;  // 16-bit pointer store
    cur_ = &prm_[act_];
  }
}

}  // namespace sm
