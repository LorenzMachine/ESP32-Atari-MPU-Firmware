/**************************************************************************
    Hercules.h - playfield definitions for Atari Hercules (1979) on the
    S3 MPU board.

    The switch, lamp and coil NUMBERS and what each one does were measured
    by running the original ROM set (herc_k + Atari M/J) in an emulator.
    The NAMES are worked out from that behaviour and a published rules
    description, not from the Hercules wiring diagram: anything that says
    left / right, or where a target sits, is marked VERIFY. Check them with
    the switch and lamp tests on the phone page. A wrong name here does not
    change how the game plays.
 **************************************************************************/
#ifndef HERCULES_H
#define HERCULES_H

// ---------------------------------------------------------------------
// Switches (S number = column * 8 + SD row)
// ---------------------------------------------------------------------
#define SW_COIN_DOOR_TEST       0
#define SW_OUTHOLE              1
#define SW_START                2
#define SW_COIN_RIGHT           3
#define SW_COIN_LEFT            4
#define SW_STAR_500             12   // 500
#define SW_50_POINT             13   // 50
#define SW_PATH_START_1         18   // 500 and opens the Path of Victory for 2 s
#define SW_PATH_START_2         19   //   (three switches, all the same)
#define SW_PATH_START_3         20
#define SW_LANE_DOUBLE          21   // top lane: advances double bonus
#define SW_LANE_EXTRA_BALL      24   // top lane: advances extra ball
#define SW_LANE_SPECIAL         25   // top lane: advances special
#define SW_PATH_END             26   // 500; completes the Path of Victory
#define SW_OUTLANE_A            28   // 5,000, special when lamp 31 is lit   VERIFY side
#define SW_RETURN_A             29   // 3,000, extra ball when lamp 32 is lit VERIFY side
#define SW_RETURN_B             32   // 3,000, extra ball when lamp 33 is lit VERIFY side
#define SW_OUTLANE_B            33   // 5,000, special when lamp 34 is lit   VERIFY side
#define SW_PAD_40K              34   // the four large pad targets, 1,000 each
#define SW_PAD_20K              35
#define SW_PAD_10K              36
#define SW_PAD_30K              37
#define SW_SPINNER              40
#define SW_TILT                 48
#define SW_BUMPER_1             52
#define SW_BUMPER_2             53
#define SW_SLINGSHOT_1          56   // VERIFY side
#define SW_SLINGSHOT_2          57   // VERIFY side

// ---------------------------------------------------------------------
// Lamps
// ---------------------------------------------------------------------
#define LAMP_BONUS_1K           0    // 1K-9K = lamps 0-8
#define LAMP_BONUS_10K          9    // 10K 20K 30K 40K = lamps 9-12
#define LAMP_DOUBLE_1           13   // three advances (13-15) ...
#define LAMP_DOUBLE_BONUS       16   // ... then double bonus itself
#define LAMP_LANE_DOUBLE        17   // top lane made
#define LAMP_EXTRA_BALL_1       18   // four advances (18-21) ...
#define LAMP_EXTRA_BALL         22   // ... then extra ball
#define LAMP_LANE_EXTRA_BALL    23
#define LAMP_SPECIAL_1          24   // five advances (24-28) ...
#define LAMP_SPECIAL            29   // ... then special
#define LAMP_LANE_SPECIAL       30
#define LAMP_OUTLANE_A_SPECIAL  31
#define LAMP_RETURN_A_EB        32
#define LAMP_RETURN_B_EB        33
#define LAMP_OUTLANE_B_SPECIAL  34
#define LAMP_PAD_40K            35   // 35-38 flash while that pad is needed
#define LAMP_PAD_20K            36
#define LAMP_PAD_10K            37
#define LAMP_PAD_30K            38
#define LAMP_SPINNER_3K         41
#define LAMP_SHOOT_AGAIN        43
#define LAMP_PATH_DOUBLE        44   // 44-46 flash when a Path of Victory
#define LAMP_PATH_EXTRA_BALL    45   // would collect that award
#define LAMP_PATH_SPECIAL       46
#define LAMP_SPINNER_1K         48
#define LAMP_SPINNER_2K         49
#define LAMP_HIGH_SCORE         54
#define LAMP_TILT               55
#define LAMP_MATCH              60
#define LAMP_BALL_IN_PLAY       62   // on during every game in the ROM  VERIFY name
#define LAMP_GAME_OVER          63

