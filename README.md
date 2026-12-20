# MacMoria

Umoria 5.6, the classic roguelike, as a desktop game for macOS, Linux and
Windows. It uses the tile front end from the Commodore 900 port
([`Commodore_900_software/ports/moria900`](https://github.com/telperion2025/Commodore_900_software/tree/main/ports/moria900)),
with 1-bit 16×16 tiles drawn at double size on a 1024×800 monochrome
screen, and adds mouse control, proper arrow keys and a toolbar.

![The town in the HD-2D look](docs/screenshot-hd2d-town.png)

The map is drawn as a small lit diorama, in the "HD-2D" style: pixel-art
tiles and sprites under real lighting, seen through a tilted camera.
Walls stand up, the torch in your hand flickers and throws shadows, rooms
have sconces and banners, magma seams glow, and creatures breathe and
hover. The town has cobbled roads, woods round its walls, sunbeams by
day and lamp posts and fireflies by night. There is bloom, a tilt-shift
depth of field, mist and drifting dust, and the panels are dark glass in
gold frames with bars for hit points and mana. All of the art is
original. **F8** (or Ctrl/Cmd+Shift+L) switches to the classic 1-bit C900
screen:

![The town at night, and a dungeon room](docs/screenshot-hd2d-dungeon.png)

![The town, classic look, with the right-click menu open](docs/screenshot-town.png)

The game itself is unchanged. Every mouse action and toolbar button
works by giving Umoria the keystrokes a player would type. The rules,
prompts and save files are those of Umoria 5.6.

## Playing

| | |
|---|---|
| **Move** | Arrow keys or the numeric keypad. Home, End, PgUp and PgDn move diagonally. |
| **Run** | Shift + arrow |
| **Tunnel** | Ctrl + arrow |
| **Walk somewhere** | Left-click a square. While you point, dots show the way the walk will take (or the info line says there is no known way). MacMoria walks there along known ground and opens doors on the way. It stops if a monster comes into view nearby, something happens, or you press a key. |
| **Attack** | Click a monster next to you |
| **Stairs** | Click the stairs you're standing on |
| **Actions on a square** | Right-click it: open, close, bash, disarm, tunnel, look, search, rest and so on |
| **Leave items where they lie** | Right-click the square: **Step here, leave the item**, or **Walk here, pick nothing up** |
| **Rest** | **Rest...** on the toolbar: until healed, or a number of turns |
| **Older messages** | Scroll the mouse wheel over the window |
| **Describe a square** | Hover over it. The description appears above the toolbar. |
| **Menus and lists** | Click a choice such as `a) Human`, `b) a Ration of Food`, a shop's `p) Purchase` or `ESC) Exit`, or the character sheet's `<f>ile`. Or pick it with the arrow keys and press Enter. |
| **"Which item?" prompts** | The list of items you can choose opens by itself: click one. **Equipment** / **Inventory** on the toolbar switch lists where the game allows it. |
| **Use an item** | Open **Inventory** and click an item: a menu offers what fits it, such as Eat, Quaff, Read, Wear/Wield, Aim, Fire/Throw, Drop or Inscribe. In **Equipment**, a click takes the item off. |
| **Directions** | When the game asks for one, click a square in that direction |
| **Toolbar** | The common commands. Point at a button to see what it does and its key. Buttons that can't do anything now are greyed out (Cast for a warrior; Up and Down until you know of stairs), and the info line says why. **Up <** and **Down >** walk to the nearest known staircase and take it. During a question the toolbar changes to Yes/No, More, Escape and so on. |
| **Walk across the level** | Open the map (**Map** on the toolbar, or `M`) and click a place. The map closes and you walk there, the same way as clicking a square. A click on stairs or a shop entrance heads for it. |
| **See more of the map** | Make the window bigger, or go full screen. The view grows a square at a time, up to the 66 × 22 squares Umoria draws, and the tiles stay crisp. At its smallest it is the C900's 24 × 19 squares. On a high-resolution screen the tiles are drawn at double size or more, so zoom out (see below) to fit the whole 66 × 22. |
| **Full screen** | F11 or Alt+Enter on Windows and Linux; Cmd+Ctrl+F or Option+Enter on a Mac (macOS keeps F11 for Show Desktop), or the window's green button |
| **Zoom** | Ctrl (Cmd on a Mac) and plus makes the map tiles bigger (the art at 3x, then 4x) while the text stays the same size; minus makes them smaller again, then shows more of the map with everything smaller; Ctrl/Cmd and 0 goes back to the C900's tiles at the largest size that fits |
| **Look** | F8, or Ctrl/Cmd+Shift+L, switches between the HD-2D look and the classic C900 screen. The choice is remembered. |
| **Phosphor** | F9, or Ctrl/Cmd+Shift+T, switches the screen between white, green and amber. The tint and tile size are remembered for the next game. |
| **Help** | **Help** on the toolbar, or F1, shows a short guide to playing with the mouse (it also appears once, at the start of your first game). `?` lists every key command. |

The keyboard commands are Umoria's own. Both key sets work: the
original one, and the rogue-like one you can choose under **Options**.
Closing the window saves your character.

The save file and high scores go in the usual application-data folder
for your system. To keep them somewhere else, such as a portable copy,
set `MACMORIA_HOME` to that folder.

## Building

You need CMake 3.16 or later and a C compiler.

```sh
# with SDL2 installed (apt install libsdl2-dev, brew install sdl2, ...)
cmake -S . -B build && cmake --build build
./build/macmoria            # or build/MacMoria.app on macOS

# self-contained: downloads SDL2 2.30.10 and links it in statically
cmake -S . -B build -DMACMORIA_BUNDLE_SDL=ON && cmake --build build
```

On Windows, build with MSYS2's MinGW-w64 toolchain (see
`.github/workflows/build.yml`). The game reads its help pages and news
from `data/` beside the program, or from the app's Resources folder on
macOS.

### The Mac app

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DMACMORIA_BUNDLE_SDL=ON \
  -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build -j8
macos/package.sh build dist   # dist/MacMoria-0.1.0.dmg and MacMoria-macos.zip
```

This makes `MacMoria.app`, a universal (Apple silicon and Intel) app
for macOS 10.13 or later with SDL2 built in, so it needs nothing else
installed. Open the disk image and drag MacMoria onto Applications.
Saved games, scores and settings go in
`~/Library/Application Support/MacMoria/MacMoria/`.

Without a Developer ID the app is signed ad hoc, and macOS asks the
first time it opens: right-click MacMoria and choose **Open**, or use
**Open Anyway** in System Settings > Privacy & Security. To sign and
notarise, set `MACMORIA_SIGN_ID` (and `MACMORIA_NOTARY_PROFILE`) before
running `macos/package.sh`; see the top of that script. The CI does the
same when the repository has the `MACOS_CERT_P12`, `MACOS_CERT_PASSWORD`,
`APPLE_ID`, `APPLE_TEAM_ID` and `APPLE_APP_PASSWORD` secrets.

The icon (`macos/MacMoria.icns`) is drawn from the game's own tiles by
`tools/mkicon.py`.

## Testing

`tests/smoke.sh PROGRAM` plays a scripted session headless: it creates
a character with the mouse, walks with keys and clicks, opens menus,
closes the window, checks that the game saved, and then checks that the
save loads. The GitHub Actions workflow runs this on Linux, macOS and
Windows and keeps the screenshots. See `MACMORIA_SCRIPT` in `src/gui.c`
for the script commands.

## Layout

| Path | What |
|---|---|
| `src/hd2d.c` | The HD-2D renderer: terrain art made in code, lighting, shadows, particles, bloom and depth of field, all in software |
| `tiles/art/hd_sprites.txt` | The colour sprites (original art); `tools/hdsprites.py` turns them into `src/hd_sprites.c` |
| `tools/hdpreview.c` | Draws made-up scenes with the HD-2D renderer, for working on the look without playing |
| `umoria/` | Umoria 5.6.0 sources (tag `v5.6.0`), with a few small portability changes listed in `docs/HANDOVER.md` |
| `src/io_desk.c` | the screen layer, from the C900 port's `io900.c` |
| `src/gfx_sdl.c` | the C900 screen (`c9gfx.h`) drawn in an SDL2 window |
| `src/gui.c` | mouse, arrow keys, toolbar, click-to-walk, scripted tests |
| `src/sys.c` | file locations and the Unix calls Umoria expects |
| `src/win32/` | Windows stand-ins for Unix headers |
| `tiles/` | the tile art (text) and `mktiles.py`, from the C900 port |
| `src/tiles.h`, `src/tiledata.c` | generated from `tiles/` by `tools/embed_tiles.py` |
| `data/` | Umoria's help pages, news and licence |

## Licence

GPL-3.0-or-later; see `COPYING`. Umoria is Copyright (c) Robert Alan
Koeneke, James E. Wilson, David J. Grabiner and the Umoria contributors.
The C900 front end, the tile art and the desktop layer are Copyright (c)
2026 Andrew Christison and Copyright (c) 2026 Dead Silicon, under the
same licence. The font is GNU Unifont (GPL-2.0-or-later with the font
embedding exception). SDL2 is under the zlib licence.
