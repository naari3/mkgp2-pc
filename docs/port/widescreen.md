# 16:9 display

## Picture and layout

`MKGP2PC_ASPECT=16:9` (any `W:H` wider than 4:3, up to 4:1; `16:10`, `21:9`)
turns the wide picture on. Unset or `4:3` is the picture as before, and the
default. The settings program has the item (表示 page).

- Window: height = 480 x `MKGP2PC_SCALE`, width = height x W / H rounded
  down and then up to an even number. `MKGP2PC_SCALE` takes fractions now:
  1 = 854x480, 1.5 = 1280x720, 2.25 = 1920x1080, 3 = 2560x1440.
- The 3D scene fills the whole width at the same vertical field of view
  (more is visible to the left and right). Culling follows.
- The 2D layer (HUD, menus, text) keeps its shape and its 4:3 layout in the
  middle of the screen and is clipped to that 4:3 area.
- Except while it moves across the left or right edge (2026-11-12, after
  the user's report that UI leaving towards the screen edge vanished in the
  middle of the screen): a 2D primitive that reaches beyond the edge of the
  4:3 area is moved outwards by (share of its width beyond the edge) x
  (width of a side area), so it is where the game put it while inside and
  just off the real screen when the game has it just off the 4:3 one. One
  that is as wide as the 4:3 picture is stretched instead, wherever it is.
  A primitive that has rested in the same place for more than 6 frames is
  clipped as before: layout pieces that rest across the edge (the left end
  of the title bars) would otherwise come apart.
- Whole-screen 2D (fades, the saved frame of transitions, full-width
  backgrounds and bars) is stretched over the full width. Tiled backgrounds
  (the star pattern behind the menus) get their edge columns repeated out to
  the sides.
- Scenes whose background is neither (a 3D model, or pieces that do not
  form a grid) show the clear colour, usually black, at the sides.

Code: `port/gfx/gx_shim.cpp` ("Wide picture"), `port/gfx/video_aurora.c`
(`wide_frame`, window size), wrapped names in `port/tools/link_census.py`.
No game source is changed and there is no source patch.

How it works, in one paragraph: Aurora's viewport policy "stretch" spreads
the game's 640x480 over the wide frame buffer. Every projection the game
sets while its viewport is the full screen is then narrowed in x by
`k = (width / height) / (4 / 3)` about the centre, which puts the undistorted
4:3 picture in the middle; since nothing clips the 3D scene at the 4:3
edges, it continues into the side areas. The camera is not touched, so
`GXProject` positions (rival face markers) still match the 2D layer. The
game's culling frustum gets its aspect multiplied by `k` (wrapper around
`CameraFrustum::Build`). 2D primitives are held back until complete, classified by
their horizontal extent, and sent with the stretched or the narrowed
projection. `GXGetProjectionv` and `GXGetScissor` answer with the game's own
values.

Checked (2026-11-12, 32-bit Linux, Xvfb with software GL, a recorded play
session replayed in both shapes and compared frame by frame at 24 points:
class, character, cup and course selection, a full Yoshi Park race):
4:3 output unchanged; 16:9 menus centred with the star background filling
the sides; race in 16:9 with the HUD in the middle.

Native Windows 10 build 19045, RTX 5070 Ti, D3D12, i686 build 8f2898e7:
replay the Mario Cup grid at scale 1 with 4:3 and then 16:9. The client grew
from 640x480 to 854x480. Mario and the start arch kept their height and centre
position within each picture. More hillside on the left and another billboard
on the right came into view. Both HUD settings gave the same wide framing.

Replay the same Yoshi Grand Prix race at 16:9 with
`MKGP2PC_WIDE_HUD=center` and then `edge`. At retrace 19986 (lap 1, elapsed
37.799 s), the left edge of the driver portrait moved from about x=130 to
x=23, and the right edge of the speedometer from about x=747 to x=854.
The timer and item box moved left; the rank, lap and map moved right. The
kart stayed in the same place and the HUD lettering kept its size.

Known gaps:

- (Fixed 2026-12-30, see "Texture copies" below.) In the race, a black
  area showed at a side, mostly lower left on Yoshi Park, and large black
  areas during the goal camera there. It was not missing ground and not the
  culling: it was the road's kart shadow lookup at frame buffer widths
  that are not whole multiples of 640 (854x480).
