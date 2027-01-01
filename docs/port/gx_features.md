# What the game asks of GX, and what it gets here

The console's graphics chip has many features; the port draws through Aurora,
which turns the chip's command stream into shaders. This page goes through
the features the game really uses and says for each whether the picture is
the console's. Written 2026-12-31, for Aurora at `f77492f`.

"The console" below means the documented behaviour of the chip (the SDK
sources in `src/dolphin/gx`, public documentation, and facts, not code, from
emulators). Nothing here was compared with a cabinet's own picture.

## How the use was counted

- `port/tools/gx_state_census.py` decodes the drawing states in the list of
  prepared pipelines (`port/gfx/package/initial_pipeline_cache.db`, filled by
  long plays of every course and screen): 1,266 different states.
- `port/tools/gx_play.py` plays any course, challenge game, the selection
  screens or the attract loop and keeps the GX commands and the picture of
  chosen frames; `gx_state_census.py --fifo` sums up the register values of
  such frames.

```sh
python3 port/tools/gx_play.py gp ch attract --iso THE.iso --menus --jobs 4
python3 port/tools/gx_state_census.py --fifo build/gx_play
python3 port/tools/gx_state_census.py --find "fog"      # which states have it
```

Recorded this way: the attract loop for 24,000 frames (one in 900), the
selection screens of grand prix and time attack, and two or three moments of
each grand prix course and each challenge game.

## Differences found and fixed

**The sun's lens flare was never drawn.** Mario Highway by day and at dusk,
Waluigi Stadium and one attract scene have a `clLensFlare`: rings and
spots along the line from the sun through the middle of the picture. The game
draws it only while nothing covers the sun, and finds that out by reading
the depth of the pixel at the sun's place (`GXPeekZ`, `ZProbe.cpp`) after
each frame. Aurora has no `GXPeekZ`, the port had an empty function, the
depth stayed 0 ("something very near covers it"), and the flare faded out in
the first eight frames of every race. Now the point's depth is
copied out of the frame buffer after the frame's last draw and handed to the
game when it arrives (`GXPeekZ` in `port/gfx/gx_shim.cpp`,
`port/gfx/dawn_peek_z.cpp`). It arrives two or three frames later than on
the console, so the flare's fading in and out (eight frames) starts that much
later. Direct3D 12 gives the same depths (in software, in CI: [`gfxtest.md`](gfxtest.md)). It works with MSAA too, which Aurora's own function for this does
not. `MKGP2PC_PEEK_Z=0` brings the old picture back for comparisons. The
OpenGL back end cannot read depth, so there the flare stays off (it is used
only when neither Direct3D nor Vulkan works).

**The other players' photos in a linked game.** With a camera the game takes
the player's photo, draws the framed part and copies it from the frame buffer
into memory (`DrawNamCamImage`); in a linked game it sends those bytes to the
other cabinets, which show the photo in that player's icon. Aurora keeps
such a copy as a texture on the graphics card, so this copy of the game
showed its own photo, but the memory it sent from was never written. The
photo is now also worked out in memory (`port/platform/camera/photo.c`).

Trying it brought up a second fault: a linked game with cameras on ended in
the communication error screen at the photo. The game deals out the network
board's receive buffer among the other cabinets at power-on
(`TCPConn_InitBuffers`), by the number this cabinet has then; the port gives
the number when a network game starts. Whoever became cabinet 2 had no part
for cabinet 1, so those messages came in at the start of the buffer, where
the camera's pictures come in too, and were overwritten. The buffer is now
dealt out again once the number is known (`clFlowTitle.cpp.patch`).

`port/tools/photo_check.py` plays two linked copies with two different
pictures through the photo into the race: no communication error, and both
photos are the same on both copies. See "Privacy" in
[`camera.md`](camera.md): the photo now does reach the other players.

