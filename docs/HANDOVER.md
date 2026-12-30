# MacMoria: project handover

*16 December 2026. Written at the end of the first working session, for
picking the project up in a dedicated Claude project.*

## What this is

MacMoria is Umoria 5.6 as a desktop game for macOS, Linux and Windows.
It reuses the tile front end from the Commodore 900 port, keeping that
port's look exactly, and adds mouse control, arrow keys and a toolbar.

The brief, in the owner's words: *"adapting the game to use a mouse and
proper arrow keys, and a better gui. We can leave the C900 graphics in
place for now."*

### Where it came from

- **Umoria 5.6.0**: `dungeons-of-moria/umoria`, tag `v5.6.0` (commit
  `24ef243f080522f6d832f862e2a05a879ea09994`). This is the original C
  version, not the later C++ rewrite. GPL-3.0-or-later.
- **C900 port**: `telperion2025/Commodore_900_software`,
  `ports/moria900` (commit `5bd1473`, 16 Dec 2026). From it we took
  `io900.c` (now `src/io_desk.c`), the `c9gfx.h` interface, and the tile
  art plus `mktiles.py` (now `tiles/`).

The C900-only parts were not brought over: `segld`, the 64 KB segment
workarounds in `mkport.py`, `c900.c` and the `/dev/mem` renderer.

## Design rules (keep these)

1. **The rules of the game don't change.** Every convenience works by
   queuing the keystrokes a player would type (`push()` in `src/gui.c`).
   Click-to-walk is a series of movement keys, a toolbar button is the
   command key, and clicking a menu line sends its letter. Save files
   stay compatible with Umoria 5.6.
2. **Both key sets work.** Umoria has an original set (digits move) and
   a rogue-like set (`hjkl`, where digits start a repeat count).
   `gui.c` checks `rogue_like_commands` and sends the right keys. Any
   new command must define both (see `struct button` and `pm_add_dir`).
3. **The C900 look stays, as an option.** Since 18 Dec 2026 the map is
   drawn in an HD-2D style by default (`src/hd2d.c`); F8 switches back to
   the classic screen described here. The canvas is the C900's 1024×800
   monochrome screen, pixel for pixel as `c9gfx.c` draws it, plus an
   80-pixel toolbar strip underneath. A bigger window shows more map
   squares in the same style; the panel and messages move with it. The GUI draws in the same 1-bit
   style (XOR highlights, framed buttons, Unifont).
4. **Licence:** everything is GPL-3.0-or-later. Keep "Moria" and
   "Balrog" (Tolkien terms) out of any public product title; "MacMoria"
   is the working name.

## How it fits together

```
Umoria game code (umoria/*.c)
   │  calls the io.c interface: print, prt, put_buffer, inkey, msg_print...
   ▼
src/io_desk.c   ← io900.c: keeps the 80×24 screen in scr[][], picks a tile
   │               for each map cell from the dungeon, paints map / panel /
   │               messages / text pages through c9gfx
   ├─► src/gfx_sdl.c  c9gfx in an SDL2 window: 1-bit framebuffer, integer
   │                  scaling, calls gui_overlay() before each present
   └─► src/gui.c      SDL events → Umoria keys; overlay drawing; walking;
                      right-click menu; toolbar; scripted test mode
src/sys.c       file locations (data dir, pref dir), user name, open/fopen
                wrappers, Windows stand-ins (getuid, flock, kill, index...)
```

### How the GUI knows what the game is asking

`context()` in `gui.c` reads the screen state:

| Context | Detected by | Toolbar |
|---|---|---|
| `CX_MORE` | `-more-` on the message line | More, Escape |
| `CX_TEXT` | `get_string()` is running (`io_text_entry`) | Enter, Escape |
| `CX_YN` | `[y/n]` on the message line | Yes, No, Escape |
| `CX_DIR` | "irection" on the message line | Escape (click a square) |
| `CX_PAGE` | a text page replaces the map (`io_pagemode`) | Escape, Space, Enter |
| `CX_CMD` | `move_cursor_relative()` to the player just before `inkey()`; this is what `dungeon()` does before reading a command (`io_at_cmd`) | 22 commands |
| `CX_OTHER` | anything else, e.g. "Eat what?" | Show list, Escape, Enter, Space |

