# Auto Pathfinder — a Geode mod for Geometry Dash 2.2091

Generates click macros for you by searching the level, and records, replays, edits and exports macros.

> **Read this first — status.** This project was written without access to Geometry Dash.
> * **Verified:** the engine-independent core (macro model, CSV, beam search, generator, live-simulator protocol) has 116 native unit tests that pass under AddressSanitizer + UBSan. A static script (`tools/check_bindings.py`) confirms that every game function the mod hooks exists in the 2.2091 bindings with the same parameters and an address on Windows, macOS, iOS and Android, and that every game field it reads exists.
> * **Not verified:** the Geode-facing code (`src/engine`, `src/ui`, `src/main.cpp`) has **never been compiled against Geode and never been run in the game.** Expect compile errors to fix on the first build and behaviour to tune in the first test level. The "assumptions I could not check" section lists exactly what to look at first.

## What it does

| | |
|---|---|
| **Generate** | Beam-searches the level by stepping the *real* game (checkpoints are the snapshots), keeps the best paths per frame, backtracks and widens when it is stuck, then verifies the finished macro from the start of the level and repairs it if needed. Can continue from existing clicks. |
| **Record** | Records your clicks frame-accurately. In practice mode, loading a checkpoint trims the recording back to that checkpoint. |
| **Replay** | Plays the macro in memory, from the start of the level. Your own clicks are ignored while it plays. |
| **Edit clicks** | A click list with move / length / duplicate / split / merge / delete, an add-click row, bulk tools (shift, cut, trim, snap, remove short holds, fill gaps, retime) and unlimited undo / redo. |
| **Macros** | A library of saved macros, load / save / delete, import CSV files, export CSV files, buttons that open the mod's folders. |
| **CSV everywhere** | Macros are CSV files. Every generate / verify job also writes debug CSV tables: summary, per-frame trace, search nodes and per-layer statistics, plus a text log. |
| **HUD + overlay** | A status text in the corner of the level; while generating, an overlay with the current phase, best progress and a Cancel button. |

## Install / build