- Sliding elements made of several pieces (the title bar swinging in) can
  show a piece apart from the rest for a few frames, because each primitive
  is moved by its own share; and a piece that comes to rest across the edge
  goes back to its clipped place when it stops.
- The HUD is not moved to the screen edges (option C below).
- (Looked at 2027-01-01, `port/tools/item_shots.py`.) Every item of a race, used and
  striking the player, in 16:9 beside 4:3: the effects that darken, tint or cover the
  screen reach the real edges. One did not: the blur of a boost (the last
  picture drawn again in four quads round a hole in the middle, `clScreenEffect.cpp`
  `ScreenTableQuad`) had its upper and lower quads stretched and its left and right
  ones at the 4:3 edges, so two vertical seams stood there at each boost.
  Quads sent in one `GXBegin` are now all stretched when one of them is as wide as the picture.
- Draws that reach the renderer as display lists under an orthographic
  projection (HSD-drawn 2D) are centred and clipped but never stretched.
- `MKGP2PC_RESIZABLE=1`: the factor follows the window's shape every frame,
  so any shape works in principle (narrower than 4:3: 4:3 with bars above
  and below); resizing itself still crashes on Windows (build.md).

`MKGP2PC_TRACE_WIDE=1` prints how each held-back primitive was classified.

The rest of this file is the survey written before the implementation.

---

## Menu screens at the screen edges (2026-11-13)

Asked for by the user ("各種メニューのUIも16:9化させたい"). With the same
setting as the race HUD below (`wide_hud=edge`), the parts of a menu screen
that belong to its corners go out to the real edges; the middle (the
choices, the info panel, the button hints) keeps its 4:3 place and shape.
With `center` nothing changes.