Choices on text pages are found by scanning for `x)` patterns with a
space before and after (`find_choices()`). This handles one per line
(inventory) and several per line (character creation).

### Click-to-walk

`travel_start()` / `travel_next()`. A breadth-first search over known,
passable squares (8 directions) runs again before every step. It avoids
traps, stairs, shop doors and monsters unless they are the target, and
opens closed doors with `o` + direction. It stops when:

- the target is reached;
- the player didn't move (blocked);
- a new message appears;
- the number of visible monsters within 10 squares goes up;
- the player is confused, blind or afraid;
- there's no known path;
- the player presses a key or clicks.

## Changes to the Umoria sources

All are portability or safety fixes. None touches game logic.

| File | Change |
|---|---|
| `config.h` | `MACMORIA` block: file paths go through `mm_file()` in `sys.c`; `MORIA_HOU` is not defined, so the 1990s opening-hours check is off; `DEBIAN_LINUX` only on Linux |
| `main.c` | under `MACMORIA`, the save file is `mm_file("moria-save")`, not `$HOME/...`; `long time()` declaration skipped on Windows |
| `variable.c`, `externs.h` | `savefile` widened from 80 to 1024 characters, because modern app-data paths are long |
| `save.c` | four `sprintf`s that include the save path are now `snprintf(temp, sizeof temp, …)`. This fixed a crash when loading a game from a long path. |
| `death.c`, `misc1.c` | `long time()` declaration skipped on Windows (`time_t` is 64-bit there) |
| `externs.h` | `open`/`fopen` go through `topen`/`tfopen` in `sys.c` under `MACMORIA` too, not only when `unix` is defined. MinGW doesn't define `unix`, so Windows wrote and read the save file in text mode and could not load it ("Error during reading of file"). |

`umoria/io.c` was removed (replaced by `src/io_desk.c`), and Umoria's
`unix/unix.c` is replaced by `src/sys.c`.

## Status at handover

**Done and checked on Linux (Ubuntu 24.04, gcc 13, SDL 2.30):**

- Builds with system SDL2, and also with `-DMACMORIA_BUNDLE_SDL=ON`
  (static SDL 2.30.10, fetched by CMake).
- Scripted headless sessions went through character creation by mouse,
  the town, shops, arrow and Shift-arrow movement, click-to-walk
  (including stopping for monsters and "no known way"), clicking stairs
  to descend, the right-click menu, the look command with a direction
  click, the Eat → Show list → click item flow, Rest, Options,
  Save+Quit, closing the window (saves), and reloading the save.
- `tests/smoke.sh` passes.

**Checked on all three platforms by CI** (GitHub Actions run
`49800791919`, commit `91e88c6`, all green):

- **Linux** (ubuntu-latest), **macOS** (macos-latest, universal
  arm64 + x86_64 `.app`) and **Windows** (windows-latest, MSYS2
  MinGW-w64, static `.exe`) each build with bundled SDL2 and pass
  `tests/smoke.sh`: a character is created by mouse, moved by keys and
  clicks, menus are used, the window closes and the game saves, and the
  save loads on restart.
- The CI also keeps packaged builds (`MacMoria-linux`, `MacMoria-macos`,
  `MacMoria-windows`) and the test screenshots as run artifacts.
- No human has played the macOS or Windows builds yet: the checks so
  far are headless. The macOS app is ad-hoc signed only, so Gatekeeper
  will warn on first launch until it is signed and notarised with a
  Developer ID.

**First real-Mac test (17 Dec 2026, 4K display):** resizing, the green
full-screen button, the M map, saves and keys worked. Fixed after it:
F11 is macOS's Show Desktop, so Cmd+Ctrl+F (and Option+Enter) toggle
full screen; a window smaller than the classic canvas now scales down
smoothly (nearest-neighbour dropped rows of the font: "Human" read as
"Fuman") and can't be made smaller than the C900 screen where the
desktop has room; Ctrl/Cmd and minus/plus/0 zoom, so a 4K screen at 1x
can show the whole 66 × 22 panel. The black band under the map is the
C900's message area (nine rows of messages), which is empty early on.

