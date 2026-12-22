// Sound generator: a sample-level model of the original audio circuit
// (processor board schematic, audio sheet), driven by the AUDIO0/AUDIO1 latch
// values the engine writes.  Portable integer code: the audio task calls
// nextSample(); the host build renders it to a WAV file.
//
//   AUDIO0 ($1800, UJ4 74LS273):  D3-D0 WF1-WF4 waveform bank (PROM A5-A8)
//                                 D5-D4 SEL-B/SEL-A clock: 62.5/125/250/500 kHz
//                                       (UL2 74LS393 from the 2 MHz QA, UK2 74LS253)
//                                 D6 WAVEFORM enable, D7 NOISE enable (UM3 4066)
//   AUDIO1 ($1820, UK4 74LS273):  D7-D4 DA3-DA0 preset of the UK3 74LS161 divider
//                                 D3-D0 DA7-DA4 volume (UL4 4066 into 8.2K/18K/33K/68K)
//
//   CKA     = f_clock / (16 - preset)        (161 reload at terminal count)
//   wave    = PROM[WF<<5 | UJ2 count], UJ2 = 5-bit counter on CKA
//             -> O1-O4 ladder 68K/33K/18K/8.2K (+8.2K bias)
//   noise   = UN4/UP4 74LS164 pair clocked by CKA, UR4 XOR feedback, cleared
//             while NOISE = 0; QA/QB/QC mixed through 100K/47K/100K
//   both sources AC coupled (0.1 uF into 23.5K), joined at the Q5 base through
//   8.2K each, then the volume ladder against 18K to the supply.
//
// Simplifications, to keep each sample to lookups and adds:
//   * the AC coupling is modelled as subtracting the waveform's mean (the
//     capacitors sit ahead of the switches and stay charged while the wave runs);
//   * the 0.01 uF on the PROM ladder (one pole at 5.5 kHz) is left to the new
//     board's 2-pole 7 kHz RC filter on D11.
#pragma once
#include <stdint.h>

#include "platform.h"
#include "rom_data.h"

namespace sm {

class Synth {
 public:
  // 31.25 kHz = exactly 64 samples per 2.048 ms engine tick.
  static const uint16_t kRate = 31250;
  static const uint16_t kSamplesPerTick = 64;
  static const uint16_t kMid = 256;  // nextSample() range 1..511, 256 = silence

  Synth();
  void reset();
  void setAudio0(uint8_t v);
  void setAudio1(uint8_t v);
  // Output level in percent of the original line level (default 100, max 400).
  void setLevel(uint16_t percent);
  void setMute(bool mute);  // silence it while a song replaces the game sounds
  uint8_t audio0() const { return a0_; }
  uint8_t audio1() const { return a1_; }

  // One output sample, 1..511 (9-bit value).  Call at kRate.  Inline, as it
  // runs once per sample.
  inline uint16_t nextSample() {
    const Params& p = *cur_;
    uint16_t s = (uint16_t)(frac_ + p.inc);
    uint8_t ticks = (uint8_t)(s >> 8);
    frac_ = (uint8_t)s;
    cnt_ = (uint8_t)((cnt_ + ticks) & 31);
    int16_t o = kMid;
    if (p.en & 2) {
      uint8_t n = n_, q = p_;
      while (ticks--) {  // 164 pair, XOR feedback (UR4); 8-bit ops only
        uint8_t nin = (q & 2) ? 0 : 1;                        // UN4 in = !UP4.Q1
        uint8_t pin = (uint8_t)((q & 1) ^ ((n & 0x40) ? 1 : 0));  // UP4 in = UP4.Q0 ^ UN4.Q6
        n = (uint8_t)((uint8_t)(n << 1) | nin);
        q = (uint8_t)((uint8_t)(q << 1) | pin);
      }
      n_ = n;
      p_ = q;
      o = (int16_t)(o + p.noise[n & 7]);
    } else {
      n_ = p_ = 0;  // NOISE low holds both registers in clear
    }
    if (p.en & 1) o = (int16_t)(o + p.wave[ROM_BYTE(&kProm82s130[p.wfBase | cnt_]) & 0x0F]);
    return (uint16_t)o;  // 1..511 by construction of the tables
  }

 private:
  struct Params {
    uint16_t inc;      // CKA ticks per sample, 8.8 fixed point
    uint8_t wfBase;    // WF << 5
    uint8_t en;        // bit 0 wave, bit 1 noise (0 when muted)
    int16_t wave[16];  // PROM nibble -> PWM offset (centred, volume and level applied)
    int16_t noise[8];  // UN4 QA-QC -> PWM offset
  };
  const Params* volatile cur_;   // parameter set the ISR uses
  uint8_t frac_, cnt_, n_, p_;   // circuit state (ISR only): phase, UJ2, UN4, UP4
  void recalc();

  uint8_t a0_, a1_;
  uint16_t level_;
  bool mute_;
  Params prm_[2];
  uint8_t act_;  // index of the set cur_ points to
};

}  // namespace sm
