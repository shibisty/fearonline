![Screenshot](assets/images/logo.jpg)

# F.E.A.R. Online — Reverse Engineering Notes
## Status: Single-player mode works.

Notes on analyzing authentication and client startup for F.E.A.R. Online
(Steam release, published by Aeria Games) for the purpose of standing up
a private server.

- **Steam App ID:** 223650 (only available via direct link)
- Install: `Win+R` → `steam://install/223650/` (includes DLC)

[![Screenshot](_examples/image_4.png)](https://youtu.be/ICbHgZF7kco)

---

## Tools

| Tool | Purpose |
|---|---|
| [**DebugView**](https://learn.microsoft.com/ru-ru/sysinternals/downloads/debugview) | New ZNetwork.dll debug |
| [**Wireshark**](https://www.wireshark.org/) | Deeper inspection of outgoing requests |
| [**Ghidra**](https://github.com/NationalSecurityAgency/ghidra/releases) | String search, disassembly, and decompilation of functions |
| [**x32dbg**](https://x64dbg.com/) | Step-by-step debugging, breakpoints, call stack, memory values, DLL load log and function call tracing |
| **Python** | Log Server and Launcher |

---

## New Launcher (In progress)

![Screenshot](_examples/image_1.png)


![Screenshot](_examples/image_2.png)

| Login: Player |
| Password: 1234567890 |

![Screenshot](_examples/image_3.png)

### GameClient.dll Global Variables

The patcher modifies the following global variables in `GameClient.dll`:

| Variable | Offset | Description |
|----------|--------|-------------|
| `g_bMonolithMultiplayerFinalBuild` | 0x248A4 | Final build flag |
| `g_bMonolithMultiplayerIsRanked` | 0x23FFC | Ranked match flag |
| `g_nMonolithMenuNumUsers` | 0x2264C | Number of users |
| `g_nMonolithMenuUserMyIndex` | 0x227CC | Current user index |
| `g_nMonolithMultiplayerMyServerState` | 0x2BA38 | Server connection state |
| `g_nMonolithMultiplayerMyLevel` | 0x258F8 | Player level |
| `g_nMonolithMultiplayerMyUserGrade` | 0x25928 | Player grade |
| `g_nMonolithMultiplayerHangarMyPoint` | 0x2A57C | In-game currency |
| `g_nMonolithMultiplayerHangarMyCash` | 0x2A5B0 | Cash currency |
| `g_bMonolithMultiplayerClearTutorial` | 0x2BA6C | Tutorial completion flag |
| `g_nMonolithMultiplayerLoginWin_PVP` | 0x24F4C | PVP wins |
| `g_nMonolithMultiplayerLoginDraw_PVP` | 0x24F80 | PVP draws |
| `g_nMonolithMultiplayerLoginLose_PVP` | 0x24FB4 | PVP losses |
| `g_nMonolithMultiplayerLoginWin_PVE` | 0x24FE8 | PVE wins |
| `g_nMonolithMultiplayerLoginLose_PVE` | 0x2501C | PVE losses |
| `g_nMonolithSystemLayerPlatform` | 0x3892C | Platform type (PC) |
| `g_nMonolithGlobalLanguage` | 0x2108C | Language (English) |
| `g_bMonolithGlobalIsCollectorsEdition` | 0x21050 | Collectors edition flag |

---

## Registry

The engine reads/writes a registry key:

```
HKEY_CURRENT_USER\SOFTWARE\FOO Productions\F.E.A.R. Online\1.00.0000
Value: USERID
```

This is used to build a local path like
`%LOCALAPPDATA%\InPlay Interactive\<USERID>\` for **local save/user
data** — not a network authentication mechanism. This value has not
appeared locally yet, presumably because the OAuth flow is currently
breaking before `Launcher.exe` gets a chance to write it.

---

## Engine.exe

- Loads **GameClient.dll** — this is where command-line arguments are
  validated, and where traces of Steam authentication live.
- **Argument syntax is `+key value`** (not `-key=value`).

### Confirmed working command line

The following full parameter set was reconstructed from the command-line
builder inside `Launcher.exe` (`FUN_0048f700`) and confirmed to work by
direct test: the game launches and reaches an actual TCP connection
attempt to `LoginServerIP:LoginServerPort` (i.e. it passes every
command-line validation check inside `GameClient.dll`).

```
"C:\Program Files (x86)\Steam\steamapps\common\FEAR Online\FEAR_Online\Engine.exe" +PB IN +UIPB none +BANNER 0 +UID test123 +LauncherID 1 +windowed 1 +Lan en +LoginServerIP 127.0.0.1 +LoginServerPort 30003
```

| Parameter | Meaning / notes |
|---|---|
| `PB` | Likely a region/publisher code. Confirmed working value: `IN`. Other known values: `AE`, `NO`, `WI`. |
| `UIPB` | Unclear purpose. Tested with `none`; corresponds to a config field that was empty (`UIPB=""`) in the original launcher config. |
| `BANNER` | Unclear purpose. Hardcoded to `1` inside `Launcher.exe`. |
| `UID` | Likely the user's unique account ID. Passed into the command-line builder from an external parameter (`param_2`) — presumably comes from the server response after successful authentication. Tested with an arbitrary placeholder value. |
| `LauncherID` | Unclear purpose. Built via `wsprintfW` from an internal numeric field in `Launcher.exe`. |
| `windowed` | Windowed mode, `1`/`0`. |
| `Lan` | Localization/language code. Set to `en`. |
| `LoginServerIP` | Login server IP address. |
| `LoginServerPort` | Login server port. Default/tested value: `30003`. |

### Parameter validation order at startup

1. `+PB` is checked first.
   - If the key is **missing entirely** → dialog **"Please Excute 'Launch FEAROnline.exe'"** → `PostQuitMessage`.
   - If the key is **present but its value fails a later check** → dialog **"Wrong Argument!"**.
2. The value `IN` **passes** the initial string comparison, but a
   **region-specific validator function** is then called, which can
   still reject it → "Wrong Argument!" again.

### Findings from decompiled functions (GameClient.dll, via Ghidra)

- **Dialog dispatch function** — the routine that ultimately shows both
  "Please Excute..." and "Wrong Argument!" reads the `PB` value and
  compares it against four known codes: `"IN"`, `"AE"`, `"NO"`, `"WI"`.
  Each code has its own dedicated validator function; only if that
  validator succeeds does startup continue past this stage.
- **Region "AE" validator** — after matching `"AE"`, this function checks
  an `"OnSteam"` flag and, if true, reads a `"SteamID"` parameter (via
  the exact same command-line getter used for `PB`), then compares it
  against something via a separate helper. If this comparison fails, the
  user sees "Please Execute Steam client and steam login" and the
  process quits. This strongly suggests `SteamID` is also expected to be
  supplied as a command-line parameter by the launcher (not yet
  confirmed experimentally).
- **LoginServerIP / LoginServerPort reader** — reads both parameters
  through the same getter mechanism, with explicit debug logging calls
  (`"Program Run Command Argu - Not Exist LoginServerIP"`,
  `"...Invalid Info LoginServerPort"`, etc.). It's unclear yet whether
  this logging goes to a file (`enginemsg.txt`, seen in the strings
  dump) or only to `OutputDebugString`; no such log file has been found
  locally yet.
- **CSV server-list parser** — looks for either a built-in archive
  resource named `c3.Arch01` or, as a fallback, a file at
  `./CSV/EtcInfo.csv` with columns: `Index, GameServerIP,
  GameServerPort, Language, EventKey, AcceptChannel`. This file is
  currently missing from the install and will be needed once the
  authentication/login-server stage is resolved. Exact delimiter/row
  format not yet confirmed.
- **Local user-data path builder** — combines `%LOCALAPPDATA%\InPlay
  Interactive\` with the `USERID` registry value (see above) to build a
  save-data folder path. Confirmed this is unrelated to network
  authentication.

---

## ZNetwork.dll

A separate DLL of interest — its exports contain every in-game player
action. These are likely hooked to in-game events elsewhere, in the
`.exe` or another DLL.

There are traces of ProudNet, but the SDK version is unknown.

---

## Engine.exe command-line syntax — trial results

Tested experimentally via x32dbg (breakpoint on the `call eax` inside
`GameClient.dll` that performs the parameter lookup, then inspecting the
`EAX` register after the call):

| Syntax tried | Result |
|---|---|
| `-PB=IN` | Not found (EAX = 0) |
| `-PB IN` | Not found (EAX = 0) |
| `-PB PB_NoOverride` | Not found (EAX = 0) |
| `PB IN` (no prefix) | Not found (EAX = 0) |
| **`+PB IN`** | **Found** (EAX ≠ 0), value `"IN"` matches the string in code |

**Conclusion: the correct syntax is `+key value`.**

With `+PB IN` alone, the "Please Excute..." dialog changed to **"Wrong
Argument!"**, confirming the key is found and the value `IN` is
recognized, but that in isolation the additional region-specific
validator was not satisfied.

**Update:** once the full parameter set reconstructed from
`Launcher.exe`'s command-line builder was used (see "Confirmed working
command line" above), the game launched successfully and reached a real
TCP connection attempt on `LoginServerIP:LoginServerPort`. The earlier
"Wrong Argument!" was therefore caused by missing parameters
(`UID`, `LauncherID`, `Lan`, etc.), not by an invalid `PB` value.

---

# New ZNetwork.dll

DLL injection method.
Install Visual Studio (the Community Edition is free) with the Desktop development with C++ workload. Make sure the x86 (Win32) target is installed—not just x64.
Open the "x86 Native Tools Command Prompt for VS 2022" (search for it in the Start menu). Be sure to use the x86 prompt, not x64 or x64_x86.

## Compile the DLL:

Open "x86 Native Tools Command Prompt for VS 2022"

```
cd C:\path\to\root\ZNetwork_new
build.bat
```

## Releases (GitHub Actions)

`.github/workflows/build-znetwork.yml` builds `ZNetwork.dll` on GitHub:

- every push to `main` (or pull request) that touches `NewZNetwork/` is built; the result is attached to the run under *Artifacts*;
- pushing a tag `v*` publishes a release with `FEAR-Online-ZNetwork-<tag>.zip`:

```
git tag v0.1.0
git push origin v0.1.0
```

- the workflow can also be started by hand (*Actions → Build ZNetwork.dll → Run workflow*); with a tag filled in it publishes a release too.

The archive holds `Game\ZNetwork.dll`. Unpack it into the game folder (the one with `Engine.exe`) and let it replace files.

# Bots

The replacement `ZNetwork.dll` can fill a room with bots. A bot is not a server-side dummy: it is a small **network client
running on its own thread inside the DLL**. It connects to the listen server over the engine's own UDP protocol
(`127.0.0.1:27889`), goes through the same handshake as a real client and from then on sends what a real client sends:
position, facing, animations, weapon changes, hit reports. The server and the other players cannot tell it from a human.

Sources (all in `NewZNetwork/`, included from `znetwork_proxy.cpp`):

| File | What it does |
|---|---|
| `fo_botnet.inc` | The bot's network client: handshake, keep-alive / ping echo, player updates, weapon, fire and reload messages, roster, `bots.ini` |
| `fo_bot.inc` | Game-thread side: follows every player object on the server (position, state, team), respawn, first-spawn hide, HUD switch |
| `fo_botclass.inc` | Classes: named loadouts (weapons, gear, perks) resolved against the shop catalogue; character pools per faction |
| `fo_nav.inc` | Navigation graph, built automatically from the map's collision geometry with the engine's ray casts; path search |
| `fo_ai.inc` | The brains: director, groups, senses, state machine, attack orders |
| `fo_anim.inc`, `fo_animweap.inc` | Animation tables read from the game's own model files; weapon → animation set; what every player holds |
| `tools/gen_animweap.mjs` | Regenerates `fo_animweap.inc` from `Loki.gamedb` + `Anim.gamedb` |

## What works

| Feature | State |
|---|---|
| Join the room as "Ready", fill both sides, names by the skin's gender with a `[BOT]` tag | works |
| Stay connected for the whole match (ping echo), respawn after a death | works |
| Class loadouts, weapon in the hands | works |
| Navigation: walk, drop off ledges, jump onto kerbs / crates (up to 104 units), crouch through low places | walk / drop work; jump 104 and crouch are new, checked only on the exported map geometry |
| Animations chosen by the bot (stand, run in 8 directions, walk, crouch, jump, fire, reload) | work on the first life; **lost after a respawn — open bug** |
| Decisions: director, groups, combat states (see the tree below) | works; groups and lanes are new |
| Attack: hit reports like a real client, bursts, reload | works (bots kill each other and the host); weapon pace / clip sizes are per weapon class, not read from the database |
| Match end by time with the result screen | works; the statistics on that screen are still empty |

## How a bot decides

Decisions are taken on the game thread (`fo_ai.inc`): the director every 1.5 s, every bot about 4 times a second.
Legs, head and body run every frame in between.

```
DIRECTOR (every 1.5 s, per side)
|
+-- Groups: bots are grouped as they spawn -> pair, loner, pair, loner ...
|     +-- a bot that dies leaves its group; back alive it joins a half-empty pair within 1200 units, else starts a new group
|     +-- pair: the first living member LEADS, the second FOLLOWS
|     L-- every group gets its own LANE: +1, -1, 0, +2, -2 ... (right / left of the straight line to the target)
|
L-- Target: one enemy per group = the nearest one, +1500 units of "cost" for every group already hunting it,
      -500 for the enemy the group hunts already (so groups spread over enemies and do not swap all the time)

BOT (4 times a second)
|
+-- 1. SENSES: which enemies do I see?
|     +-- within 4500 units AND (inside +-100 deg of where I look OR closer than 450 OR it is the enemy I already fight)
|     +-- AND a ray from my eyes to its chest hits nothing of the map
|     L-- several in view -> the nearest; the one I already fight counts 25 % nearer, my mate's enemy 20 % nearer
|
+-- 2. WHAT AM I DOING?  (top level)
|     +-- I see an enemy ............................................ -> COMBAT
|     +-- COMBAT, enemy out of sight
|     |     +-- it died ............................................. -> TRAVEL
|     |     +-- I am holding cover .................................. stay until the hold time is over, then -> SEARCH
|     |     +-- I am running to cover ............................... -> SEARCH after 9 s
|     |     L-- otherwise ........................................... -> SEARCH after 1.2 s without seeing it
|     +-- SEARCH: 12 s gone, or I arrived and looked around for 2 s . -> TRAVEL
|     L-- TRAVEL and my mate (within 2500) is fighting somebody ..... -> SEARCH at that enemy's position (come to help)
|
+-- 3a. COMBAT  (always facing the enemy)
|     |
|     +-- ATTACK: fire when the enemy is in view, I have turned to it (+-17 deg), my reaction time is over
|     |     (0.25 - 1.15 s, shorter with more skill) and it is not further than 1.6 x my weapon's range
|     |     L-- hit chance per shot = weapon class x skill x distance x 0.6 if I move x 0.75 if it runs x 1.15 if I crouch
|     |
|     +-- score = (my hp - its hp) / 100 + 0.3 x (mates within 900 + 1 - enemies in view)
|     |           + 0.2 if it is inside my weapon's range (else -0.1) - 0.25 if I am inside ITS weapon's range (else -0.125)
|     |
|     +-- my hp < 40 or score < -0.45 ... TAKE COVER: nearest cell (about 1000 units of walking) the enemy cannot see
|     |     +-- reached -> HOLD COVER: crouch 2.5 - 5 s
|     |     |     +-- the enemy sees me there -> move again (cover if hp < 40, else side steps)
|     |     |     L-- time over -> whatever the score says now
|     |     L-- no cover near -> RETREAT
|     +-- enemy closer than my weapon likes .. RETREAT: back away (facing it, 80 % speed); back against the wall -> STRAFE
|     +-- enemy further than my weapon reaches ADVANCE: walk at it, stop in the middle of my range
|     L-- otherwise .......................... STRAFE: side step to a cell with a view on it, short pause, again
|           L-- in a pair the two step to OPPOSITE sides of the line to the enemy
|     (a choice is kept for at least 1.2 s; nobody picks a cell where a team mate stands or is going to)
|
+-- 3b. SEARCH: walk to where the enemy was seen last, turn round slowly for 2 s
|
L-- 3c. TRAVEL
      +-- standing with walls in front, left and right (3 rays, 110 units) -> DEAD END: walk to the nearest open place
      +-- the way was blocked 3 times in a row ............................ -> the same
      +-- I FOLLOW my mate -> walk to it; stop within 190 units; plan again when it has moved 220
      +-- I have a target (leader or loner)
      |     +-- further than 1600 and my lane is not 0 -> first go through the lane's way point
      |     |     (half way, up to 900 units x lane to the side; no walkable cell there -> smaller offset -> straight)
      |     +-- then straight to the target; plan again when it has moved 450 units
      |     L-- no way there (twice) -> patrol for 8 s
      L-- no target -> PATROL: a random cell further than 900 units, wait 1 - 4 s there

EVERY FRAME
+-- legs: follow the planned way (walk / drop / jump arc; crouched and at half speed under low ceilings);
|         before every walking leg a ray checks that it is really free -> blocked: that cell gets expensive, plan again
+-- head: turn towards the enemy (combat) or along the way, at most 9 rad/s
L-- body: lower-body animation from the walking direction RELATIVE to where the bot looks (so backing away and side
          steps look right), upper-body animation from the weapon's set (aim / run / jump / fire / reload)
```

Routes are found with A* over the navigation cells. Drops, jumps and crouching cost a little more than walking, cells
other bots already planned over cost more too (bots spread over alternative ways), cells from which there is no way back
are never used.

Weapon classes (taken from the weapon record's name) drive the distances and the shooting:

| Class | Likes the enemy at | Time between shots | Clip | Hit chance per shot at skill 50, standing, in range |
|---|---|---|---|---|
| Assault rifle | 450 - 1700 | 110 ms | 30 | 22 % |
| SMG | 300 - 1100 | 90 ms | 30 | 20 % |
| Shotgun | 150 - 650 | 850 ms | 7 | 35 % x 3 pellets |
| Sniper rifle | 1300 - 4000 | 1500 ms | 5 | 55 % |
| Machine gun | 500 - 1800 | 100 ms | 100 | 17 % |
| Pistol | 250 - 900 | 330 ms | 12 | 25 % |

A hit goes to the chest (about half of them), the belly, the pelvis or a limb; 7 % are head shots. The server applies the
weapon's own damage for that body part.

## Settings

`C:\fearonline\bots.ini`, one `key=value` per line:

| Key | Default | Meaning |
|---|---|---|
| `enabled` | 1 | 0 = no bots |
| `perTeam` | 8 | Seats per side that bots fill up (0 - 9) |
| `classes` | 1 | 0 = bots copy the host's loadout instead of the class table |
| `names` / `tag` | 1 / 1 | Human-like names by gender / `[BOT]` in front of the name |
| `spawnHide` | 3000 | Bots are invisible for this many ms after their first spawn |
| `nav` | 1 | 0 = bots stay on their spawn points |
| `moveSpeed` | 380 | Running speed, units per second |
| `navBudget` | 4 | ms per frame spent on building the navigation graph |
| `facing` | 1 | 0 = bots do not turn |
| `anim` | 1 | 0 = bots send no animations |
| `ai` | 1 | 0 = no director / combat, bots only patrol |
| `attack` | 1 | 0 = bots do not shoot |
| `skill` | 50 | 0 - 100: hit chance and reaction time |

Command line: `+bots 0` starts without bots, `+nohud 1` hides the HUD and the first-person weapon (for fly-throughs).

The navigation graph of a map is built during the first match on it and cached in `C:\fearonline\Bots\nav\<Map>.nav`;
`<Map>.bmp` next to it is a top-down picture (green = jump, blue = crouch, red = drop).

# EXE/DLL Tree

```
[C:\PROGRAM FILES (X86)\STEAM\STEAMAPPS\COMMON\FEAR ONLINE](docs/tree.md)
|== aeria_launcher.exe
|== Aeria_web.ico
|== Compare2Requisite.lst
|== F.E.A.R. Online Website.URL
|== fearonline_install.ico
|== Get Aeria Points.URL
|== [Launcher.exe](docs/Launcher.exe.md)
|== Launcher.ini
|== sdkencryptedappticket.dll
|== steam_api.dll
|== steam_appid.txt
|== Uninst.exe
|== [ZAeria.dll](docs/ZAeria.dll.md)
|== [ZLauncher.dll](docs/ZLauncher.dll.md)
|== 
+---FEAR_Online
|== |== AssertWin32DLL.dll
|== |== AssertWin32DLLU.dll
|== |== binkw32.dll
|== |== dbghelp.dll
|== |== DumpGen.exe
|== |== eax.dll
|== |== [Engine.exe](docs/Engine.exe.md)
|== |== Game.ini
|== |== GameDatabase.dll
|== |== GameDefinitionFile.dll
|== |== LTMemory.dll
|== |== Monolith.PropertyGrid.v1.0.dll
|== |== Monolith.PropertyGrid.v1.0D.dll
|== |== Monolith.PropertyGrid.v1.0U.dll
|== |== Monolith.PropertyGrid.v1.0UD.dll
|== |== PerformanceMon.dll
|== |== sdkencryptedappticket.dll
|== |== SecuromPaul.dll
|== |== steam_api.dll
|== |== StringEditRuntime.dll
|== |== symsrv.dll
|== |== 
|== +---CSV
|== |== ==  OptionPatchList.csv
|== |
|== +---Game
|== |== |== ClientFx.fxd
|== |== |== ClientSession_MH.dll
|== |== |== dbghelp.dll
|== |== |== [GameClient.dll](docs/GameClient.dll.md)
|== |== |== [GameServer.dll](docs/GameServer.dll.md)
|== |== |== interface.bndl
|== |== |== SKU.cfg
|== |== |== SKULowViolence.cfg
|== |== |== Version.cfg
|== |== |== [ZNetwork.dll](docs/ZNetwork.dll.md)
L---LauncherData
|==|==||== [Config.xml](docs/Config.xml.md)
|==|==||== ZAeria.dll
|==|==||== 
|==|==+---Language
|==|==||== +---common
|==|==||== ||==|==|== bg.bmp
|==|==||== ||==|==|== bgm.wav
|==|==||== ||==|==|== BG_launcher_bottom.bmp
|==|==||== ||==|==|== BG_launcher_top.bmp
|==|==||== ||==|==|== BtnClose.bmp
|==|==||== ||==|==|== btnDownClose.wav
|==|==||== ||==|==|== btnDownMinimize.wav
|==|==||== ||==|==|== btnDownStart.wav
|==|==||== ||==|==|== BtnMinimize.bmp
|==|==||== ||==|==|== btnOver.wav
|==|==||== ||==|==|== btnOverClose.wav
|==|==||== ||==|==|== btnOverMenu.wav
|==|==||== ||==|==|== btnOverMinimize.wav
|==|==||== ||==|==|== btnOverStart.wav
|==|==||== ||==|==|== btnOverStart01.wav
|==|==||== ||==|==|== btnOverStart02.wav
|==|==||== ||==|==|== btnOverStart03.wav
|==|==||== ||==|==|== btnStart.bmp
|==|==||== ||==|==|== BTN_check.bmp
|==|==||== ||==|==|== BTN_close.bmp
|==|==||== ||==|==|== BTN_minimize.bmp
|==|==||== ||==|==|== BTN_notice.BMP
|==|==||== ||==|==|== BTN_soundOFF.bmp
|==|==||== ||==|==|== BTN_soundON.bmp
|==|==||== ||==|==|== BTN_start.bmp
|==|==||== ||==|==|== BTN_support.bmp
|==|==||== ||==|==|== gauge_independent.bmp
|==|==||== ||==|==|== gauge_total.bmp
|==|==||== ||==|==|== 
|==|==||== +---en
|==|==||== ||==|==|== Text.xml
|==|==||== ||==|==|== 
|==|==||== +---ko
|==|==||== ||==|==|== Text.xml
|==|==||== ||==|==|== 
|==|==||== +---kr
|==|==||== ||==|==|== Text.xml
|==|==||== ||==|==|== 
|==|==||== L---th
|==|==||==|==|==|==|== Text.xml
|==|==||==|==|==|==|== 
|==|==L---Temp
|==|==|==|==|==|==Config.xml
|==|==|==|==|==|==ContentsList.xml
|==|==|==|==|==|==DeleteList.xml
|==|==|==|==|==|==Language.pd
|==|==|==|==|==|==Launcher.exe
|==|==|==|==|==|==PrerequisiteList.xml
|==|==|==|==|==|==sdkencryptedappticket.dll
|==|==|==|==|==|==steam_api.dll
|==|==|==|==|==|==steam_appid.txt
|==|==|==|==|==|==ZLauncher.dll
```

[![Patreon](https://c5.patreon.com/external/logo/become_a_patron_button.png)](https://www.patreon.com/cw/shibisty)

If this project helps you, consider supporting its development on Patreon ❤️