**First thing to do in the new project:** play the CI builds on a real
Mac and a Windows PC, especially window scaling on high-DPI displays,
full screen (F11), and keyboard layouts.

Two CI lessons: `.gitignore` entries must be anchored (`/win/`, not
`win*/`, which once hid `src/win32/`); and Apple's clang makes some
K&R patterns hard errors, which `CMakeLists.txt` turns back into
warnings.

## Known limitations and ideas for next steps

Roughly in order of value:

1. **The map view** now grows with the window (branch
   `larger-map-view`): `gx_mapw`/`gx_maph` replace the fixed 24×19, from
   the C900 size up to Umoria's 66×22 panel. The scale is the largest
   whole multiple at which the classic canvas fits, and the leftover
   room becomes more squares (`relayout()` in `gfx_sdl.c`). A first
   window takes as much of the desktop as fits. `MACMORIA_MAP=COLSxROWS`
   fixes the size; `tests/resize.txt` and `tests/bigmap.txt` cover it.
   Targets beyond Umoria's panel are reached through the `M` map,
   which is clickable: a click closes the map with Escape and starts
   the walk at the next command prompt (`lvmap_*` and `pend_*` in
   `gui.c`; `io_mapmode` in `io_desk.c`). `tests/levelmap.txt` covers it.
   **The M map is graphical** (18 Dec 2026, after the owner found the
   text map "hard to decipher"): `screen_map()` hands each square's tile
   to `gx_levelmap()`/`gx_lmcell()`, and `levelmap()` in `gfx_sdl.c`
   draws one square per cell of the level in place of the C900 screen,
   zoomed to the part that is known (plus a margin, at least 24 × 12
   squares). Squares of 16 px or more use the tile art (plain floor as a
   dot, so walls and things stand out); smaller ones use simple symbols:
   solid walls, a dot for floor, triangles for stairs, a box for a door,
   a disc for a monster, a diamond for an item, numbered blocks for the
   shops, the player as a ringed square. A key to the symbols sits under
   the map. A click walks to that exact square, or, if a walk can't end
   there, to stairs, a shop door or known floor beside it.
