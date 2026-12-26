/*
 * GXEnd on PC.
 *
 * The SDK header (include/dolphin/gx/GXGeometry.h) defines GXEnd as an
 * empty inline function; Aurora's GXVert.h (read in place of the SDK's with
 * MKGP2PC_GFX, see GXVert.h beside this file) declares it as a function of
 * its own. A unit that reads the SDK header first gets the empty one and
 * the later declaration agrees with it; a unit that reads GXVert.h first
 * does not compile ("static declaration follows non-static",
 * clCSSceneAttract.cpp since 2026-12-26). Such a unit gets the SDK's empty
 * function under another name, and its calls go there, as every other
 * unit's do: the renderer does not rely on the game calling GXEnd
 * (port/gfx/gx_shim.cpp).
 */
#if defined(MKGP2PC_GFX) && defined(_DOLPHIN_GX_GXVERT_H_) && !defined(GXEnd)
#define GXEnd mkgp2pc_sdk_GXEnd
#endif
#include_next <dolphin/gx/GXGeometry.h>
