/**************************************************************************
    WebPage.h - the phone page served at http://192.168.4.1 (Net.cpp).

    Uses this board's API: /api/info, /api/wifi, /api/cmd, /api/state,
    /api/audits, /update. Has the first-time Wi-Fi setup screen, a Settings
    tab (game settings, display brightness, Wi-Fi) and the four LED ports.

    The Android app (S3 MPU/android) shows this same page. When it runs
    inside the app, window.PinballRemote exists and is told about Wi-Fi
    password changes so the app can reconnect by itself.
 **************************************************************************/
#pragma once
#include <Arduino.h>
#include "../game/Game.h"
#include "../game/PageNames.h"

static const char WEB_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>)HTML" GAME_NAME R"HTML( · LMW</title>
<style>
:root{--bg:#000;--card:#0c0c0c;--card2:#151515;--ink:#fff;--mut:#9a9a9a;--line:#262626;--line2:#3a3a3a;--acc:#fff;--on:#f5c518;--hit:#22c55e;--warn:#ff6b4a;--r:14px}
*{box-sizing:border-box}html{color-scheme:dark}
body{margin:0;background:var(--bg);color:var(--ink);font:15px/1.45 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;-webkit-font-smoothing:antialiased}
header{position:sticky;top:0;z-index:2;background:rgba(0,0,0,.92);backdrop-filter:blur(8px);border-bottom:1px solid var(--line);padding:12px 16px 10px}
.top{display:flex;align-items:center;gap:14px;max-width:900px;margin:0 auto}
.logo{height:38px;width:auto;color:var(--ink);flex:none}
.ttl{flex:1;min-width:0;border-left:1px solid var(--line2);padding-left:14px}
h1{font-size:15px;font-weight:700;letter-spacing:.14em;text-transform:uppercase;margin:0}
#status{display:block;font-size:12.5px;color:var(--mut);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}
button{font:inherit;font-size:14px;border:1.5px solid var(--line2);background:transparent;color:var(--ink);border-radius:12px;padding:9px 14px;cursor:pointer;transition:background .15s,border-color .15s}
button:hover:not(:disabled){border-color:var(--ink)}button:active:not(:disabled){background:var(--card2)}
button.primary{background:var(--acc);border-color:var(--acc);color:#000;font-weight:600}button.primary:active:not(:disabled){background:#d9d9d9}
button.danger{color:var(--warn);border-color:rgba(255,107,74,.55)}button.danger:hover:not(:disabled){border-color:var(--warn)}
button:disabled{opacity:.35;cursor:default}
nav{display:flex;gap:6px;max-width:900px;margin:12px auto 0;overflow-x:auto;scrollbar-width:none;-webkit-overflow-scrolling:touch}nav::-webkit-scrollbar{display:none}
nav button{flex:none;padding:7px 14px;font-size:13px;font-weight:600;letter-spacing:.06em;text-transform:uppercase;border-radius:999px;border-color:var(--line)}
nav button.sel{background:var(--ink);color:#000;border-color:var(--ink)}
main{padding:16px 16px 48px;max-width:900px;margin:0 auto}section{display:none}section.sel{display:block}
section>p.note:first-child{margin-top:0}
.card{background:var(--card);border:1px solid var(--line);border-radius:var(--r);padding:16px;margin-bottom:12px}
.card>b:first-child,.card>.row:first-child>b:first-child{font-size:13px;letter-spacing:.1em;text-transform:uppercase}
.note{font-size:13px;color:var(--mut)}.warn{color:var(--warn)}
progress{width:100%;height:10px;accent-color:var(--ink)}input[type=file]{max-width:100%;color:var(--mut)}
input[type=text],input[type=password],input[type=number],select{font:inherit;padding:9px 11px;border:1px solid var(--line2);border-radius:10px;background:var(--card2);color:var(--ink);outline:none}
input:focus,select:focus{border-color:var(--ink)}
input[type=checkbox]{accent-color:var(--ink);width:18px;height:18px}.setrow label.showpw{min-width:0;display:flex;gap:8px;align-items:center;color:var(--mut);cursor:pointer}
input[type=range]{width:170px;vertical-align:middle;accent-color:var(--ink)}
.disprow{display:flex;gap:6px;align-items:center;flex-wrap:wrap;margin-bottom:10px}
.disprow label{flex:1 1 100%;font-size:12px;letter-spacing:.08em;text-transform:uppercase;color:var(--mut)}
.disprow input{font:20px ui-monospace,Consolas,monospace;letter-spacing:4px;width:calc(6ch + 52px);padding:6px 8px;text-align:right;color:#ff5a36;background:#0a0300;border-color:#3a1a10}
table{border-collapse:collapse;width:100%}td{padding:9px 4px;border-bottom:1px solid var(--line)}tr:last-child td{border-bottom:0}
td.v{text-align:right;font-variant-numeric:tabular-nums;font-weight:600}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(132px,1fr));gap:8px}
.cell{border:1px solid var(--line);background:var(--card);border-radius:10px;padding:7px 9px;font-size:13px;min-height:48px;text-align:left}
.cell b{display:block;font-size:10.5px;letter-spacing:.06em;text-transform:uppercase;color:var(--mut);font-weight:600}
.lamp.on{background:var(--on);color:#111;border-color:var(--on);box-shadow:0 0 14px rgba(245,197,24,.35)}.lamp.on b{color:#4a3b00}
.sw.closed{background:var(--hit);color:#fff;border-color:var(--hit)}.sw.closed b{color:#e7ffe9}
.sw.flash{outline:2px solid var(--hit);outline-offset:2px}
.log{font:12.5px ui-monospace,Consolas,monospace;max-height:220px;overflow:auto;white-space:pre-wrap;background:var(--card2);border-radius:10px;padding:10px;color:#cfcfcf}
.modebtn{display:block;width:100%;text-align:left;margin-top:8px;padding:12px 14px}.modebtn b{display:block}
.modebtn.sel{background:var(--ink);border-color:var(--ink);color:#000}.modebtn.sel .note{color:#444}
.setrow{display:flex;gap:10px;align-items:center;flex-wrap:wrap;margin-top:10px}button.step{padding:6px 12px;font-size:12px;border-radius:9px;line-height:1}.volctl{display:inline-flex;align-items:center;gap:6px;white-space:nowrap}.volval{min-width:3.4em;text-align:center}.setrow label{min-width:140px;color:#d0d0d0}
code{font:13px ui-monospace,Consolas,monospace;background:var(--card2);padding:1px 5px;border-radius:5px}
#setup{position:fixed;inset:0;background:var(--bg);z-index:10;overflow:auto;padding:24px 16px;display:none}
#setup .card{max-width:520px;margin:0 auto 12px}
.hero{text-align:center;margin:8px auto 22px;max-width:520px}.hero .logo{height:auto;width:170px}
.hero .tag{margin-top:12px;font-size:12px;letter-spacing:.32em;text-transform:uppercase;color:var(--mut)}
.risk{border:1px solid rgba(255,107,74,.5);background:rgba(255,107,74,.07);border-radius:10px;padding:12px;margin:10px 0;font-size:14px}
footer{max-width:900px;margin:0 auto;padding:0 16px 28px;text-align:center;font-size:11px;letter-spacing:.24em;text-transform:uppercase;color:#555}
@media (max-width:420px){.logo{height:32px}h1{font-size:13.5px}#testBtn{padding:8px 11px;font-size:13px}}
</style></head><body>
<div id="setup">
<div class="hero"><svg class="logo" role="img" aria-label="LMW" xmlns="http://www.w3.org/2000/svg" viewBox="0 0 63.84 43"><path fill="currentColor" d="M1.68 0L0 1.68L0 16.8L11.76 16.8L13.44 15.12L13.44 13.44L5.04 13.44L5.04 0ZM18.48 0L16.8 1.68L16.8 16.8L21.84 16.8L21.84 3.36L25.2 3.36L25.2 16.8L30.24 16.8L30.24 3.36L33.6 3.36L33.6 16.8L36.96 16.8L38.64 15.12L38.64 0ZM43.68 0L42 1.68L42 16.8L62.16 16.8L63.84 15.12L63.84 0L58.8 0L58.8 13.44L55.44 13.44L55.44 0L50.4 0L50.4 13.44L47.04 13.44L47.04 0ZM3.4 36.99L21.58 42.9A2 2 0 0 0 23.23 39.29L6.87 29.4A4.2 4.2 0 1 0 3.4 36.99ZM56.97 29.4L40.61 39.29A2 2 0 0 0 42.26 42.9L60.44 36.99A4.2 4.2 0 1 0 56.97 29.4Z"/><circle fill="currentColor" cx="31.92" cy="31.5" r="3.6"/></svg><div class="tag">Machine setup</div></div>
<div class="card"><h1>Welcome</h1>
<p>Before you use this page, choose how phones join the machine's Wi-Fi <b class="ssid"></b>.</p>
<p class="note">It uses the factory password <code>)HTML" BOARD_FACTORY_PW R"HTML(</code> until you choose.</p></div>
<div class="card"><b>Option 1 (recommended): set your own password</b>
<div class="setrow"><label for="su1">New password</label><input type="password" id="su1" autocomplete="new-password"></div>
<div class="setrow"><label for="su2">Again</label><input type="password" id="su2" autocomplete="new-password"></div>
<div class="setrow"><label class="showpw"><input type="checkbox" data-pw="su1,su2"> Show password</label></div>
<p class="note">8 to 63 characters. Write it down: you'll need it on every phone.</p>
<button class="primary" id="suPass">Set password</button></div>
<div class="card"><b>Option 2: leave the Wi-Fi open</b>
<div class="risk warn">Without a password, <b>anyone within Wi-Fi range</b> can join <b class="ssid"></b> and use this page. They can fire the coils, change the game settings, clear the audits and the high score, and install new firmware. Firing a coil while someone is working on the machine can hurt them or damage the game.</div>
<p class="note">You can set a password later in Settings. If you forget it, hold the TEST button on the board for 10 seconds to come back to this screen.</p>
<label class="row"><input type="checkbox" id="suAccept"> I understand and accept these risks</label>
<p><button class="danger" id="suOpen" disabled>Leave the Wi-Fi open</button></p></div>
<div class="card"><p id="suInfo" class="note"></p></div>
</div>
<header>
<div class="top"><svg class="logo" role="img" aria-label="LMW" xmlns="http://www.w3.org/2000/svg" viewBox="0 0 63.84 43"><path fill="currentColor" d="M1.68 0L0 1.68L0 16.8L11.76 16.8L13.44 15.12L13.44 13.44L5.04 13.44L5.04 0ZM18.48 0L16.8 1.68L16.8 16.8L21.84 16.8L21.84 3.36L25.2 3.36L25.2 16.8L30.24 16.8L30.24 3.36L33.6 3.36L33.6 16.8L36.96 16.8L38.64 15.12L38.64 0ZM43.68 0L42 1.68L42 16.8L62.16 16.8L63.84 15.12L63.84 0L58.8 0L58.8 13.44L55.44 13.44L55.44 0L50.4 0L50.4 13.44L47.04 13.44L47.04 0ZM3.4 36.99L21.58 42.9A2 2 0 0 0 23.23 39.29L6.87 29.4A4.2 4.2 0 1 0 3.4 36.99ZM56.97 29.4L40.61 39.29A2 2 0 0 0 42.26 42.9L60.44 36.99A4.2 4.2 0 1 0 56.97 29.4Z"/><circle fill="currentColor" cx="31.92" cy="31.5" r="3.6"/></svg><div class="ttl"><h1>Superman</h1><span id="status">Connecting...</span></div>
<button id="testBtn" class="primary">Start test mode</button></div>
<nav><button data-tab="sw" class="sel">Switches</button><button data-tab="coil">Coils</button><button data-tab="lamp">Lamps</button><button data-tab="disp">Displays</button><button data-tab="set">Settings</button><button data-tab="modes">Sound</button><button data-tab="leds">LEDs</button><button data-tab="audit">Audits</button><button data-tab="upd">Update</button></nav>
</header>
<main>
<section id="sw" class="sel">
<p class="note">Live switch matrix. A closed switch turns green; in test mode every closure is logged below, even short ones.</p>
<div class="grid" id="swGrid"></div>
<div class="card" style="margin-top:10px"><div class="row"><b>Closures</b><button id="clearLog">Clear</button></div><div class="log" id="log"></div></div>
</section>
<section id="coil">
<div class="card"><p class="warn">Coils fire for real. Keep hands clear of the playfield.</p>
<div class="row">Pulse <input type="range" id="pulse" min="10" max="100" step="5" value="30"><span id="pulseVal">30 ms</span></div></div>
<div class="grid" id="coilGrid"></div>
<div class="card" style="margin-top:10px"><div class="row">
<button id="flipBtn">Flipper relay: off</button><button id="lockBtn">Coin lockout coil: off</button></div>
<p class="note">Flipper relay on lets you try the flipper buttons.</p></div>
</section>
<section id="lamp">
<div class="card"><div class="row">
<button id="allOn">All on</button><button id="allOff">All off</button>
<button id="walkBtn">Walk</button><select id="walkMs"><option value="300">0.3 s</option><option value="1000" selected>1 s</option><option value="2000">2 s</option></select>
<span id="walkInfo" class="note"></span></div></div>
<div class="grid" id="lampGrid"></div>
</section>
<section id="disp">
<div class="card"><div class="row">
<button id="dispCycle">Cycle 0-9 on all</button><button id="disp8">All 8s</button><button id="dispClear">Clear all</button>
<span id="dispInfo" class="note"></span></div>
<p class="note">Type up to 6 digits for a display (a space is a blank digit) and press Show. Cycle runs one display through 000000 to 999999.</p></div>
<div class="card" id="dispRows"></div>
</section>
<section id="set">
<div class="card"><b>Game</b> <span id="gameInfo" class="note"></span>
<div class="setrow"><label for="gFREEPLAY">Play</label><select id="gFREEPLAY" data-k="FREEPLAY"><option value="0">Credits</option><option value="1">Free play</option></select></div>
<div class="setrow"><label for="gBALLS">Balls per game</label><select id="gBALLS" data-k="BALLS"><option value="3">3</option><option value="5">5</option></select></div>
<div class="setrow"><label for="gEXTRABALL">Extra ball</label><select id="gEXTRABALL" data-k="EXTRABALL"><option value="1">Award the ball</option><option value="0">30,000 points instead</option></select></div>
<div class="setrow"><label for="gMATCH">Match</label><select id="gMATCH" data-k="MATCH"><option value="1">On</option><option value="0">Off</option></select></div>
<div class="setrow"><label for="gHSTD">High score to date</label><select id="gHSTD" data-k="HSTD"><option value="1">On</option><option value="0">Off</option></select></div>
<div class="setrow"><label for="gHSREPLAYS">High score replays</label><select id="gHSREPLAYS" data-k="HSREPLAYS"><option value="1">1 replay</option><option value="2">2 replays</option><option value="3">3 replays</option></select></div>
)HTML" PAGE_SETTINGS R"HTML(<div class="setrow"><label for="gCOINLEFT">Left coin slot</label><select id="gCOINLEFT" data-k="COINLEFT" class="coins"></select></div>
<div class="setrow"><label for="gCOINRIGHT">Right coin slot</label><select id="gCOINRIGHT" data-k="COINRIGHT" class="coins"></select></div>
<p class="note">Changes apply from the next game. The first five can also be changed by flipping a switch on the board's SW4 while the machine is on; the last change wins.</p></div>
<div class="card"><b>Displays</b>
<div class="setrow"><label for="gBRIGHT">Brightness</label><input type="range" id="gBRIGHT" data-k="BRIGHT" min="5" max="85"><span id="brightVal"></span> %</div>
<p class="note">How long each digit is lit, in % of its time slot. 75 % is the default.</p></div>
<div class="card"><b>Mission Pinball (MPF)</b>
<p class="note">For your own rules: the Mission Pinball Framework on a PC or Raspberry Pi runs the machine through the USB-C port, and the built-in game is off. The board restarts to change over.</p>
<div class="row"><button id="mpfBtn">Switch to MPF mode</button><span id="mpfInfo" class="note"></span></div></div>
<div class="card"><b>SW4 on the board</b>
<table><tr><td>1</td><td>ON free play, OFF credits</td></tr><tr><td>2</td><td>ON 5 balls, OFF 3 balls</td></tr><tr><td>3</td><td>ON extra balls, OFF 30,000 points</td></tr><tr><td>4</td><td>ON match, OFF no match</td></tr><tr><td>5</td><td>ON high score to date, OFF none</td></tr><tr><td>6</td><td>ON Wi-Fi on, OFF Wi-Fi off</td></tr><tr><td>7</td><td>Not used</td></tr><tr><td>8</td><td>Flip either way to reset the high score</td></tr></table>
<p class="note">Positions at power-up are ignored. Only a flip while the machine is on counts.</p></div>
<div class="card"><b>Wi-Fi</b> <span id="wifiInfo" class="note"></span>
<div class="setrow"><label for="wp1">New password</label><input type="password" id="wp1" autocomplete="new-password"></div>
<div class="setrow"><label for="wp2">Again</label><input type="password" id="wp2" autocomplete="new-password"></div>
<div class="setrow"><label class="showpw"><input type="checkbox" data-pw="wp1,wp2"> Show password</label></div>
<div class="row" style="margin-top:8px"><button class="primary" id="wpSet">Change password</button><button class="danger" id="wpOpen">Remove the password</button></div>
<p class="note">The Wi-Fi restarts with the new setting; reconnect your phone. Turn the Wi-Fi off with SW4-6. Forgot the password? Hold the board's TEST button for 10 seconds.</p></div>
<div class="card"><b>Home Wi-Fi</b> <span id="homeInfo" class="note"></span>
<div class="setrow"><label for="hSsid">Network name</label><input type="text" id="hSsid" autocapitalize="off"><button id="hScan">Search</button></div>
<div class="setrow" id="hListRow" style="display:none"><label for="hList">Networks found</label><select id="hList"></select></div>
<div class="setrow"><label for="hPw">Password</label><input type="password" id="hPw"></div>
<div class="setrow"><label class="showpw"><input type="checkbox" data-pw="hPw"> Show password</label></div>
<div class="row" style="margin-top:8px"><button id="hSave">Join</button><button id="hOff">Don't use home Wi-Fi</button></div>
<p class="note">Optional. The machine's own Wi-Fi stays on as well; on your home network the page is at <span class="host"></span>.</p></div>
<div class="card"><div class="row"><b>Messages</b><button id="clearMsg">Clear</button></div><div class="log" id="msgLog"></div></div>
</section>
<section id="modes">
<div class="card"><b>Game mode</b> <span id="modeInfo" class="note"></span>
<div id="modeList"></div>
<p class="note">A new mode works straight away (even mid-game) and is saved on the board.</p></div>
<div class="card"><b>Sound</b>
<div class="setrow"><label for="mMaster">Overall volume</label><input type="range" id="mMaster" min="0" max="100" value="100"><span class="volctl"><button class="step" data-for="mMaster" data-d="-1" aria-label="Overall volume down">&#9660;</button><span id="mMasterVal" class="volval">100 %</span><button class="step" data-for="mMaster" data-d="1" aria-label="Overall volume up">&#9650;</button></span></div>
<div class="setrow"><label for="mVol">Music volume</label><input type="range" id="mVol" min="0" max="100" value="67"><span class="volctl"><button class="step" data-for="mVol" data-d="-1" aria-label="Music volume down">&#9660;</button><span id="mVolVal" class="volval">67 %</span><button class="step" data-for="mVol" data-d="1" aria-label="Music volume up">&#9650;</button></span></div>
<div class="setrow"><label for="sLvl">Original sounds</label><input type="range" id="sLvl" min="0" max="100" value="100"><span class="volctl"><button class="step" data-for="sLvl" data-d="-1" aria-label="Original sounds down">&#9660;</button><span id="sLvlVal" class="volval">100 %</span><button class="step" data-for="sLvl" data-d="1" aria-label="Original sounds up">&#9650;</button></span></div>
<div class="setrow"><label for="aRep">Attract track</label><select id="aRep"><option value="0">At power-up only</option><option value="5">Every 5 min</option><option value="10">Every 10 min</option><option value="15">Every 15 min</option><option value="30">Every 30 min</option><option value="60">Every 60 min</option><option value="255">Loop all the time</option></select></div>
<p class="note">The original sounds level only applies in the music modes; Original always plays them at 100 %.</p></div>
<div class="card"><b>Tracks</b> <span id="cardInfo" class="note"></span>
<p class="note">Tap a track to hear it (not during a game). Playing: <span id="nowPlaying">-</span></p>
<div class="grid" id="trackGrid"></div>
<div class="row" style="margin-top:8px"><button id="stopMusic">Stop</button></div></div>
<div class="card"><b>microSD card</b>
<p class="note">FAT32. Mode 1 uses folder <code>01</code>; names are three digits, WAV (16-bit, 44.1 or 22.05 kHz):</p>
<p class="note"><code>/01/001.wav</code> attract &middot; <code>002</code>-<code>006</code> game songs 1-5 (they play in order and roll round; missing ones are skipped) &middot; <code>007</code> game over &middot; <code>010</code>-<code>019</code> effects, as in the track list above. Effects play over the song.</p></div>
</section>
<section id="leds">
<div id="ledCards"></div>
<div class="card"><b>Wiring</b>
<p class="note">The LED ports (J8-J11, LED1-LED4) are pin 1 = +5 V, pin 2 = data, pin 3 = GND, marked G D +5V on the board. Many strips use a different order, so check yours before plugging it in. LED power comes only from a separate 5 V supply on J12, never from the machine's supply; each port has a 2 A fuse. For a long strip, also feed 5 V and GND straight into the strip, and fit a 1000 &micro;F capacitor at its start.</p></div>
</section>
<section id="audit">
<div class="card"><div class="row"><b>Audits</b><button id="auditRefresh">Refresh</button><span id="auditInfo" class="note"></span></div>
<table id="auditTable"></table>
<p class="note">Self-test steps 5-19 show the same numbers.</p></div>
<div class="card"><b>Reset</b>
<p class="note">These can't be undone. Clearing needs test mode.</p>
<div class="row"><button id="rstHS" class="danger">Reset high score</button><button id="rstAud" class="danger">Clear audits</button><button id="rstMem" class="danger">Clear game memory</button></div>
<p id="rstInfo" class="note"></p>
<p class="note"><b>Game memory</b> is credits, audits, high score and replay levels; they go back to the defaults. Settings, music and LEDs are kept.</p></div>
</section>
<section id="upd">
<div class="card"><b>Firmware</b> <span id="fwInfo" class="note"></span>
<p class="note">Arduino IDE: Sketch &gt; Export Compiled Binary, then pick <i>Superman_S3MPU.ino.bin</i>. Only from attract mode. The coils are switched off during the update and the board restarts afterwards.</p>
<div class="row"><input type="file" id="fwFile" accept=".bin"><button id="fwGo" class="primary">Update</button></div>
<progress id="fwBar" max="100" value="0" hidden></progress><p id="fwMsg" class="note"></p></div>
</section>
</main>
<footer>LMW Pinball</footer>
<script>
)HTML" PAGE_NAMES R"HTML(const $=id=>document.getElementById(id);
const APP=window.PinballRemote||null;
let info={},mode='?',inTest=false,lamps=0n,sw=0n,flags=0,seq=null,walkTimer=null,walkLamp=0,setupShown=false;
function bit(v,n){return (v>>BigInt(n))&1n}
function toast(t){$('status').textContent=t}
async function getJson(url,opt){const r=await fetch(url,opt);const j=await r.json();if(j.setup)showSetup();return j}
async function cmd(c){try{const j=await getJson('/api/cmd?c='+encodeURIComponent(c));if(j.reply!=='OK'&&!j.setup)toast(c+': '+j.reply);return j.reply}catch(e){toast('No connection');return 'ERR'}}
async function cmdReply(c){try{return (await getJson('/api/cmd?c='+encodeURIComponent(c))).reply}catch(e){return 'ERR'}}
async function postForm(url,data){const b=new URLSearchParams(data);return getJson(url,{method:'POST',body:b})}
function addLog(id,t){const l=$(id);l.textContent=new Date().toLocaleTimeString()+'  '+t+'\n'+l.textContent}
// ---- info / setup ----
async function loadInfo(){try{info=await getJson('/api/info')}catch(e){return}
 document.querySelectorAll('.ssid').forEach(e=>e.textContent=info.ssid);document.querySelectorAll('.host').forEach(e=>e.textContent='http://'+info.host);
 $('wifiInfo').textContent='- '+info.ssid+(info.open?' (open, no password)':' (password set)');
 $('homeInfo').textContent=info.home?'- '+info.home+(info.homeOk?' connected, '+info.homeIp:' not connected'):'- not used';
 $('fwInfo').textContent='- '+info.version;
 if(info.setup)showSetup();else hideSetup()}
function showSetup(){if(setupShown)return;setupShown=true;$('setup').style.display='block'}
function hideSetup(){setupShown=false;$('setup').style.display='none'}
function wifiDone(pw,open){const msg='Saved. The Wi-Fi restarts now: reconnect to '+info.ssid+(open?' (no password)':' with your new password')+', then reload this page.';
 if(APP){try{APP.wifiChanged(info.ssid,pw||'',!!open)}catch(e){}}return msg}
async function setPassword(a,b,out){const p1=$(a).value,p2=$(b).value;
 if(p1!==p2){$(out).textContent='The two passwords are different';return}
 if(p1.length<8||p1.length>63){$(out).textContent='Use 8 to 63 characters';return}
 $(out).textContent='Saving...';try{const j=await postForm('/api/wifi',{mode:'password',pw:p1});$(out).textContent=j.ok?wifiDone(p1,false):'Failed: '+j.message}catch(e){$(out).textContent='No connection'}}
async function setOpen(out){$(out).textContent='Saving...';try{const j=await postForm('/api/wifi',{mode:'open',accept:'1'});$(out).textContent=j.ok?wifiDone('',true):'Failed: '+j.message}catch(e){$(out).textContent='No connection'}}
$('suPass').onclick=()=>setPassword('su1','su2','suInfo');
document.querySelectorAll('input[data-pw]').forEach(c=>c.onchange=()=>c.dataset.pw.split(',').forEach(id=>$(id).type=c.checked?'text':'password'));
$('suAccept').onchange=()=>$('suOpen').disabled=!$('suAccept').checked;
$('suOpen').onclick=()=>setOpen('suInfo');
$('wpSet').onclick=()=>setPassword('wp1','wp2','wifiInfo');
$('wpOpen').onclick=()=>{if(confirm('Remove the Wi-Fi password? Anyone within range will be able to join '+info.ssid+' and control the machine, including firing coils. You accept these risks.'))setOpen('wifiInfo')};
// home Wi-Fi: search for networks, pick one to fill in the name
const bars=r=>r>=-55?'\u2582\u2584\u2586\u2588':r>=-67?'\u2582\u2584\u2586':r>=-78?'\u2582\u2584':'\u2582';
$('hScan').onclick=async()=>{const b=$('hScan');b.disabled=true;b.textContent='Searching...';
 try{let j=await getJson('/api/scan?start=1');for(let i=0;j.busy&&i<30;i++){await new Promise(r=>setTimeout(r,700));j=await getJson('/api/scan')}
  const nets=j.nets||[],l=$('hList');l.innerHTML='';
  const o0=document.createElement('option');o0.value='';o0.textContent=nets.length?'Pick one ('+nets.length+' found)':'None found';l.appendChild(o0);
  nets.forEach(n=>{const o=document.createElement('option');o.value=n.ssid;o.textContent=bars(n.rssi)+'  '+n.ssid+(n.open?'  (open)':'');l.appendChild(o)});
  $('hListRow').style.display='';if(nets.length)l.focus()}
 catch(e){toast('Search failed')}
 b.disabled=false;b.textContent='Search'};
$('hList').onchange=()=>{if($('hList').value){$('hSsid').value=$('hList').value;$('hPw').value='';$('hPw').focus()}};
$('hSave').onclick=async()=>{try{const j=await postForm('/api/wifi',{mode:'home',ssid:$('hSsid').value,pw:$('hPw').value});$('homeInfo').textContent='- '+j.message;setTimeout(loadInfo,15000)}catch(e){$('homeInfo').textContent='- no connection'}};
$('hOff').onclick=async()=>{try{const j=await postForm('/api/wifi',{mode:'home',ssid:'',pw:''});$('homeInfo').textContent='- '+j.message}catch(e){}};
// ---- grids ----
function build(){
 const g=$('swGrid');for(let n=0;n<64;n++){if(!SW[n])continue;const d=document.createElement('div');d.className='cell sw';d.id='sw'+n;d.innerHTML='<b>S'+n+'</b>'+SW[n];g.appendChild(d)}
 const c=$('coilGrid');for(const n in COIL){const b=document.createElement('button');b.className='cell';b.innerHTML='<b>K'+n+'</b>'+COIL[n];b.onclick=()=>cmd('COIL '+n+' '+$('pulse').value);c.appendChild(b)}
 const l=$('lampGrid');for(let n=0;n<64;n++){const b=document.createElement('button');b.className='cell lamp';b.id='l'+n;b.innerHTML='<b>DS'+n+'</b>'+(LAMP[n]||'(unused)');b.onclick=()=>{stopWalk();cmd('LAMP '+n+' '+(bit(lamps,n)?0:1))};l.appendChild(b)}
}
function stopWalk(){if(walkTimer){clearInterval(walkTimer);walkTimer=null;$('walkBtn').textContent='Walk';$('walkInfo').textContent=''}}
$('walkBtn').onclick=async()=>{if(walkTimer){stopWalk();return}await cmd('LAMPS 0');walkLamp=0;$('walkBtn').textContent='Stop walk';
 const step=async()=>{await cmd('LAMP '+((walkLamp+63)%64)+' 0');await cmd('LAMP '+walkLamp+' 1');$('walkInfo').textContent='DS'+walkLamp+' '+(LAMP[walkLamp]||'');walkLamp=(walkLamp+1)%64};
 step();walkTimer=setInterval(step,+$('walkMs').value)};
$('allOn').onclick=()=>{stopWalk();cmd('LAMPS 1')};$('allOff').onclick=()=>{stopWalk();cmd('LAMPS 0')};
$('pulse').oninput=()=>$('pulseVal').textContent=$('pulse').value+' ms';
$('flipBtn').onclick=()=>cmd('FLIP '+((flags&1)?0:1));$('lockBtn').onclick=()=>cmd('LOCKOUT '+((flags&2)?0:1));
$('testBtn').onclick=()=>{stopWalk();stopDisp();cmd('TEST '+(inTest?0:1))};
$('clearLog').onclick=()=>$('log').textContent='';$('clearMsg').onclick=()=>$('msgLog').textContent='';
// ---- displays ----
const DISPNAME={1:'Player 1',2:'Player 2',3:'Player 3',4:'Player 4',5:'Credits / ball-match',6:'Row 6 (spare on )HTML" GAME_NAME R"HTML()'};
let dispTimer=null,dispStep=0;
function stopDisp(){if(dispTimer){clearInterval(dispTimer);dispTimer=null;$('dispInfo').textContent='';
 document.querySelectorAll('.cyc').forEach(b=>b.textContent='Cycle');$('dispCycle').textContent='Cycle 0-9 on all'}}
function dispText(v){v=v.replace(/[^0-9 ]/g,'').slice(-6);return v.padStart(6,' ').replace(/ /g,'-')}
function buildDisp(){const box=$('dispRows');for(let r=1;r<=6;r++){const d=document.createElement('div');d.className='disprow';
 d.innerHTML='<label>'+r+' &middot; '+DISPNAME[r]+'</label><input id="dt'+r+'" maxlength="6" inputmode="numeric" placeholder="123456"><button class="dsh">Show</button><button class="cyc">Cycle</button>';
 box.appendChild(d);const inp=d.querySelector('input');
 const show=()=>{stopDisp();cmd('DISP '+r+' '+dispText(inp.value))};
 d.querySelector('.dsh').onclick=show;inp.onkeydown=e=>{if(e.key==='Enter')show()};
 d.querySelector('.cyc').onclick=e=>{const b=e.target;if(dispTimer){stopDisp();return}dispStep=0;b.textContent='Stop';
  const step=()=>{const n=dispStep%11;const t=n<10?String(n).repeat(6):'------';cmd('DISP '+r+' '+t);$('dispInfo').textContent='Display '+r+': '+(n<10?t:'blank');dispStep++};
  step();dispTimer=setInterval(step,700)}}}
$('dispCycle').onclick=()=>{if(dispTimer){stopDisp();return}dispStep=0;$('dispCycle').textContent='Stop cycling';
 const step=()=>{const n=dispStep%11;cmd('DISPALL '+(n<10?n:'-'));$('dispInfo').textContent=n<10?'All digits '+n:'All blank';dispStep++};
 step();dispTimer=setInterval(step,700)};
$('disp8').onclick=()=>{stopDisp();cmd('DISPALL 8')};$('dispClear').onclick=()=>{stopDisp();cmd('DISPALL -')};
// ---- game settings ----
function showSettings(r){const p=(r||'').trim().split(/\s+/);if(p[0]!=='SETTINGS'){$('gameInfo').textContent=r?'- '+r:'';return}$('gameInfo').textContent='';
 for(let i=1;i+1<p.length;i+=2){const e=$('g'+p[i]);if(e&&document.activeElement!==e)e.value=p[i+1];if(p[i]==='BRIGHT')$('brightVal').textContent=p[i+1]}}
async function loadSettings(){showSettings(await cmdReply('SETTINGS'))}
document.querySelectorAll('.coins').forEach(e=>{e.add(new Option('2 coins, 1 credit','2/1'));for(let n=1;n<16;n++)e.add(new Option('1 coin, '+n+(n>1?' credits':' credit'),'1/'+n))});
document.querySelectorAll('[data-k]').forEach(e=>{e.addEventListener('change',async()=>showSettings(await cmdReply('SET '+e.dataset.k+' '+e.value)));
 if(e.type==='range')e.addEventListener('input',()=>$('brightVal').textContent=e.value)});
// ---- modes / music ----
const MODES=[{n:0,name:'Original',d:'The game as it left the factory. No music.'},
 {n:1,name:'Mode 1 - Music',d:'Attract track, up to 5 game songs that roll one into the next, a game-over track, and effects for the big moments.'},
 {n:2,name:'Mode 2',d:'Not set up yet'},{n:3,name:'Mode 3',d:'Not set up yet'}];
const TRACKS={1:'Attract',2:'Game song 1',3:'Game song 2',4:'Game song 3',5:'Game song 4',6:'Game song 5',7:'Game over',
 10:'Game start',11:')HTML" PAGE_EVENT_11 R"HTML(',12:'Extra ball',13:'Special',14:'Replay',15:'New high score',16:'Tilt',17:')HTML" PAGE_EVENT_17 R"HTML(',18:'Shoot again',19:'Match'};
const PLAYING={N:'nothing',A:'attract',S:'game song',E:'effect',G:'game over',P:'test'};
let musicTimer=null,curMode=-1;
const p3=n=>String(n).padStart(3,'0'),p2=n=>String(n).padStart(2,'0');
function buildModes(){const box=$('modeList');MODES.forEach(m=>{const b=document.createElement('button');b.className='modebtn';b.id='mode'+m.n;
  b.innerHTML='<b>'+m.name+'</b><span class="note">'+m.d+'</span>';b.onclick=async()=>{if(m.n===curMode)return;await cmd('MODE '+m.n);musicStatus()};box.appendChild(b)});
 const g=$('trackGrid');for(const n in TRACKS){const b=document.createElement('button');b.className='cell';b.innerHTML='<b>'+p3(n)+'</b>'+TRACKS[n];
  b.onclick=async()=>{await cmd('PLAY '+n+' '+(curMode>0?curMode:1));setTimeout(musicStatus,600)};g.appendChild(b)}}
async function musicStatus(){const r=await cmdReply('MUSIC');
 if(!r.startsWith('MUSIC ')){$('modeInfo').textContent=r==='ERR'?'No connection':r;return}
 const v=r.split(' ').slice(1),md=+v[0],modes=+v[1],vol=+v[2],lvl=+v[3],rep=v[4],card=+v[5],files=+v[6],pl=v[7],fo=+v[8],fi=+v[9],err=+v[10],mp3=+(v[11]||0);
 curMode=md;$('modeInfo').textContent='';
 MODES.forEach(m=>{const b=$('mode'+m.n);b.classList.toggle('sel',m.n===md);b.disabled=m.n>=modes});
 if(v.length>12)volSet('mMaster',+v[12]);
 volSet('mVol',vol);volSet('sLvl',lvl);
 if(document.activeElement!==$('aRep'))$('aRep').value=rep;
 $('cardInfo').textContent=card===2?'- card OK, '+files+' WAV file'+(files===1?'':'s')+(mp3&&!files?', '+mp3+' MP3 (not playable: convert them with the SD card converter)':'')+(err===6?' (last track not found)':''):'- no microSD card';
 $('nowPlaying').textContent=pl==='N'?'nothing':PLAYING[pl]+' /'+p2(fo)+'/'+p3(fi)+'.wav'+(TRACKS[fi]?' ('+TRACKS[fi]+')':'')}
// volume sliders: 0-100 %, the arrows step 1 %; a change is sent once the taps stop
const VOLS={mMaster:'MASTERVOL',mVol:'MUSICVOL',sLvl:'SOUNDLEVEL'},volHold={},volTimer={};
function volShow(id){$(id+'Val').textContent=$(id).value+' %'}
function volSend(id){volHold[id]=Date.now()+3000;clearTimeout(volTimer[id]);volTimer[id]=setTimeout(()=>cmd(VOLS[id]+' '+$(id).value),300)}
function volSet(id,val){if(document.activeElement===$(id)||(volHold[id]||0)>Date.now())return;$(id).value=val;volShow(id)}
for(const id in VOLS){$(id).oninput=()=>{volHold[id]=Date.now()+3000;volShow(id)};$(id).onchange=()=>volSend(id)}
document.querySelectorAll('button.step').forEach(b=>b.onclick=()=>{const id=b.dataset.for,s=$(id);s.value=Math.max(0,Math.min(100,+s.value+ +b.dataset.d));volShow(id);volSend(id)});
$('aRep').onchange=()=>cmd('ATTRACTREPEAT '+$('aRep').value);
$('stopMusic').onclick=async()=>{await cmd('STOPMUSIC');musicStatus()};
function musicPolling(on){if(musicTimer){clearInterval(musicTimer);musicTimer=null}if(on){musicStatus();musicTimer=setInterval(musicStatus,1500)}}
// ---- LEDs (4 ports) ----
const LEDMODES=['Off','Solid colour','Follow the game','Lamp mirror','Test pattern'];
function buildLeds(){const box=$('ledCards');for(let p=1;p<=4;p++){const d=document.createElement('div');d.className='card';
 d.innerHTML='<b>LED'+p+'</b> <span class="note" id="li'+p+'"></span>'+
 '<div class="setrow"><label>Show</label><select id="lm'+p+'">'+LEDMODES.map((m,i)=>'<option value="'+i+'">'+m+'</option>').join('')+'</select></div>'+
 '<div class="setrow"><label>LEDs</label><input type="number" id="lc'+p+'" min="0" max="300" style="width:6em"></div>'+
 '<div class="setrow"><label>Brightness</label><input type="range" id="lb'+p+'" min="0" max="255"><span id="lbv'+p+'"></span></div>'+
 '<div class="setrow"><label>Colour</label><input type="color" id="lk'+p+'"></div>';box.appendChild(d);
 const set=async(c,v)=>{const r=await cmdReply(c+' '+v+' '+p);if(r!=='OK')$('li'+p).textContent='- '+r;ledLoad(p)};
 $('lm'+p).onchange=()=>set('LEDMODE',$('lm'+p).value);$('lc'+p).onchange=()=>set('LEDCOUNT',$('lc'+p).value);
 $('lb'+p).oninput=()=>$('lbv'+p).textContent=$('lb'+p).value;$('lb'+p).onchange=()=>set('LEDBRIGHT',$('lb'+p).value);
 $('lk'+p).onchange=()=>set('LEDCOLOR',$('lk'+p).value.replace('#',''))}}
async function ledLoad(p){const r=await cmdReply('LEDS '+p);const v=r.split(' ');if(v[0]!=='LEDS'){$('li'+p).textContent='- '+r;return}
 $('li'+p).textContent='';if(document.activeElement!==$('lm'+p))$('lm'+p).value=v[2];if(document.activeElement!==$('lc'+p))$('lc'+p).value=v[1];
 if(document.activeElement!==$('lb'+p)){$('lb'+p).value=v[3];$('lbv'+p).textContent=v[3]}$('lk'+p).value='#'+v[4].toLowerCase()}
// ---- audits ----
const AUDIT=['Credits','Left chute coins','Right chute coins','Total plays','Total replays','Game time (minutes)','Specials awarded','Extra balls awarded','Tilts','High score beaten','High score to date','Replay level 1','Replay level 2','Replay level 3'];
async function loadAudits(){$('auditInfo').textContent='Reading...';
 try{const j=await getJson('/api/audits');if(!j.ok){$('auditInfo').textContent=j.reply||'No reply';return}
  const v=j.values,rows=[];AUDIT.forEach((n,i)=>{rows.push([n,v[i]]);if(i===2)rows.push(['Total coins',v[1]+v[2]])});
  rows.push(['Replays per play',v[3]?(100*v[4]/v[3]).toFixed(1)+' %':'-']);
  $('auditTable').innerHTML=rows.map(r=>'<tr><td>'+r[0]+'</td><td class="v">'+(typeof r[1]==='number'?r[1].toLocaleString():r[1])+'</td></tr>').join('');
  $('auditInfo').textContent='Updated '+new Date().toLocaleTimeString()}
 catch(e){$('auditInfo').textContent='No connection'}}
$('auditRefresh').onclick=loadAudits;
async function resetAction(command,question,done){if(!confirm(question))return;$('rstInfo').textContent='Working...';
 const r=await cmd(command);$('rstInfo').textContent=r==='OK'?done:'Failed: '+r;loadAudits()}
$('rstHS').onclick=()=>resetAction('RESETHS','Reset the high score to date to 0?','High score reset');
$('rstAud').onclick=()=>resetAction('CLEARAUDITS','Clear all audit counters (coins, plays, replays, ...)? Credits, replay levels and the high score are kept.','Audits cleared');
$('rstMem').onclick=()=>resetAction('CLEARSETTINGS','Clear the game memory: credits, audits, high score and replay levels go back to the defaults?','Game memory cleared');
$('mpfBtn').onclick=async()=>{const on=mode!=='M';if(!confirm(on?'Restart in MPF mode? The built-in game is off until you switch back here.':'Restart into the built-in game? MPF loses the machine.'))return;
 const r=await cmd('MPF '+(on?1:0));$('mpfInfo').textContent=r==='OK'?'Restarting; reconnect to the Wi-Fi if needed':'Failed: '+r};
// ---- firmware update ----
$('fwGo').onclick=()=>{const f=$('fwFile').files[0];if(!f){$('fwMsg').textContent='Pick a .bin file first';return}
 if(!confirm('Update the firmware with '+f.name+'? The coils switch off and the board restarts.'))return;
 const fd=new FormData();fd.append('fw',f,f.name);const x=new XMLHttpRequest();
 $('fwBar').hidden=false;x.upload.onprogress=e=>{if(e.lengthComputable)$('fwBar').value=100*e.loaded/e.total};
 x.onload=()=>{let j={};try{j=JSON.parse(x.responseText)}catch(e){}$('fwMsg').textContent=j.ok?'Done - the board is restarting; reconnect to its Wi-Fi if needed':'Failed: '+(j.message||x.status)};
 x.onerror=()=>$('fwMsg').textContent='Upload failed';x.open('POST','/update');x.send(fd);$('fwMsg').textContent='Uploading...'};
// ---- tabs and polling ----
document.querySelectorAll('nav button').forEach(b=>b.onclick=()=>{document.querySelectorAll('nav button,section').forEach(x=>x.classList.remove('sel'));b.classList.add('sel');const t=b.dataset.tab;$(t).classList.add('sel');
 if(t==='audit')loadAudits();if(t==='leds')for(let p=1;p<=4;p++)ledLoad(p);if(t==='set'){loadSettings();loadInfo()}musicPolling(t==='modes')});
const NAMES={M:'MPF mode',A:'Attract',G:'Game in progress',T:'Self test',R:'Test mode',B:'Bench test'};
async function poll(){
 try{const j=await getJson('/api/state'+(seq===null?'':'?since='+seq));
  if(j.setup){setTimeout(poll,2000);return}
  if(!j.link){toast('No reply from the game: '+(j.reply||''))}
  else{mode=j.mode;inTest=mode==='R'||mode==='B';lamps=BigInt('0x'+j.lamps);sw=BigInt('0x'+j.switches);flags=j.flags;
   toast((NAMES[mode]||mode)+(inTest||mode==='M'?'':' - press Start test mode to use the test tabs')+((flags&4)?'':' - coils disarmed'));
   $('testBtn').textContent=mode==='B'?'Bench mode':inTest?'Stop test mode':'Start test mode';$('testBtn').className=inTest?'danger':'primary';$('testBtn').disabled=(mode==='G'||mode==='B'||mode==='M');$('mpfBtn').textContent=mode==='M'?'Back to the built-in game':'Switch to MPF mode';$('mpfBtn').disabled=mode==='G'||mode==='B';
   document.querySelectorAll('#coilGrid button,#flipBtn,#lockBtn,#allOn,#allOff,#walkBtn,#lampGrid button,#disp button,#dispRows input,#rstAud,#rstMem').forEach(b=>b.disabled=!inTest);
   if(!inTest){stopWalk();stopDisp()}
   for(let n=0;n<64;n++){const l=$('l'+n);if(l)l.classList.toggle('on',!!bit(lamps,n));const s=$('sw'+n);if(s)s.classList.toggle('closed',!!bit(sw,n))}
   $('flipBtn').textContent='Flipper relay: '+((flags&1)?'ON':'off');$('lockBtn').textContent='Coin lockout coil: '+((flags&2)?'ON':'off')}
  for(const e of j.events){addLog('log','S'+e.sw+'  '+(SW[e.sw]||''));const s=$('sw'+e.sw);if(s){s.classList.add('flash');setTimeout(()=>s.classList.remove('flash'),600)}}
  for(const t of j.log){addLog('msgLog',t);if(t.startsWith('SW4 '))loadSettings()}
  seq=j.seq}
 catch(e){toast('No connection to the board')}
 setTimeout(poll,300)}
build();buildDisp();buildModes();buildLeds();loadInfo().then(()=>{loadSettings();poll()});
</script></body></html>)HTML";
