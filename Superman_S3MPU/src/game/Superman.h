/**************************************************************************
    Superman.h - playfield definitions for Atari Superman (1979) running on
    the S3 MPU board.

    Switch, lamp and coil numbers come from the Superman playfield wiring
    diagram (drawing package sheet 3 side A, 021110-01) and match the
    self-test numbers on the coin door label. Scores, timings and sounds
    were measured by running the original SUPMN_K/M/J ROMs in an emulator.
    Items marked VERIFY have not been checked on the real machine.
 **************************************************************************/

#ifndef SUPERMAN_H
#define SUPERMAN_H

// ---------------------------------------------------------------------
// Switches (S number = column * 8 + SD row)
// ---------------------------------------------------------------------
#define SW_COIN_DOOR_TEST       0
#define SW_OUTHOLE              1
#define SW_START                2
#define SW_COIN_RIGHT           3    // "coin 1 (right)"
#define SW_COIN_LEFT            4    // "coin 2 (left)"
#define SW_DROP_TARGET_1        9    // leftmost
#define SW_DROP_TARGET_2        10
#define SW_DROP_TARGET_3        11
#define SW_DROP_TARGET_4        12
#define SW_DROP_TARGET_5        13   // rightmost
#define SW_TOP_LANE_1           16   // left
#define SW_TOP_LANE_2           17
#define SW_TOP_LANE_3           18
#define SW_TOP_LANE_4           19   // right
#define SW_50_POINT             20   // no number on the drawing; from the J13 pin order  VERIFY
#define SW_N_LANE               27
#define SW_A_LANE               28
#define SW_M_LANE               29
#define SW_S_TARGET             32
#define SW_U_TARGET             33
#define SW_P_TARGET             34
#define SW_E_TARGET             35
#define SW_R_TARGET             36
#define SW_LEFT_OUTLANE         40   // "outside left lane rollover" (left drain star)
#define SW_RIGHT_OUTLANE        41   // "outside right lane rollover" (right drain star)
#define SW_UPPER_LEFT_ROLLOVER  42
#define SW_EJECT_HOLE           43
#define SW_TILT                 48
#define SW_CENTER_LOWER_THUMPER 52
#define SW_LOWER_LEFT_THUMPER   53
#define SW_CENTER_RIGHT_THUMPER 56
#define SW_RIGHT_SLINGSHOT      57   // no number on the drawing; from the J11 pin order  VERIFY
#define SW_LEFT_SLINGSHOT       58   // no number on the drawing; from the J12 pin order  VERIFY
#define SW_CENTER_LEFT_THUMPER  59
#define SW_LEFT_SPINNER         60
#define SW_RIGHT_SPINNER        61

// ---------------------------------------------------------------------
// Lamps (DS number = lamp group * 8 + bit)
// ---------------------------------------------------------------------
#define LAMP_BONUS_1K           0    // 1K-9K = lamps 0-8
#define LAMP_BONUS_10K          9
#define LAMP_BONUS_20K          10
#define LAMP_DOUBLE_BONUS       11
#define LAMP_TRIPLE_BONUS       12
#define LAMP_UPPER_LEFT_ROLLOVER 13
#define LAMP_SHOOT_AGAIN        15
#define LAMP_DROP_ARROW_1       16   // 16-20 = drop target 1-5 arrows
#define LAMP_THUMPER_CENTER_LOWER 21
#define LAMP_THUMPER_CENTER_RIGHT 22
#define LAMP_THUMPER_CENTER_LEFT  23
#define LAMP_LETTER_S           24   // 24-31 = S U P E R M A N letters (made)
#define LAMP_TARGET_S           32   // 32-36 = S U P E R targets (blink until made)
#define LAMP_LANE_M             37   // 37-39 = M A N lanes (blink until made)
#define LAMP_TOP_LANE_1         40   // 40-43 = top lanes 1-4
#define LAMP_LEFT_OUTLANE_EB    44   // "lower left special": lit = left drain extra ball
#define LAMP_RIGHT_OUTLANE_SPECIAL 45 // "lower right special"
#define LAMP_LEFT_SPINNER       46
#define LAMP_RIGHT_SPINNER      47
#define LAMP_EJECT_5K           48   // drawing says "2K"; the ROM lights it for the 5,000 value
#define LAMP_EJECT_10K          49   // drawing says "5K"; the ROM lights it for the 10,000 value
#define LAMP_EJECT_EXTRA_BALL   50
#define LAMP_EJECT_SPECIAL      51
#define LAMP_HIGH_SCORE         54   // back box "high score to date"
#define LAMP_TILT               55
#define LAMP_MATCH              60
#define LAMP_BALL_IN_PLAY       62   // on whenever a game is running in the ROM  VERIFY name
#define LAMP_GAME_OVER          63