- Sprites carry no names and no grouping (`SpriteHandle.cpp` draws a
  flat list), so the corner parts are told by **resource id**, the number
  of the picture a sprite shows, which is the same in every run.
  `port/patches/src/game/SpriteHandle.cpp.patch` makes `SpriteHandle::DrawDefault`
  say which sprite it is about to draw (`mkgp2pc_wide_sprite`,
  `mkgp2pc_wide_sprite_res`); the next primitive begun takes it
  (`sWideRes`), and `menu_shift` in `gx_shim.cpp` decides:

  | part | resource ids | goes |
  | --- | --- | --- |
  | title bar: body in 10 pixel slices, right end | 6263, 6262 | left |
  | whatever lies with half its area or more on the bar (title text 688x, a cup's logo) | any | left, with the bar |
  | countdown timer (ring 6177..6191, base 6207, TIME 6208, digits) | 6177..6229, only right of the middle | right |
  | CREDIT(S) and its digits | 7520..7526, only right of the middle | right |

  A moved part is moved by the full width of a side area and drawn with
  the scissor open, as the HUD is.
- Not done by position alone, on purpose: a glow around the first choice
  of the round select rests across the left 4:3 edge, and the item panels
  before a race reach to 20 pixels from the right edge; both belong to
  the middle.
- Seen (Linux, replay): class, character, cup and round select of the
  Grand Prix flow, the screen before a race. Not seen: card screens, name
  entry, time attack and versus menus, results, continue, the test menu.
  Where those use the same bar, timer and CREDIT pictures they follow;
  anything else stays in its 4:3 place. `MKGP2PC_TRACE_WIDE=1` prints
  `wide: sprite 0 res <id>` after each sprite's primitive to find more.
- Trap met on the way: a source patch that does not compile drops the whole
  unit from the link without stopping the build (`NOT BUILT:` in the build
  output, reason in `build/pc-gfx/<unit>.abi-error`); every sprite was a
  stub then and the menus were black.

## Race HUD at the screen edges (2026-11-12)

Asked for by the user: at 16:9, choose whether the race UI stays where it
is at 4:3 or moves out into the side areas; no choice at 4:3.

- `MKGP2PC_WIDE_HUD=edge` moves it out; unset or `center` keeps the 4:3
  place, which stays the default (it is what the option did until now, and
  the arcade layout). ini key `[settings] wide_hud=center|edge` (launcher,
  port menu). While the game runs: `mkgp2pc_wide_hud_set(int)` /
  `mkgp2pc_wide_hud_get()` in `gx_shim.cpp`, effective from the next frame.
  At 4:3 the setting does nothing.
- What counts as HUD: everything the game draws inside `HudManager::DrawMasked` (the
  HUD manager's draw; time, laps, rank, map, coins, speed, character
  panel, and its pop-ups) and `ItemSelect::DrawHud` (the item
  box). Both are wrapped. Found with `MKGP2PC_WIDE_STACK=<retrace>`, which
  prints the call stack of every 2D primitive of that frame. Marks that
  follow karts and overlay effects come from `HomingReticle::Draw` and are not
  moved, so they stay on what they point at.
- How far: by the centre of each primitive. Up to 50 pixels (of 640) from
  the middle of the screen it stays (countdown, GO, messages); from 110
  pixels on it moves by the full width of a side area, so the 4:3 edge
  lands on the screen edge; a ramp in between. At rest the HUD is all
  outside 110 pixels (left group ends at x = 201, right group starts at
  478), so every panel moves as one piece.
- Known limit: something of the HUD that rests or passes between 50 and
  110 pixels from the middle and is made of several primitives would be
  pulled apart a little. Not seen.

## Census of screen-space drawing (2026-11-12)

Asked for by the user after the dash effects were found cut at the 4:3
edge: instead of fixing effects one at a time, every way the game draws in
screen space is listed here with the rule that applies to it. The rules
work on what is drawn (its extent on the screen), not on which effect it
is, so an effect that was never seen is still covered if it comes through
one of these paths.

Tool: `MKGP2PC_WIDE_CENSUS=1` prints, for every place that sets a
projection, what was drawn under it (a line when first seen, the table
every 1000 retraces; addresses are offsets from the load address, look
them up with `nm -n`). `MKGP2PC_TRACE_WIDE=1` prints every 2D primitive and
display list with its extent and the retrace.

### Who sets a projection

| Set by | Kind | What is drawn under it | Wide picture | Seen in a run |
|---|---|---|---|---|
| `setupNormalCamera` (HSD camera) | perspective, whole screen | the 3D scene: course, karts, demo scenes | widened, culling follows | yes |
| `GXStateSaver::Restore` (the scene's projection put back after 2D) | perspective, whole screen | 3D effects and particles drawn by game code, as primitives and display lists | widened like the scene | yes |
| `SpriteHandle_Begin2D` (`SpriteHandle.cpp`, sprite and glyph layer) | 2D, whole screen | menus, HUD, text, backgrounds, fades | 2D rules below | yes |
| `OverlayView_Setup` (from `clFlowNamcam.cpp`, `clCSSceneAttract.cpp`, `clEzMenu.cpp`, `clEzNamCam2.cpp`, `HomingMarker.cpp`) | 2D, whole screen | the overlay of a race: sprites, and models as display lists (the tunnel and rays of a dash) | 2D rules below, display lists included | yes |
| `ScreenProjection` (`clScreenEffect.cpp`) | 2D, whole screen | scene transitions: the saved frame, the roulette | 2D rules below | yes |
| `DisplayContext::Flush` | 2D, whole screen | boot and service text | centred, clipped (its vertices are not floats, so the rules do not look at it) | boot only |
| `DrawColoredQuad`, `clCSPartsNamco::Draw` and its sibling (`clCSSceneAttract.cpp`) | 2D, whole screen | coloured quads and texture fade panels | 2D rules below | no |
| `clTestMode.cpp` | 2D, whole screen | card creation pages | 2D rules below | no (no card in the runs) |
| `DbgMenu.cpp` | 2D | debug menu | centred | no |
| `setupOffscreenCamera`, `HSD_ShadowStartRender`, `DrawNamCamImage` | part of the frame buffer | kart shadow image, pictures rendered for textures | not touched | yes |

### 2D rules (whole-screen 2D projection)

In the order they are tried, per primitive (a quad, a triangle, a whole
strip) or per display list:

1. Edge tile of a grid (three or more equal quads in a row, at most a
   quarter of the picture wide): drawn again outwards. Menu star pattern.
2. As wide as the 4:3 picture or wider, wherever it is: stretched over the
   whole width. Fades, saved frames, bands, and the dash model (2.5 units
   wide, it overfills the arcade screen too).
3. Part of a row: consecutive quads of the same height that continue each
   other from the left edge to the right edge. Whole-screen images cut
   into textures are drawn like this (640 = 512 + 128). Stretched together.
   Found in the census: the band of cup and round select, the background of
   the screen before a race.
4. Moving and reaching beyond the left or right edge: moved outwards (see
   above).
5. Everything else: its shape and place in the centred 4:3 picture,
   clipped at its edges.

Rules 1 and 3 need the neighbours. The quads of the frame before give them, and
so that the first frame is right too, every piece of a row and every edge tile
found is remembered by its picture's resource id and its left and right edge
(`sRowPieces`, `sTilePieces` in `gx_shim.cpp`). The few whose left piece is drawn
first are written there from the start; a course picture (ids 2666 to 2773, 512 pixels at
the left edge) is always a row. Before this (2027-01-01) a band that opens, which has a new height in
every game frame, was 4:3 wide in every other picture, and a page was for its first picture.

`MKGP2PC_TRACE_WIDE=late` prints whatever was drawn in one way in one frame and in
another way in the next at the same place. In the Grand Prix, time attack, challenge, result, card and
test screens nothing is left; in the attract loop one page (5229, 5230) is, for one
picture while it slides in.

Single pictures with a rule of their own, by resource id:

| ids | what | rule |
|---|---|---|
| 2653, 2654 | checkerboard of the first title page | its two outer columns on each side again further out |
| 2655 | the curtain behind that logo | stretched always |
| 2656 to 2663 | the drivers' portraits over the attract demos | moved out to the real edge |
| 2623 | Mario of the title page | in his place, not cut at the 4:3 edge |

A sprite parked wholly outside the 4:3 picture stays outside (rule 4 put it back after
it had rested for six frames; its border was a thin upright line right of the
course select).

`MKGP2PC_TRACE_WIDE=gap` prints sprites side by side with less than one pixel of 640x480 between
them. The logo of the first title page is two sprites half a pixel apart, which is between two
pixels at scale 1 and was a dark line through the logo from scale 2, at 4:3
too. The right one now reaches the left one (`mkgp2pc_sprite_out`, not at scale 1). The other pairs
found are not parts of one picture, or are transparent there.

### What this does not reach

- A 3D effect that the game sizes to the edges of the 4:3 view (something
  fixed in front of the camera) cannot be told apart from scenery by the
  wide code. The game's sources were read for them on 2027-01-01 and four
  were repaired, see "Effects in front of the camera" below.
- 2D that touches one edge only and rests there (title bars, HUD panels):
  rule 5, so it ends at the 4:3 edge. Deliberate: these are layout, and
  stretching a panel that is 26 pixels over the edge distorts it.
- A whole-screen effect made of pieces that are not a row (left and right
  halves at different heights, a frame of four borders) would stay
  centred. None seen.

### Effects in front of the camera

Placed in 3D by the camera's own 4:3 aspect, so they ended at the 4:3 edges
in every build before 2027-01-01. Their patches read `mkgp2pc_view_wide` (1
at 4:3, set by `mkgp2pc_wide_frame`; `port/platform/runtime/wide_sprite.c`):

| Effect | Where | Repair |
|---|---|---|
| The black fade at the start and end of the challenge demos and the attract demos | `DebugDraw_ScreenFill` (`miyazakishare.cpp`) | as wide as the picture |
| Snow in Wario's colosseum, long round | `clWCSnow.cpp` | the flakes wrap at the 4:3 edges: drawn again one view to the left and right, so the density stays and there is no seam |
| Embers of Bowser's castle in the challenge demo and challenge game | `DemoVfx.cpp` | the same |
| The turning rings of the kart roulette | `clScreenEffect.cpp` | the model grows with the picture, so it reaches the corners as it does at 4:3 |
| Confetti of the podium, the challenge result and the opening demo | `ConfettiField.cpp` | the pieces start across the 4:3 view: each is drawn again one view to the left and right |
| The blurred onlookers in front of the podium | `clCSPartsPlatform.cpp` | ten pictures, the outer two cut at the 4:3 edges: four of them are drawn again over the cuts and beyond |

Inside the 4:3 area the fade, snow, embers and confetti are the same to the
pixel as before, and at 4:3 all six are. Read and found right: lens flare, rain on the screen,
the face drawing items, the fireball, the sprites placed by a world point.

Whole-screen copies and quads: the frame copied every frame
(`g_backupBufferTexture`, for the fade, the shake, the roulette and the
backdrop of the port's menu), the kart shadow (480x480), the camera photo.
Looked at with `item_shots.py --what screen` at scale 1, 1.4, 1.7 and 2.25, with and
without `MKGP2PC_MSAA=4`, `MKGP2PC_SSAA=2` and the hires folder, and with the window
set to 1333x751, 700x600 and 1400x500 in the middle of each effect
(`MKGP2PC_RESIZABLE=1`, Linux): no seam and no shift. When the window's
shape changes during a fade or shake, the HUD of the copy made before is seen beside
the new one until the effect ends. The pale 140 x 60 rectangle in the middle of
the roulette is the game's own (a hole in its frame of four quads).

### Seen and not seen

Seen in replays on Linux (recorded session, Yoshi Park, no card): attract
logo and demo, class, character, cup and round select, the screen before a
race, countdown, race HUD, the dash panel effect.

Seen on 2026-12-30 (Linux, Xvfb, software rendering; `wide_hud` center),
two copies at 16:9 and 4:3 driven through the control port with the same
inputs and their windows captured with `import`: the attract loop with its
demo races, the Grand Prix selection screens, a whole race on the
automatic driver with the item button pressed every few seconds (items
used and hit, the blocking item pictures, spins, a coin pickup), the goal
tunnel, the podium, the title won, the coin tally, "new round added", the
continue screen, the test menu's pages, and a time attack from the course
screen through the race to the record and name entry. Later the same
day: two linked copies through the entry screen ("現在の参加者"), the
versus selection screens, a versus race, its podium and coin tally; with
the card unit on, the card questions, card creation, name entry, the card
data page, a race, the item won, the "coins until the next prize" popup,
continue and GAME OVER; and the ending (developers' scene list,
`flow=19,0`): credits, course pictures, the kart parade, "Produced by".
Apart from the faults below, everything at 16:9 showed what 4:3 shows
with the scene continued at the sides. The frame of the card data page reaches from one
edge to the other at 16:9 while its contents keep their 4:3 places: it is
a row in the sense of rule 3, as intended.

Fixed then:

- The title bar of the class and character select came apart while it
  flew in and out: it is drawn turned, in 10 pixel slices, beyond the left
  edge, and the rule for things moving across an edge moved each slice by
  its own share, so single slices stood in the left side area. At
  `wide_hud=center` the bar and what lies on it are now clipped at the
  4:3 edge like any resting part (`title_bar_part` in `gx_shim.cpp`).
- The dimmed band behind the item panels before a race (resource 6061,
  ten tiles of 64 pixels) ended at the right 4:3 edge: the rightmost tile
  is drawn after the fourth, and the tile rule only looked at the quads
  drawn just before and after. It now looks for the neighbour anywhere in
  the frame.
- The light curtain over the time attack course screen (resources 7838
  and 7839, four pieces from the left edge to the right one) showed a
  lighter band at the right, from the 4:3 edge out: its last piece was
  taken both as part of the row (stretched with the others) and as an edge
  tile (repeated outwards), so it was drawn twice there. A piece of a row
  is no longer taken as a tile.

- Black road at 854x480 (16:9 at scale 1), on Yoshi Park lower left
  during the race and over large parts of the picture during the goal
  camera, inside the 4:3 part too. See "Texture copies" below.

Fixed later the same day, in a pass at the user's settings (16:9 at
scale 2.25, 1920x1080, high-resolution textures on; Linux only):

- The first frame of every screen with the star background (the "card
  cannot be used" notice, the cup screen, the coin tally, the continue
  question) showed the 4:3 part with black sides: the tile rule knew the
  grid only from the frame after. An edge quad is now taken for a tile at
  once when what is already drawn in the frame shows it (a neighbour of
  the same size next to it, or the same column one row up or down with
  such a neighbour), or when an earlier frame had a tile in that place
  (the coin tally's grid is ten columns drawn from the left, so its left
  end has no neighbour yet when it is drawn). Stepping into the notice
  frame by frame, its first frame is now covered to the edges; a second
  pass at the user's settings found no black sides on any screen. With
  `MKGP2PC_FAST` (the cloud runs draw two frames a second) the very first
  star screen after the start can still show its left side black in its
  first drawn frame. Before, the black sides were one frame at normal
  speed and half a second under `MKGP2PC_FAST`.
- A window made narrower than 4:3 (resizing on Linux, or with
  `MKGP2PC_RESIZABLE=1`) got the 4:3 picture stretched to its height
  (800x800: everything a third too tall). While the window is not wider
  than 4:3 the picture now keeps its shape with bars above and below
  (the rendering library's "fit"), and it goes back to the wide picture
  when the window is wider again. Checked at 800x800, 1000x800, 640x480,
  700x900, 1280x720, 2000x600 and back to 854x480.

Known, not changed: a whole-screen image cut into two textures (the
background of the screen before a race, resources 2764 and 2765) is
recognised as a row only from its second frame, so its first frame shows
at 4:3 with black sides (one frame, 1/60 s).

The start (accelerating off the line, the start dash) was seen at 16:9
too, without faults.

Also seen at 854x480 on 2026-12-30 (Linux), with the card unit answering
with errors through the control port's `cardfault` (control.md): a read
error ("係員を呼んでください。カードが詰まりました。E53"), no card in the
dispenser ("カードがありません。"), a write error at the end of the game
("データを正しく保存できませんでした。E52"), and a game that writes the
card without error (no screen of its own: continue declined, GAME OVER,
card ejected). With two linked copies, one killed at the start of a race:
the other shows "係員を呼んでください 通信エラーが発生しました". All are
text on black, centred, and look as at 4:3. No screen is left that no run
has looked at.

### Texture copies

The road materials draw the kart shadow image as a second texture
(census.md, kart shadows): each frame the game draws the karts' shadow
models into the left 480x480 of the frame buffer, copies that square into
a texture (`GXSetTexCopySrc(0, 0, 480, 480)`, `GXCopyTex`) and maps it onto
the road from above; road beyond the square's edge takes the edge texels.
The rendering library maps a copy's source rectangle, given in 640x480
units, outwards to whole pixels. At 854x480 the square's right edge is at
pixel 640.5, so the copy took 641 columns; column 640 has its centre
outside the square, the game's draws never reach it, and it still held the
previous frame's picture, mostly black. Road whose shadow coordinates fall
right of the square (behind and beside the camera, and much of the goal
camera's view) repeated that column and came out black. It appeared only
at that size: 768, 816, 888 and 960 wide at height 480, 1280x720 and
1920x1080 put the edge on a whole pixel, and 4:3 at scale 1 is 640 wide.
A run at 4:1 showed the ground in the same place, which first suggested
culling; widening or narrowing the culling frustum (`MKGP2PC_WIDE_CULL`)
and switching the occluders off changed nothing, and a frame's dumped draw
commands redrawn by hand covered the area: the geometry was there.

`__wrap_GXSetTexCopySrc` (`gx_shim.cpp`) now narrows a copy's rectangle by
one unit where an edge would fall on half a pixel or less, so that the copy
ends on a pixel the game drew; the copy keeps its size (stretched by one or
two pixels). Rectangles that map to whole pixels, and so every copy at 4:3
scale 1, 1280x720 and 1920x1080, are passed on unchanged. Checked on Linux:
Yoshi Park at 854x480, the goal camera (30 pictures) and the stretch with
the black wedge (11 pictures), no black left.


# Survey (2026-11-11)

Question: what does it take to show the PC port in 16:9 instead of the
arcade's 4:3? This is a reading of the sources (mkgp2-pc `2502a6b`, Aurora
`f77492f`). **Nothing here has been built or run yet**; items marked
"unverified" need a run to confirm.

Factor used below: `k = (16/9) / (4/3) = 4/3`. A 4:3 picture centred in a
16:9 frame takes the middle 75 % of the width; each side strip is 12.5 %.


## 1. What exists today

| Layer | State | Where |
|---|---|---|
| Window | fixed 640x480 at start | `port/gfx/video_aurora.c` (`config.windowWidth/Height`) |
| Aurora frame buffer | follows the window's pixel size; the game's 640x480 viewport and scissor values are "logical" and are scaled to it | `lib/gx/gx.cpp` `map_logical_viewport`, `map_logical_scissor` |
| Aurora aspect policy | `AURORA_VIEWPORT_FIT` (default): the content frame buffer keeps 4:3 and is centred in the window. `AURORA_VIEWPORT_STRETCH`: the frame buffer takes the window's aspect, logical 640x480 covers all of it | `AuroraSetViewportPolicy`, `port/extern/aurora/include/dolphin/gx/GXAurora.h` |
| EFB copies | source rectangles are logical too and are scaled the same way | `lib/dolphin/gx/GXFrameBuffer.cpp` |

So a wide window today gives a 4:3 picture with bars (FIT), and one call
(`AuroraSetViewportPolicy(AURORA_VIEWPORT_STRETCH)`) gives a stretched,
fat picture. Neither needs game changes. A true 16:9 picture is "STRETCH,
then undo the stretch in the game's projections".

Resizing or maximising the window currently crashes inside the rendering
library (open, other thread), so a first version should start the window at
a 16:9 size (1280x720) rather than rely on resizing.

## 2. Game side: where the picture's shape is decided

### 3D (perspective)

Every perspective projection goes through the HSD camera object
(`src/sysdolphin/baselib/cobj.c`); game code never calls `MTXPerspective`
itself except `DrawNamCamImage.cpp` (camera photo, drawn to a texture).

- The aspect is a field of the camera (`projection_param.perspective.aspect`),
  loaded from the camera description in each scene's archive
  (`HSD_CObjLoadDesc` -> `HSD_CObjSetPerspective`). Camera animation has
  tracks for eye, interest, roll, fov, near, far, and none for aspect.
- The race re-sets the projection once at scene start with the camera's own
  aspect read back (`clCamera::GetPerspective` -> `clCamera::SetPerspective`, 12
  callers: race, time attack, VS, the challenge modes). Nobody passes a
  literal aspect.
- The value stored in the archives is unverified (expected 4/3; print
  `HSD_CObjGetAspect` once at run time).

### Culling

The game culls with its own view frustum, four side planes built from
`tan(fovy / 2)` and the camera's aspect: `CameraFrustum::Build`
(`Cull_SphereInFrustum.cpp`), called from `Scene3D_Init`,
`clCamera::SetPerspective` and `clCamera::SetFarClip`, all with
`HSD_CObjGetAspect(cobj)`. Course objects, karts (`KartDriver::Render`),
effects (`DrawEffectPool_Draw`) and the occluder tests all use this one
frustum (`SphereInViewFrustum`).

Consequence: if only the projection matrix is widened (what an emulator
widescreen hack does), objects pop in and out inside the side strips. If the
camera's aspect itself is widened, projection and culling follow together.
This is the main reason to change the camera rather than the matrix.

What decides that something is not drawn, read in the code (2027-01-02):

- this frustum, for everything in 3D: course boxes (`BBox::Visible`), map
  objects (`clModel::InView`), karts, items, coins, effects. The port widens
  it with the picture (`__wrap_Build__13CameraFrustumFffff`);
- occluders: quads in the world, independent of the picture's shape;
- zones by the camera's position: `ZoneVisibility` (course joints of the
  Wario, Pac-Man, Bowser and Rainbow cups), the model masks of
  `clModelMgr::Draw`, `CourseEnvironment`.

Looked at in the running game at 16:9: the same Grand Prix race in two
or three copies side by side, one as it is, one with the frustum three times
as wide and no occluders, one with every zone shown; their pictures compared
every 40 frames (16 for the zones of cups 3 and 5) over both courses of
all eight cups, both directions. The frustum and the occluders leave nothing
out at the sides; what differs is arrows and waterfalls that only move while
in view. The zones hide a few distant pieces at the sides (and in the middle,
as on the cabinet); no gap shows, and showing them puts floors seen through
walls, towers from behind and the sky of the other half of Rainbow Road into
the picture. They are left as they are.

### 3D point to screen position

`clCamera::ProjectPoint` (`Scene3D.cpp`, `GXProject` with the current
projection and viewport) gives 640x480 screen coordinates for a world point.
Three users: the rival face marker (`clEnemyFace.cpp`)
and two in `HomingMarker.cpp`. When the 3D is wide and the 2D
layer is not, the result has to be converted
(`x' = 320 + (x - 320) * k`) or these markers drift away from their karts
toward the centre.

### 2D (orthographic)

All 2D is drawn in a 640x480 coordinate space through a handful of set-up
functions:

| Set-up | Ortho box | Used for |
|---|---|---|
| `SpriteHandle_Begin2D` (`SpriteHandle.cpp`) | constants `lbl_806D6DBC..C8` | sprite layer: HUD, menus |
| `DisplayContext.cpp` | 0..640 x 0..480 | text |
| `clTPLLoad.cpp` | constants | overlays |
| `clCSSceneAttract.cpp` (3 places) | 0..640 x 0..480, and 0..608 x -23..448 | scene panels |
| `clScreenEffect.cpp` | +-320 x +-240 | screen transitions (uses the saved frame) |
| `clTestMode.cpp`, `DbgMenu.cpp` | +-320 x +-240 | card page, debug menu |
| HSD cameras of ortho/frustum type (`OrthoCam.cpp`) | from data | 2D-like scenes drawn as models |

`640.0f` / `0x280` appears 184 times in 41 game files: positions are
absolute everywhere, there is no layout layer to re-anchor.

The art is 4:3: menu backgrounds, the title, result screens are 640x480
pictures. They cannot fill 16:9 without stretching or new art.

### Whole-screen copies and effects

- `BootDispatcher.cpp` and `BootDispatcher.cpp` copy the whole 640x480 frame into
  `g_backupBufferTexture`; `clScreenEffect.cpp` draws it back in three
  places (scene transitions, kart roulette overlay).
- HSD shadow: drawn in a corner of the frame buffer and copied out
  (`shadow.c`; already limited to 480x480 by the port, see `gx_shim.cpp`).
  Must be left alone by any widescreen correction.
- `DrawNamCamImage.cpp`, `clTestMode.cpp`, `tobj.c`: render to
  texture with their own viewports. Also to be left alone.
- Fades, flashes and the item effects that are meant to cover the view are
  2D quads of exactly 640x480. With a centred 2D layer they leave the side
  strips uncovered. How many such effects there are is unverified; they
  have to be found by playing.

## 3. Options

### A. Stretch everything

STRETCH policy and a 16:9 window. No game change. Everything is 33 % too
wide. Useful only as a first check that the policy and a 1280x720 window
work.

### B. Wide 3D, 4:3 2D layer in the centre (recommended first step)

1. Window 1280x720 (or the desktop size), STRETCH policy.
2. Camera aspect times `k` where the camera is loaded (wrap
   `HSD_CObjLoadDesc`, or `HSD_CObjSetPerspective` called from it): the
   picture gains width at the same vertical field of view, and the culling
   frustum follows because it reads the same field.
3. 2D: every orthographic projection gets its x scaled by `1/k` about the
   centre, in the port's `GXSetProjection` wrapper (already wrapped in
   `gx_shim.cpp`). Shapes stay correct; the HUD sits in the middle 75 %.
4. `clCamera::ProjectPoint`: convert x as above.
5. Exemptions: draws whose viewport is not the full 640x480 (shadow image,
   camera photo, card page) are not corrected.
6. Whole-screen quads (fades, saved-frame transitions, view-blocking
   effects): widen to the full frame, one by one as they are found.
7. Menus and other scenes without a race camera: keep the whole picture
   4:3 in the centre with black bars (correct both 3D and 2D by `1/k`),
   switched by "is a race scene active". Their backgrounds are 4:3 art.

All of it fits in mkgp2-pc: `port/gfx/gx_shim.cpp` wrappers
(`GFX_WRAPPED` / `GAME_WRAPPED` in `port/tools/link_census.py`) plus at
most a few `port/patches/`. Nothing goes to mkgp2-decomp.

Pitfalls seen in the source:

- `GXGetProjectionv` / `GXGetViewportv` are used to save and restore state
  (`SpriteHandle.cpp`, `DisplayContext.cpp`, `clTPLLoad.cpp`) and by
  `clCamera::ProjectPoint`. A wrapper that alters the matrix on the way in must
  hand back the game's own values on the way out, or the correction is
  applied twice.
- Changing the camera's stored aspect is stable against the game's
  read-back-and-set at scene start; multiplying in a getter instead would
  compound.
- The dump tool's item shadow record assumes a 640x480 picture
  (`gx_shim.cpp`).
- The aspect should be taken from the frame buffer's real size
  (`aurora_get_window_size`), so that other shapes (16:10, 21:9) come for
  free once resizing is safe.

Size: small. Steps 1 to 5 are a few dozen lines; 6 and 7 are found and
fixed while playing.

### C. HUD anchored to the screen edges

After B: move the left HUD groups (position, lap, minimap ...) to the left
edge and the right groups to the right edge instead of keeping them in the
centre block. There is no layout layer, so this is per element: either a
rule in the sprite set-up by x range (fragile) or patches at each HUD
group's draw. Cosmetic; worth deciding after seeing B.

### D. Wide menus

Needs new or extended background art, or stretching. Not recommended.

## 4. Recommendation

B, with the race in 16:9 and everything else 4:3 centred, as an option that
can be switched off (environment variable or key; 4:3 stays the default
until it has been looked at on a real screen). Then decide on C.

Open points to settle with a run: the aspect value in the archives; that
STRETCH with a 1280x720 window is stable on Windows; the list of
whole-screen 2D effects in a race.
