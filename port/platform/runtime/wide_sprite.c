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
