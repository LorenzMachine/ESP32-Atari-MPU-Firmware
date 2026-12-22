/**************************************************************************
    HwConfig.h - tunables for the S3 MPU hardware layer. Items marked
    VERIFY have not been checked on a running board (the PCBs were ordered
    2026-11-10 and are untested).
 **************************************************************************/
#pragma once

// SPI clock for all three chains. HCT595/165 at 5 V manage 20+ MHz; the
// limit is the 1K/2K MISO divider and the 3.3 V -> HCT input margin.
// 4 MHz gives ~4 us per 16-bit latch, i.e. about 4 us set-up / strobe /
// hold for the three-step J4 writes (2/3/2 us is enough).
#define HW_SPI_HZ                 4000000

// The I/O task runs every 256 us (8 sub-ticks per original 2.048 ms IRQ).
#define HW_SUBTICK_US             256
#define HW_SUBTICKS_PER_TICK      8

// Displays: one digit per 2.048 ms tick (as the original IRQ). Brightness
// is the digit's on-time as a percentage of its 2.048 ms slot, settable at
// run time (machine::setBrightness, console SET BRIGHT). The default 75 %
// trims the AO3401A FETs (which drop far less than the original TIP107
// Darlingtons) back towards the original brightness.  VERIFY on the machine.
// The off point is timed to a few us inside a sub-tick, so every value in
// the range is a real step.
#define HW_DIGIT_DUTY_DEFAULT     75
#define HW_DIGIT_DUTY_MIN         5
#define HW_DIGIT_DUTY_MAX         85     // leaves time for the next refresh
// 1 = digit select 1 drives the rightmost digit.  VERIFY
#define HW_DISPLAY_DIGITS_REVERSED 0

// Switches: each column is read once per 2.048 ms tick. The column address
// goes out on IOBA at the end of the previous sub-tick, so it has ~200 us
// to settle (it needs about 30 us). A change is accepted after
// this many identical reads (3 = 4-6 ms).
#define HW_SWITCH_DEBOUNCE_SCANS  3

// Lamps: a lamp group is written as soon as it changes; on top of that one
// group is re-written every this many sub-ticks (recovers a latch upset).
#define HW_LAMP_REFRESH_SUBTICKS  4
// 1 = a written 0 bit lights the lamp.  VERIFY
#define HW_LAMP_INVERT            0

// Coils. SOL0 value for "no coil": must not be 0 (= SOLDISABLE).
#define HW_SOL0_IDLE              0x01
#define HW_FIRST_COIL             4
#define HW_LAST_COIL              15
#define HW_SOL1_SOLENABLE         7
#define HW_NUM_SOL1_OUTPUTS       7     // outputs 0-6 are plain outputs
// After an overcurrent trip, the coils are not re-armed sooner than this.
#define HW_REARM_HOLDOFF_MS       2000

// IORESET watchdog: the timer ISR toggles WDOG_HB once per tick, but only
// while the I/O task has checked in within this many sub-ticks.
#define HW_HB_TASK_GRACE_SUBTICKS 32
// ...and, once enabled, while loop() has called io::loopAlive() within
// this many ms. A stuck game loop then resets the I/O board.
#define HW_LOOP_TIMEOUT_MS        1000

// Power-up: time the heartbeat runs before the I/O board is treated as
// out of reset (C9 1 uF charging through the D3 pump).  VERIFY on a scope.
#define HW_IORESET_RELEASE_MS     150

// Task placement
#define HW_IO_TASK_CORE           1
#define HW_IO_TASK_PRIORITY       (configMAX_PRIORITIES - 2)