// ---------------------------------------------------------------------
// Coils (SOL0 value). Hercules has no drop targets or eject hole, so 10-13
// are never fired.
// ---------------------------------------------------------------------
#define SOL_BUMPER_1            4
#define SOL_BUMPER_2            5
#define SOL_COIN_COUNTER_RIGHT  6
#define SOL_COIN_COUNTER_LEFT   7
#define SOL_SLINGSHOT_1         8
#define SOL_SLINGSHOT_2         9
#define SOL_TOTAL_PLAYS_COUNTER 14
#define SOL_OUTHOLE             15

// Pulse lengths measured from the original ROM
#define PULSE_BUMPER_MS         40
#define PULSE_SLING_MS          74
#define PULSE_OUTHOLE_MS        81
#define PULSE_COUNTER_MS        32

// ---------------------------------------------------------------------
// Option banks (raw byte as the original CPU reads it, 0 = switch ON).
// Read from the ROM code, so the meanings are what the game does.
// ---------------------------------------------------------------------
// Bank 0
#define DIP0_MAX_CREDITS_MASK   0x07  // (value + 1) * 5 credits
#define DIP0_INLANES_RESET      0x04  // set = lit extra ball / special lanes go out at
                                      // ball end (same bit as max credits above 20)
#define DIP0_FIVE_BALLS         0x08
#define DIP0_LEVEL_EXTRA_BALL   0x10  // set = replay levels award an extra ball
#define DIP0_SPECIAL_MASK       0x50  // 0x00 replay, 0x10 extra ball, 0x40 50,000, 0x50 60,000
#define DIP0_FREE_PLAY          0x20
#define DIP0_MATCH_OFF          0x80
// Bank 1
#define DIP1_LANES_ONCE         0x10  // set = a top lane only advances its row once
#define DIP1_EXTRA_BALL_MASK    0x60  // 0x00 extra ball, 0x20 20,000, 0x60 30,000
#define DIP1_ONE_SIDE_LIT       0x80  // set = one side lit at a time, slings swap it
// Bank 2 - left chute
#define DIP2_COINAGE_MASK       0x1F
#define DIP2_LANES_NEVER_LIT    0x20  // set = return / outlanes never light
#define DIP2_HSTD_OFF           0x80
// Bank 3 - right chute
#define DIP3_COINAGE_MASK       0x1F
#define DIP3_ROWS_RESET         0x20  // set = a row one step short is lost at ball end
#define DIP3_HSTD_REPLAYS_MASK  0xC0  // 0xC0 one, 0x00 two, 0x80 three

// ---------------------------------------------------------------------
// Settings memory: the same places as Superman (the phone page and app read
// them), with its own magic so a board that ran Superman starts Hercules
// with Hercules defaults.
// ---------------------------------------------------------------------
#define EEPROM_HIGH_SCORE       1
#define EEPROM_CREDITS          5
#define EEPROM_REPLAY_1         10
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
#define EEPROM_INITIALIZED      120
#define EEPROM_MAGIC            0x48  // 'H'

// Placeholders, as on Superman: the ROM starts with all of these at 0 and
// expects the operator to set them in self-test steps 16-19
#define DEFAULT_REPLAY_1        100000
#define DEFAULT_REPLAY_2        200000
#define DEFAULT_REPLAY_3        0
#define DEFAULT_HIGH_SCORE      150000

#endif