2. **Done (branch `gui-backlog`):**
   - *Leaving items where they lie:* the right-click menu has "Step
     here, leave the item" next to an item, and "Walk here, pick nothing
     up" further away. Both send `-` and a direction, which works in both
     key sets (gold is still picked up; that's Umoria).
   - *Mouse wheel:* scrolls the message rows back through Umoria's 22
     saved messages (`io_msg_back`, display only); a key or click
     returns.
   - *Rest:* the toolbar's **Rest...** opens a menu: until healed, or
     10, 50, 100 or 500 turns (5.6 has no "as needed") (`rest_menu()`).
   - *Spells and prayers:* checked with a Mage (learn with G, cast by
     Show list, book, Show list, spell, then a click for the direction)
     and a Priest. All of it works by mouse; `tests/spells.txt` covers
     the Mage.
   - *Shops and the character sheet:* `find_choices()` now also finds
     `ESC)`, `^R)`, `i/e/t/w/x)` (each letter on its own) and `<f>ile`,
     so the shop's command lines and the sheet's prompts are clickable.
   `tests/features.txt` covers leaving an item, the Rest menu, the wheel
   and the character sheet.
   - *Friendlier controls* (20 Dec 2026, after the owner asked for the
     interface to be "as user friendly as possible"):
     - "Which item?" and "which spell?" questions open their list at
       once (`auto_list()` pushes `*` once per question). For Wear,
       Take off and Drop, Umoria's inventory screen stays up after the
       choice, so it is closed with Escape afterwards, as if never
       opened. The toolbar offers **Show list** only if the list is not
       up, and **Equipment**/**Inventory** where `/` switches lists.
     - In the `i` and `e` screens a click on an item opens a menu of
       what fits it (`item_page()`, `item_menu()`): Escape, then the
       command and the item's letter, in either key set.
     - Toolbar buttons have tips (`struct button` `tip`), shown with
       their key on the info line. Cast and Pray are greyed out
       (`gx_dim()`) for classes without spells, and Up/Down when no
       stairs are known (`btn_off()`). Up/Down walk to the nearest known
       staircase (`find_nearest()`) and then take it (`tr_then`).
     - Pointing at a square shows the way a walk would take as dots
       (`walk_path()`, `gx_trail()`, `trail_dots()` in `hd2d.c`). Walks
       now prefer the step that heads most straight for the target
       (`next_step()`), so they go in lines, not zigzags.
     - A quick guide card (`draw_card()`) at the first command prompt of
       the first game, and from Help or F1; `welcomed 1` in `settings`
       stops it reappearing. Scripted runs skip it unless
       `MACMORIA_WELCOME` is set. `tests/ux.txt` covers all of this.
3. **Still to check by a person:** play the CI builds on a real Mac and
   a Windows PC (high-DPI scaling, F11, keyboard layouts), and a
   shop visit by mouse (checked by hand in a headless run, not in CI,
   because the walk to a shop can be stopped by townspeople).
4. **Visuals:** done: a phosphor tint (white, green or amber; F9 or
   Ctrl/Cmd+Shift+T) and larger tiles (the art at 3x and 4x, 48 and 64
   pixels, with Ctrl/Cmd and plus; the text keeps its size). Both are
   kept in a `settings` file beside the save. Colour is not wanted.
   The tint can't be seen in the test screenshots, which are 1-bit.
5. **Distribution:** *Mac app done:* `MacMoria.app` has an icon
   (`macos/MacMoria.icns`, drawn from the tiles by `tools/mkicon.py`), a
   full Info.plist (`macos/Info.plist.in`: version, role-playing games
   category, macOS 10.13+, high-DPI), and `macos/package.sh` makes a
   drag-to-Applications disk image. Developer ID signing and
   notarisation are wired into the script and CI but need the owner's
   Apple Developer certificate (repository secrets); until then the app
   is ad-hoc signed and Gatekeeper asks on first launch. Still to do: an
   AppImage on Linux; a Windows installer or zip with an icon (no `.rc`
   yet).
6. **Staying on Umoria 5.6** (decided 17 December 2026): no move to
   the 5.7.x C++ rewrite.

## Working notes

- **Scripted testing:** run with `SDL_VIDEODRIVER=dummy
  MACMORIA_SCRIPT=file`. `MACMORIA_TRACE=1` logs the message and status
  lines to stderr each time the game waits for a key; `smoke.sh` uses it
  to check that a saved game really loads (a screenshot alone didn't
  show that the Windows load was failing). Commands are `keys`, `key NAME [shift|ctrl]`,
  `click X Y [right]`, `move X Y`, `shot FILE.pgm`, and the test helpers
  `clickrel DX DY [right]`, `clickobj down|up|store|self|item
  [right]`, `menu N` (a line of the open pop-up menu), `wheel N` and
  `resize W H`. At the end of the script the window "closes", which
  saves. Canvas coordinates: map tiles are 32 px from (0,0); toolbar
  buttons are 93×24 px, 11 per row, starting at y=826 and y=852 with
  the classic 24×19 map (the dummy video driver's default). With a
  bigger map they move down by 32 px per extra row.
- **Regenerating tiles** after editing `tiles/art/*.txt`: run
  `python3 tools/embed_tiles.py`, which rewrites `src/tiles.h` and
  `src/tiledata.c`. The same art should also go back to the C900 port.
- **Compiler settings:** Umoria compiles as gnu89 with warnings off
  (`-w`). Its code is early-1990s K&R C, so don't try to make it
  warning-clean.
- **Data locations:** read-only data comes from `data/` beside the
  binary, or `Contents/Resources` in the macOS app. The save file and
  scores go in `SDL_GetPrefPath("MacMoria","MacMoria")`, or in
  `$MACMORIA_HOME` if set.

## Background

This came out of a longer conversation that also covered Project
Vvardenfell (Morrowind in an FF6 Pixel Remaster style on OpenMW),
Arena and Umoria ideas for OpenMW, and the legal positioning of those
fan projects. None of that is needed here. The decision that led to
this repo was to start from the existing C900 Umoria port rather than
from plain Umoria, because its tile front end was already cleanly
separated behind the small `c9gfx` interface.