The two were the only places where the program itself reads what was drawn:
the game has four `GXCopyTex` calls (the photo; the still picture behind the
pause and test screens, the shadow, HSD's image copy), and only the photo's
memory is read by anything but a texture. Nothing else reads the
frame buffer (`GXPeekARGB`, `GXReadPixMetric`, the bounding box are not
used).

## Feature by feature

| Feature | How the game uses it | Here |
|---|---|---|
| Primitives | triangles, strips, fans, quads; no lines, no points | same |
| Vertex data | floats, some 8- and 16-bit with shifts, direct and by index, matrix index per vertex | same |
| TEV | 1 to 5 stages, add and subtract, no bias, scale 1 (colour also 2), konst colours and alphas, swap tables that pick one channel; no compare operations | Same formula, worked in floating point: the chip rounds to 8 bits after every stage, so a channel can differ by 1 of 255 per stage |
| Registers past 0..255 | 551 stages do not clamp; in 20 states (fog on, two alphas added) the last alpha can pass 255 | Same: wraps round as on the chip |
| A stage reading a texture that is switched off | 64 states | same (white) |
| Lighting | colour: up to 7 lights, diffuse clamped, spot and distance attenuation; second channel: specular; alpha lights without attenuation; ambient from register or vertex | same formulas, worked in floating point: 3 of 255 apart at most with the lights of 736 recorded frames ([`tev_check.md`](tev_check.md)) |
| Texture coordinates | from texture coordinates, normals (normalised) and positions, 2x4 and 3x4 matrices (once, in the dash's screen blur, 3x4 from a texture coordinate: the divisor is 1), second matrix | Same. Aurora leaves out the division by the third coordinate for 2x4 matrices with a second matrix; in every recorded draw that coordinate is 1 |
| Bump mapping, indirect textures, Z textures | not used | - |
| Alpha test | `> 0` (twice, with and / or), a few states "always" | Same: the alpha is rounded to 8 bits first |
| Place of the depth test | after texturing whenever the alpha test is on, before it otherwise | Aurora ignores the setting and always behaves as "after"; with the settings above there is no difference |
| Depth test and write | lequal, always, off | Same. Depth is a 32-bit float here, 24 bits there: fewer flickering surfaces. Measured with the depth cut to the chip's 24 bits (census.md 109): 16 of 1.3 million pixels differ in a middling race picture, 186 at most; where they make a patch, far windows or a far road break up into stripes with 24 bits and are whole here |
| Blending | none; srcalpha with 1-srcalpha, one, srcalpha; one/one; one/zero | same |
| Logic operations, constant destination alpha | not used (one state with colour write off) | - |
| Fog | linear, perspective; range adjustment off; DK, KP and DN cups | Same since 2027-01-01; before, distant fog was too dense ([`tev_check.md`](tev_check.md)) |
| Culling | back faces, none | same |
| Texture formats | CMPR, RGBA8, RGB5A3, RGB565, IA4, IA8, I4, C4 and C8 with palettes | Same decoding, CMPR with the chip's own blend weights and its half-tone transparent colour |
| Texture filters | linear, but for two textures drawn without mip levels (one of them the dash's screen blur); mip levels with bias -4 to +3.97, 2x and 4x anisotropy | Same settings; 2 and 4 samples along the far road since 2027-01-01, 8 and 16 before. At a higher resolution than the console's a larger level is chosen, as it should be. Which level a given slant gets is the PC driver's rule, up to half a level from the chip's ([`texture_check.md`](texture_check.md)) |
| Frame buffer format | RGB8 with 24-bit Z in every frame, so alpha is not stored and dithering does nothing | same (8 bits a channel) |
| Copies to textures | RGB565 640x480 (still picture), a 4-bit one for the shadow, 480x480 here instead of 512x512 (see the head of `gx_shim.cpp`) | Shadow: cut to 4 bits as on the chip. Still picture: kept at 8 bits a channel instead of 5/6/5, so slightly smoother than the console |
| Copy to the display | vertical filter `0 0 21 22 21 0 0`, gamma 1.0, one line to one line | Aurora ignores filter and gamma. This filter mixes only samples of the same line, all equal without anti-aliasing, so it changes nothing, and gamma 1.0 is none |
| The picture's own format | the copy to the display stores brightness for every pixel and colour for every second one (4:2:2) | Full colour for every pixel. Worked out on eight race pictures at 640x480: 91 to 95 % of the pixels within 3 of 255, 1 to 3 % off by more than 16, all at sharp edges between strong colours, which on the cabinet run into each other sideways by about a pixel. Left as it is: hardly to be seen, and the sharper picture is what the higher resolution is for |
| Frame buffer reads | `GXPeekZ` for the lens flare | see above |

## Left as they are, and why

- **Rounding inside the TEV and the lighting.** The chip works in whole
  numbers. The differences are at most a few of 255 in a channel, cannot be
  seen, and the shaders are Aurora's. Measured for every state:
  [`tev_check.md`](tev_check.md).
- **The still picture's 5/6/5 bits.** The console's picture has faint bands
  in gradients there; the PC's does not. Not visible in motion, and better.
- **Where a pixel is sampled.** The chip samples at 7/12 of a pixel, a PC at
  1/2. An edge can fall one pixel further at 640x480; at the resolutions
  people play in it is below a pixel.
- **The lens flare's two or three frames of delay.** Waiting for the
  graphics card would cost more frame time than the whole of the game's
  code.
- **`GXSetZCompLoc`, the copy filter, copy clamp, copy gamma** are ignored by
  Aurora. Should a later upstream change or a mod use them, this page's table
  says what to look at; `gx_state_census.py --fifo` shows it.
