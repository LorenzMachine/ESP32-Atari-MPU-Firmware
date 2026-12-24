/**************************************************************************
    PageNames.h - the phone page's switch, lamp, coil and event names
    (JavaScript) and the settings that differ (HTML) for each game, pasted
    into src/net/WebPage.h by the compiler.
 **************************************************************************/
#pragma once
#include "Game.h"

#if GAME == GAME_SUPERMAN
#define PAGE_EVENT_11 "SUPERMAN complete"
#define PAGE_EVENT_17 "Drop targets complete"
#define PAGE_NAMES \
  "const SW={0:'Coin door test',1:'Outhole',2:'Start',3:'Coin right',4:'Coin left',9:'Drop target 1',10:'Drop target 2',11:'Drop target 3',12:'Drop target 4',13:'Drop target 5',16:'Top lane 1',17:'Top lane 2',18:'Top lane 3',19:'Top lane 4',20:'50 point',27:'N lane',28:'A lane',29:'M lane',32:'S target',33:'U target',34:'P target',35:'E target',36:'R target',40:'Left outlane',41:'Right outlane',42:'Upper L rollover',43:'Eject hole',48:'Tilt',52:'Ctr lower thumper',53:'Lower L thumper',56:'Ctr right thumper',57:'Right sling',58:'Left sling',59:'Ctr left thumper',60:'Left spinner',61:'Right spinner'};\n" \
  "const LAMP={9:'Bonus 10K',10:'Bonus 20K',11:'Double bonus',12:'Triple bonus',13:'Upper L rollover',15:'Shoot again',21:'Thumper ctr lower',22:'Thumper ctr right',23:'Thumper ctr left',44:'L outlane EB',45:'R outlane special',46:'Left spinner',47:'Right spinner',48:'Eject 5K',49:'Eject 10K',50:'Eject EB',51:'Eject special',54:'High score',55:'Tilt',60:'Match',62:'Lamp 62 (ball?)',63:'Game over'};\n" \
  "for(let i=0;i<9;i++)LAMP[i]='Bonus '+(i+1)+'K';\n" \
  "for(let i=0;i<5;i++)LAMP[16+i]='Drop arrow '+(i+1);\n" \
  "'SUPERMAN'.split('').forEach((c,i)=>{LAMP[24+i]='Letter '+c;LAMP[32+i]=(i<5?'Target ':'Lane ')+c});\n" \
  "for(let i=0;i<4;i++)LAMP[40+i]='Top lane '+(i+1);\n" \
  "const COIL={4:'Ctr lower thumper',5:'Lower L thumper',6:'Coin counter R',7:'Coin counter L',8:'Ctr right thumper',9:'Right sling',10:'Left sling',11:'Ctr left thumper',12:'Drop target reset',13:'Eject hole kicker',14:'Total plays counter',15:'Outhole kicker'};\n"
#define PAGE_SETTINGS \
  "<div class=\"setrow\"><label for=\"gMAXCREDITS\">Maximum credits</label><select id=\"gMAXCREDITS\" data-k=\"MAXCREDITS\"><option value=\"5\">5</option><option value=\"10\">10</option><option value=\"15\">15</option><option value=\"20\">20</option><option value=\"25\">25</option><option value=\"30\">30</option><option value=\"35\">35</option><option value=\"40\">40</option></select></div>\n" \
  "<div class=\"setrow\"><label for=\"gSPECIAL\">Special award</label><select id=\"gSPECIAL\" data-k=\"SPECIAL\"><option value=\"REPLAY\">Replay</option><option value=\"EXTRABALL\">Extra ball</option><option value=\"50000\">50,000 points</option><option value=\"60000\">60,000 points</option></select></div>\n" \
  "<div class=\"setrow\"><label for=\"gSUPERMAN\">Spelling SUPERMAN</label><select id=\"gSUPERMAN\" data-k=\"SUPERMAN\"><option value=\"50000\">50,000 points</option><option value=\"30000\">30,000 points</option></select></div>\n"

#elif GAME == GAME_HERCULES
#define PAGE_EVENT_11 "Path of Victory"
#define PAGE_EVENT_17 "Double bonus"
#define PAGE_NAMES \
  "const SW={0:'Coin door test',1:'Outhole',2:'Start',3:'Coin right',4:'Coin left',12:'500 star',13:'50 point',18:'Path start 1',19:'Path start 2',20:'Path start 3',21:'Top lane: double',24:'Top lane: extra ball',25:'Top lane: special',26:'Path end',28:'Outlane A',29:'Return lane A',32:'Return lane B',33:'Outlane B',34:'Pad 40K',35:'Pad 20K',36:'Pad 10K',37:'Pad 30K',40:'Spinner',48:'Tilt',52:'Bumper 1',53:'Bumper 2',56:'Sling 1',57:'Sling 2'};\n" \
  "const LAMP={9:'Bonus 10K',10:'Bonus 20K',11:'Bonus 30K',12:'Bonus 40K',16:'Double bonus',17:'Lane: double',22:'Extra ball',23:'Lane: extra ball',29:'Special',30:'Lane: special',31:'Outlane A special',32:'Return A extra ball',33:'Return B extra ball',34:'Outlane B special',35:'Pad 40K',36:'Pad 20K',37:'Pad 10K',38:'Pad 30K',41:'Spinner 3,000',43:'Shoot again',44:'Path: double',45:'Path: extra ball',46:'Path: special',48:'Spinner 1,000',49:'Spinner 2,000',54:'High score',55:'Tilt',60:'Match',62:'Lamp 62 (ball?)',63:'Game over'};\n" \
  "for(let i=0;i<9;i++)LAMP[i]='Bonus '+(i+1)+'K';\n" \
  "for(let i=0;i<3;i++)LAMP[13+i]='Double row '+(i+1);\n" \
  "for(let i=0;i<4;i++)LAMP[18+i]='Extra ball row '+(i+1);\n" \
  "for(let i=0;i<5;i++)LAMP[24+i]='Special row '+(i+1);\n" \
  "const COIL={4:'Bumper 1',5:'Bumper 2',6:'Coin counter R',7:'Coin counter L',8:'Sling 1',9:'Sling 2',10:'Not used',11:'Not used',12:'Not used',13:'Not used',14:'Total plays counter',15:'Outhole kicker'};\n"
// On Hercules two option bits do double duty, as in the ROM: more than 20
// credits also puts out the lit extra ball / special lanes at ball end, so the
// page stops at 20, and two of the special awards change what replay scores give.
#define PAGE_SETTINGS \
  "<div class=\"setrow\"><label for=\"gMAXCREDITS\">Maximum credits</label><select id=\"gMAXCREDITS\" data-k=\"MAXCREDITS\"><option value=\"5\">5</option><option value=\"10\">10</option><option value=\"15\">15</option><option value=\"20\">20</option></select></div>\n" \
  "<div class=\"setrow\"><label for=\"gSPECIAL\">Special award</label><select id=\"gSPECIAL\" data-k=\"SPECIAL\"><option value=\"REPLAY\">Replay</option><option value=\"50000\">50,000 points</option><option value=\"EXTRABALL\">Extra ball (replay scores too)</option><option value=\"60000\">60,000 points (replay scores: extra ball)</option></select></div>\n"
#endif