// ---------------------------------------------------------------------
// Coils (SOL0 value = K number)
// ---------------------------------------------------------------------
#define SOL_CENTER_LOWER_THUMPER 4
#define SOL_LOWER_LEFT_THUMPER  5
#define SOL_COIN_COUNTER_RIGHT  6    // the ROM pulses 6 for the right chute (S3)
#define SOL_COIN_COUNTER_LEFT   7    // and 7 for the left chute (S4)
#define SOL_CENTER_RIGHT_THUMPER 8
#define SOL_RIGHT_SLINGSHOT     9
#define SOL_LEFT_SLINGSHOT      10
#define SOL_CENTER_LEFT_THUMPER 11
#define SOL_DROP_TARGET_RESET   12
#define SOL_EJECT_HOLE          13
#define SOL_TOTAL_PLAYS_COUNTER 14
#define SOL_OUTHOLE             15

// Pulse lengths measured from the original ROM
#define PULSE_THUMPER_MS        26
#define PULSE_SLING_MS          74
#define PULSE_DROP_RESET_MS     205
#define PULSE_EJECT_MS          82
#define PULSE_OUTHOLE_MS        81
#define PULSE_COUNTER_MS        33

// ---------------------------------------------------------------------
// Option switches (raw byte as the original CPU reads it; MAME atari_s2
// layout, checked against the manual's option label)
// ---------------------------------------------------------------------
// Bank 0 (SW A)
#define DIP0_MAX_CREDITS_MASK   0x07  // (value + 1) * 5 credits
#define DIP0_FIVE_BALLS         0x08
#define DIP0_SPECIAL_MASK       0x50  // 0x00 replay, 0x10 extra ball, 0x40 50,000, 0x50 60,000
#define DIP0_FREE_PLAY          0x20
#define DIP0_MATCH_OFF          0x80
// Bank 1 (SW B)
#define DIP1_SUPERMAN_30K       0x10  // set = spellout worth 30,000 instead of 50,000 (manual table 1-4)
#define DIP1_EXTRA_BALL_MASK    0x60  // 0x00 extra ball, 0x20 20,000, 0x60 30,000
// Bank 2 (SW C) - left chute
#define DIP2_COINAGE_MASK       0x1F
#define DIP2_HSTD_OFF           0x80
// Bank 3 (SW D) - right chute
#define DIP3_COINAGE_MASK       0x1F
#define DIP3_HSTD_REPLAYS_MASK  0xC0  // 0xC0 one, 0x00 two, 0x80 three

// ---------------------------------------------------------------------
// Settings memory layout
// ---------------------------------------------------------------------
#define EEPROM_HIGH_SCORE       1    // 4 bytes
#define EEPROM_CREDITS          5
#define EEPROM_REPLAY_1         10   // 4 bytes each
#define EEPROM_REPLAY_2         14
#define EEPROM_REPLAY_3         18
#define EEPROM_TOTAL_PLAYS      26
#define EEPROM_TOTAL_REPLAYS    30
#define EEPROM_HIGH_SCORE_BEATEN 34
#define EEPROM_LEFT_COINS       38
#define EEPROM_RIGHT_COINS      42
#define EEPROM_SPECIALS         100
#define EEPROM_EXTRA_BALLS      104
#define EEPROM_TILTS            108
#define EEPROM_GAME_MINUTES     112
#define EEPROM_INITIALIZED      120  // holds EEPROM_MAGIC once defaults are written
#define EEPROM_MAGIC            0x5A

// Defaults written on first boot. The ROM itself starts with all replay
// levels and the high score at 0 (off) and expects the operator to set
// them in self-test steps 16-19; these are placeholders, change in test.
#define DEFAULT_REPLAY_1        70000
#define DEFAULT_REPLAY_2        120000
#define DEFAULT_REPLAY_3        0
#define DEFAULT_HIGH_SCORE      150000

#endif
