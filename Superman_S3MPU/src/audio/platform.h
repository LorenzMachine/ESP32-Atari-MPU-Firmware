// Platform glue: ROM-in-flash access and critical sections.
// The engine core is plain C++11 so it also builds for the PC host build.
#pragma once
#include <stdint.h>

#define ROM_DATA
#define ROM_BYTE(p) (*(p))

namespace sm {

// The 6800 code wraps every read-modify-write of a byte the IRQ also touches in
// SEI/CLI; the same spots use this guard.  Here the synth runs in one task,
// so it is a no-op.
struct CritSection {
  CritSection() {}
};

}  // namespace sm
