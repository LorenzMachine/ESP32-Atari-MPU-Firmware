/**************************************************************************
    BoardPins.h - S3 MPU board: ESP32-S3 GPIO map and shift-register bit
    maps.

    Source: DESIGN_NOTES.md "ESP32-S3 pin map" (re-assigned 2026-11-08) and
    "Shift-register bits re-ordered 2026-11-08", checked against a netlist
    exported from S3 MPU.kicad_sch on 2026-11-10. Where the notes disagree
    with each other (older prose: WDOG_HB on IO47, IN_LOAD on IO14, U7
    table of 2026-11-07), the netlist wins and is what is used here.
 **************************************************************************/
#pragma once
#include <stdint.h>

namespace pins {

// --- shared SPI bus: J4 chain (U4->U5), display chain (U8->U9), inputs (U6/U7)
constexpr int kSpiMosi    = 3;    // U4 SER, U8 SER
constexpr int kSpiSck     = 10;   // SRCLK of U4/U5/U8/U9, CP of U6/U7
constexpr int kSpiMiso    = 13;   // U6 Q7 through a 1K/2K divider
constexpr int kJ4Latch    = 12;   // RCLK of U4/U5
constexpr int kDispLatch  = 8;    // RCLK of U8/U9
constexpr int kOutEnable  = 9;    // ~OE of U4/U5/U8/U9 (J4_OE), 10K pull-up: high = all off
constexpr int kInLoad     = 38;   // ~PL of U6/U7
constexpr int kWdogHb     = 11;   // IORESET watchdog charge pump (C8/D3/C9/Q1)

// --- audio (PCM5102A U11)
constexpr int kI2sBck     = 48;
constexpr int kI2sLrck    = 21;
constexpr int kI2sDout    = 47;
constexpr int kDacXsmt    = 14;   // 10K pull-down: low = muted

// --- microSD J5 (SDMMC 1-bit)
constexpr int kSdClk      = 42;
constexpr int kSdCmd      = 2;
constexpr int kSdD0       = 41;
constexpr int kSdDetect   = 1;    // internal pull-up; low = card in (VERIFY socket polarity)

// --- CAN (SN65HVD230 U12)
constexpr int kCanTx      = 7;
constexpr int kCanRx      = 6;

// --- I2C Qwiic J13
constexpr int kI2cSda     = 4;
constexpr int kI2cScl     = 5;

// --- WS2812 ports J8-J11 (through 74HCT245 U13)
constexpr int kLedData[4] = { 18, 17, 16, 15 };   // LED1..LED4

// --- J14 service header spares, UART0
constexpr int kSpareIo40  = 40;   // J14-5
constexpr int kSpareIo39  = 39;   // J14-6
constexpr int kUart0Tx    = 43;
constexpr int kUart0Rx    = 44;

// ------------------------------------------------------------------------
// J4 chain, one 16-bit word sent MSB first. The first bit out ends at U5 QH,
// so word bit 15..8 = U5 QH..QA and bit 7..0 = U4 QH..QA.
//   U4 QA-QH = IOBA2, IOBA1, IOBA0, IOBD7, IOBD6, IOBD4, IOBD5, IOLAMPWR
//   U5 QA-QH = HB_LED, -, IOSOLWR0, IOSOLWR1, IOBD0, IOBD3, IOBD1, IOBD2
// Levels go straight to J4 (no inverters).
// ------------------------------------------------------------------------
constexpr uint8_t kJ4BitBA[3] = { 2, 1, 0 };                    // IOBA0..2
constexpr uint8_t kJ4BitBD[8] = { 12, 14, 15, 13, 5, 6, 4, 3 }; // IOBD0..7
constexpr uint16_t kJ4LampWr  = 1u << 7;    // IOLAMPWR, active low
constexpr uint16_t kJ4HbLed   = 1u << 8;    // LED2
constexpr uint16_t kJ4SolWr0  = 1u << 10;   // IOSOLWR0, active high
constexpr uint16_t kJ4SolWr1  = 1u << 11;   // IOSOLWR1, active low
// Strobes idle: IOLAMPWR high, IOSOLWR1 high, IOSOLWR0 low (same as RN1)
constexpr uint16_t kJ4Idle    = kJ4LampWr | kJ4SolWr1;

// ------------------------------------------------------------------------
// Display chain, one 16-bit word sent MSB first: bit 15..8 = U9 QH..QA,
// bit 7..0 = U8 QH..QA.
//   U8 QA-QH = DD0, DD1, DD2, DD3, ~STB1, ~STB2, ~STB3, ~STB4
//   U9 QA-QH = ~STB5, ~STB6, DIG1, DIG2, DIG3, DIG4, DIG5, DIG6
// DIG high = digit on (ULN2003A -> AO3401A). ~STB idle high; the 4511
// latches on the rising edge.
// ------------------------------------------------------------------------
constexpr uint16_t kDispDdMask   = 0x000F;
constexpr uint8_t  kDispStbShift = 4;        // ~STB1 = bit 4 ... ~STB6 = bit 9
constexpr uint16_t kDispStbAll   = 0x03F0;
constexpr uint8_t  kDispDigShift = 10;       // DIG1 = bit 10 ... DIG6 = bit 15
constexpr uint16_t kDispDigAll   = 0xFC00;

// ------------------------------------------------------------------------
// Inputs: U7 Q7 -> U6 DS, U6 Q7 -> MISO. After ~PL, a 16-bit read MSB first
// gives bit 15..8 = U6 D7..D0 and bit 7..0 = U7 D7..D0.
//   U6 D0-D7 = SD3, SD2, SD1, SD0, SD4, SD5, ~TEST, ~DISABLE (pull-ups)
//   U7 D0-D7 = OPT5, OPT6, OPT7, OPT8, OPT1, OPT2, OPT3, OPT4 (closed = 0 = ON)
//   OPTn = option position n, 1-8 from the top of SW4 (switch n = pins
//   n and 17-n; OPT1 on pin 16). Changed 2026-11-27.
// ------------------------------------------------------------------------
constexpr uint8_t kU6BitSD[6]  = { 3, 2, 1, 0, 4, 5 };   // SD0..5 -> U6 Dn
constexpr uint8_t kU6BitTest    = 6;
constexpr uint8_t kU6BitDisable = 7;
constexpr uint8_t kU7BitOpt[8] = { 4, 5, 6, 7, 0, 1, 2, 3 }; // OPT1..8 (top to bottom) -> U7 Dn

}  // namespace pins
