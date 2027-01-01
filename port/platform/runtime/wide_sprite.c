/* The sprite the game is about to draw (pool index, resource id), written
 * by the patched src/game/SpriteHandle.cpp and read by the rendering side
 * for the wide picture (port/gfx/gx_shim.cpp). Defined here so that builds
 * without rendering link too. */
int mkgp2pc_wide_sprite = -1, mkgp2pc_wide_sprite_res;

/* How much wider than the cabinet's 4:3 view the 3D picture is (gx_shim.cpp;
 * 1 at 4:3 and without graphics). Effects the game places in front of its
 * camera and sizes to the 4:3 view read it (docs/port/widescreen.md). */
float mkgp2pc_view_wide = 1.0f;

/* For such an effect whose pieces have a place 0..1 across the 4:3 view and
 * wrap there: whether the copy of a piece `side` views to the side (-1, 0,
 * 1), at x, can be seen. A twentieth of a view is left for its size. */
int mkgp2pc_view_copy(float x, int side) {
  const float out = (mkgp2pc_view_wide - 1.0f) * 0.5f;
  return side == 0 || (out > 0.0f && x > -out - 0.05f && x < 1.0f + out + 0.05f);
}

/* The logo of the title's first page is two sprites with half a pixel of the
 * game's 640x480 between them. That falls between two pixels there and was a
 * dark line through the logo in a larger picture: how far the left edge of
 * the right sprite (2650) goes out to meet the other. 0 at scale 1
 * and without graphics: the drawing stays main.dol's (docs/port/widescreen.md). */
int mkgp2pc_close_gaps = 0;
float mkgp2pc_sprite_out(int corner) {
  return mkgp2pc_close_gaps && mkgp2pc_wide_sprite_res == 2650 && corner < 2 ? 0.51f : 0.0f;
}