You need the [Geode CLI and SDK](https://docs.geode-sdk.org/getting-started/) (this project targets Geode **6.1.0** and GD **2.2091**).

```
geode build            # or: cmake -B build && cmake --build build --config Release
```

The `.geode` file lands in `build/`. A GitHub Actions workflow for all platforms is in `.github/workflows/build.yml`.

To run the core tests (no Geode, no game needed):

```
cmake -S tests -B build-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build-tests && ctest --test-dir build-tests --output-on-failure
```

## Using it

Default hotkeys (all rebindable in the mod's settings; on mobile use the **Auto-PF** button in the pause menu):

| Key | Action |
|---|---|
| **F6** | Open / close the control panel (pauses the level first) |
| **F7** | Start / stop recording (starting restarts the level) |
| **F8** | Start / stop replay (always from the start of the level) |
| **F9** | Generate a path from the start of the level |
| **Shift+F9** | Cancel a running job, or stop a recording / replay |

**Control panel:** Record, Replay, Generate, Verify; "Generate from frame" (keep the clicks before that frame and let the search take over — `=end` fills in the end of the current macro, which is how you finish a level you started by hand); the search mode (Fast / Deep); the debug-CSV switch; Edit clicks, Macros, Settings; buttons that open the debug and macro folders.

**Typical flows**

* *Generate:* open a level, press F9. Watch the overlay; Cancel stops at any time. When it succeeds the macro is in memory — press F8 to watch it, or open **Macros** and save it. With *Verify the result* on (default) the macro has been played back from the start before it is reported as a success.
* *Fix a macro by hand:* **Edit clicks**, tap a click, nudge it, then **Verify** (panel) to check the edit still beats the level; if it does not, set "Generate from frame" a little before the failure and press **Generate** to let the search repair the rest.
* *Record:* F7, play, F7 (or finish the level). In practice mode place checkpoints *after* starting the recording.

**Safe mode** (default on): when a replay reaches the end of the level the completion is not registered; the level restarts instead. Replays never submit completions or progress. Do not use macros where the rules of a leaderboard, list or community forbid them.

## Files

Everything is under the mod's save directory (open the folders from the panel or the Macros popup):

| Folder | Contents |
|---|---|
| `macros/` | the library: one **actions CSV** per macro |
| `exports/` | `<name>_actions.csv` (press/release rows) and `<name>_clicks.csv` (one row per click) |
| `imports/` | drop CSV files here, then Macros → Imports tab |
| `debug/` | `<level>_<id>_<time>_<generate or verify>_summary.csv`, `_trace.csv`, `_nodes.csv`, `_layers.csv`, `_log.txt` |

### Macro CSV

```
# pathfinder-macro,1
# name,"My macro"
# level,"Some level"
# tps,240.000
frame,sub,button,down,player2
120,0,Jump,1,0
131,0,Jump,0,0
```

* `# key,value` lines are optional metadata. `frame` counts physics steps from the start of the level (240 per second); `sub` is 0 or 1 (second half of the step, for human recordings); `button` is `Jump`, `Left` or `Right`; `down` is 1 for press, 0 for release.
* The importer also accepts the **clicks** layout (`start,length,end,button,player2,start_sub,end_sub`; an empty length and end means "held to the end") and header-less rows (`frame,button,down[,player2]` or `frame,down`). Bad rows are skipped and reported as warnings in the log.

### Debug tables

* `*_summary.csv` — `key,value`: result, message, repair rounds, clicks, last action frame, best percent / frame, expansions, simulated frames, saves / restores, backtracks, deepest layer, row counts.
* `*_trace.csv` — one row per frame of the final macro: `frame,x,y,y_vel,percent,mode,flipped,on_ground,dual,speed,size,held,dead,completed`.
* `*_nodes.csv` — the search tree: `round,layer,id,parent,frame,x,y,y_vel,mode,flipped,mask,score,status` (capped by *Most rows per table*; the solution path is always kept).
* `*_layers.csv` — per search layer: `round,layer,frame,beam,candidates,dead,banned,duplicates,pruned,reserve,best_x`.

## Settings

All in the mod's settings page. The ones you will touch:

* **Ship method** (Fast mode) — Auto (default), Lookahead or Heights; see "Ship lookahead" below.
* **Search mode** — Fast (default) works like practice mode: play forward, rewind only after a death, use finer timing where it gets stuck. Deep is the older beam search: much slower and uses more memory, for when Fast cannot get through. *Candidate paths* and *Widening rounds* only affect Deep.
* **Verify the result** / **Repair rounds** — play the result back and repair it.
* **Time per screen frame (ms)** — how long the search may block each drawn frame.
* **Keep partial results**, **Replay after generating**, **Mute while generating**.
* **Write debug tables** / **Most rows per table**.
* **Physics steps per frame** — leave at 0: the mod measures it at the start of each job.
* **Check checkpoint restores** (advanced, on) — after every checkpoint load during a job, check that the player really went back to where the checkpoint was taken. Turn it off only if the check stops a job that would otherwise work.

## Ship lookahead

In a ship section the search can try the next two decisions before it commits: **release-release, release-hold, hold-release, hold-hold**, each held for one stretch (32 frames to begin with). The flights run in the real game from a checkpoint, so mini ship and gravity portals need no special handling.

* A first stretch that dies takes both of its flights with it. Of the rest, one with two ways on beats one with a single way on; otherwise the button is left alone.
* Only the first stretch is committed. If everything after it dies, the search comes back for the runner-up.
* Where nothing works out the stretch is halved (16, 8, 4) for that decision only, then the search goes back one decision.
* When "leave the button alone" already has two ways on, the other button cannot beat it and is not flown unless the search returns.

**Ship method** decides when this is used. *Auto* flies the height rule and switches to the lookahead after 300 deaths without new progress, back again after the next new best. *Lookahead* uses it for every ship decision, which costs many more checkpoint loads.

### What was measured (toy model, not Geometry Dash)

The tests use a small ship model. Every random level is built around a real flight, so all can be finished. Results on 800 levels not used for tuning, covering floaty and twitchy physics, roomy to very narrow gates, and mini ship and gravity zones:

| Ship method | Levels solved (of 800) | Typical checkpoint loads, roomy levels | Typical checkpoint loads, tight levels |
|---|---|---|---|
| Heights | 547 | 115 – 547 | 3,085 – 9,109 |
| Auto | 797 | 115 – 547 | 1,109 – 7,625 |
| Lookahead | 800 | 1,213 – 6,063 | 3,867 – 7,364 |

("Typical" is the median; a range covers the two physics settings.)

On a second set scaled closer to the game (a block is 30 units, default settings, gentler physics relative to the gates) the height rule already solved all 800, so **Auto never needed the lookahead**, and **Lookahead** solved all 800 too but with about 16 to 56 times as many checkpoint loads (3,200 – 5,900 against 105 – 332). Which of the two sets a real level resembles has not been tested. Start with Auto.

## How the search works (short)

The unit of time is one physics step (macro frame). A job restarts the level, measures how many internal slices the game runs per step, and then drives the live game one step at a time with its own update loop. Every decision is "which buttons are held for the next *chunk* of steps"; the state of each candidate is a game checkpoint. Candidates are scored by progress, survival and a few shape terms (vehicle mode, speed, gravity), bucketed so that near-identical states do not crowd the beam, and pruned. If a layer has no survivors, the search rewinds to the best remembered alternatives and widens the beam; if it still cannot continue, it reports the furthest point it reached and (optionally) keeps that partial macro.

The core is plain C++17 with no Geode dependency (`src/core`), driven through two small interfaces (`ISimulator`, `IGameBridge`), which is what made it testable on toy levels without the game.

## Troubleshooting

**"Every path I could find dies" on an easy (or empty) level.** Open the `_log.txt` in the debug folder. Since v0.1.1 its first line names the build, and it ends with a `[game]` block:

* `damage checks the game made itself ...` — the game's own anti-cheat self-test, which is passed on untouched. If "left the player dead" is not 0, the game's handler kills the player in that situation; please report it.
* `death #1: object id ...` — what killed the player first, with its position. On an empty level there should be no deaths.
* `[simulator] Restore check: ...` — after loading a checkpoint the player was not where it was saved. The line says which restore method worked, or the job stops with "The game did not put the player back after loading a checkpoint".

## Assumptions I could not check (look here first)

1. The game's progress counter (`m_gameState.m_currentProgress`) grows by one per physics slice, and the number of slices per macro frame is measured at job start (default 2 if it cannot be measured). If your jobs report "progress mismatch", set *Physics steps per frame*.
2. `loadFromCheckpoint` restores the player state; the mod re-reads the progress counter and held buttons afterwards and corrects them, and fails loudly after three mismatches (time warp, speed-hack mods). Since v0.1.1 it also checks, after every restore, that the player is back where the checkpoint was taken; if not, it tries two other ways to restore (the players' own loaders, then a practice-style respawn) and, if none works, stops with a message that says so. The log names the method in use.
3. `resetLevelFromStart` really starts from the beginning even in practice mode, and `m_started` flips when the first step runs.
4. Swallowing `destroyPlayer` and `levelComplete` during a job leaves the level in a state that `loadFromCheckpoint` can recover from. The one `destroyPlayer` call that is never swallowed is the game's own damage check (the hidden `m_anticheatSpike`): it is not a death.
5. The time-warp step size (`dt = timeWarp / 240 * 1.001`) is copied from another replay mod's approach and not re-derived.
6. The third argument of `handleButton` is "is player 1": that is Geode's name for it, and Click Between Frames passes it `!m_isPlayer2` (I read that in its source). I also assume that outside two-player levels the game gives every input to player 1 whatever the flag says (another mod author reports this), so the recorder only keeps the player flag in two-player levels. If two-player clicks land on the wrong player, turn on *Swap player 1 and 2 clicks*. The game's *Flip 2-player controls* option is not taken into account.
7. Random-trigger levels: *Pin the random seed* is best effort only.
8. Memory use of many checkpoints on very large levels.
9. No native file picker: import by dropping files into `imports/`.
10. The ship lookahead has only flown in the toy model. In the game, check that the log's "Ship lookahead" line appears on a hard ship part and that "Rewinds that did not land where they should" does not: every flight relies on a checkpoint load bringing the ship back exactly. It also keeps up to two extra checkpoints per decision, so watch memory on long ship parts when **Ship method** is *Lookahead*.
11. The Geode-facing code (`src/engine`, `src/ui`, `src/main.cpp`) was checked by reading the Geode 6.1.0 headers and the GD 2.2091 bindings, plus the static script above. v0.1.0 has been built and run by a user; the v0.1.1 changes to it were only syntax-checked against stand-in game types, not built with the real SDK.

## Project layout

```
mod.json  CMakeLists.txt  about.md  changelog.md
src/core/    pure C++: Macro, Csv, Search (beam search), Generator, Timeline, LiveSim
src/engine/  Geode glue: Engine, hooks, GdBridge (the live game as a simulator), Job, Files, Config
src/ui/      HUD, control panel, click editor, macro manager
src/main.cpp hotkeys
tests/       116 native unit tests (core only)
tools/       check_bindings.py — static check of the glue against the .bro bindings
```

## Provenance and distribution

This mod was written by Claude (an AI assistant made by Anthropic) at a user's request. The Geode index has rules about AI-written mods — check its current policy before submitting this there; a GitHub release or private use does not involve the index.

License: MIT (see `LICENSE`).
