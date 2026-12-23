# v0.4.0

* **Ship lookahead** (Fast mode): before committing, flies the four hold / release pairs two stretches ahead in the real game, commits only the first, and comes back for the runner-up if that leads nowhere. A stretch is halved (32, 16, 8, 4 frames) where nothing works out.
* New setting **Ship method**: **Auto** (default: the v0.3 height rule, with the lookahead where that keeps dying), **Lookahead** (always), **Heights** (v0.3 behaviour).
* The debug tables show where the lookahead flights died, and the log and summary count them.

# v0.3.1

* Ship rule: a height that would press exactly like an earlier flight from the same spot is skipped.

# v0.3.0

* **Ship rule** (Fast mode): picks a flight height for a short stretch and steers to it, instead of trying single taps.
* The exact vertical speed is put back after loading a checkpoint.
* The log counts rewinds that did not land where they should.
* The slower full rewind now waits until the second failed check.

# v0.2.1

* If the final check fails, later rewinds use the practice-style respawn, which resets the level before loading the checkpoint.

# v0.2.0

* **New Fast mode (default):** plays forward like practice mode and rewinds only after a death. Far fewer checkpoint loads.
* The old search is still available as **Deep** mode.
* The progress box now shows three numbered steps in plain words.
* Defaults: more work per screen frame (50 ms), debug tables off.

# v0.1.3

* Fixed the build with Geode v5+: replaced the removed `CCARRAY_FOREACH` macro.
* Marked the popup `init()` methods as `override` to silence compiler warnings.

# v0.1.2

* **Fixed: loading a checkpoint did not rewind the player's position.** Every branch of the search continued from where the previous one ended, causing zig-zag flight, false "Every path I could find dies" and macros that fail to replay.
* The restore check now runs the same frames before and after a rewind and compares them.
* Fewer pointless clicks.
* Reaching the end while searching no longer starts the level-complete sequence.

# v0.1.1

* **Fixed: "Every path I could find dies" on any level, even an empty one.** The game checks now and then that damage works, by calling its own death routine with a hidden anti-cheat spike. The mod counted that as a real death, so every step of every search "died" on its first frame. The check is now passed to the game untouched (and no longer stops replays either).
* **New: every checkpoint restore is checked.** If the player is not back where the checkpoint was taken, the mod tries two other ways to restore, and if none works it stops with a message that says so instead of reporting that every path dies.
* The debug log now says which build wrote it, what killed the player first (object id and position), how many deaths each object caused, and which restore method is in use.
* New advanced setting *Check checkpoint restores* (on by default).

# v0.1.0

* First version: generate (beam search with verification and repair), record, replay, click editor, macro library, CSV import / export and debug CSV tables.
