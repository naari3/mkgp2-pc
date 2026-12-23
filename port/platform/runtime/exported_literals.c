/*
 * Objects the matching build gets from compiler-generated literals.
 *
 * In the image these are string and float literals of one translation unit
 * ("@361" and the like) that another unit refers to by address. The matching
 * build makes that work by giving the literal a global name after the
 * compile (symbols.txt). A host compiler keeps its literals to itself, so
 * the names would stay undefined and the stub generator would fill them with
 * zeros: wrong for all of these. They are written out here instead, with the
 * bytes of the image (addresses in the names).
 *
 * How to find new ones after an upstream merge: docs/port/upstream_sync.md,
 * "Lost data".
 */
#include <stdint.h>

/* src/game/TaMode_FrameUpdate.cpp: the names of two classes, used by the
 * type_info objects in src/game/autodata/sdata_806CF198.c. */
char lbl_80321F9C[] = "clGameTimeAttack";
char lbl_80321FB0[] = "clGameWorld";

/* The base list of clGameTimeAttack's type_info (0x8040F0A4): one base,
 * clGameWorld at offset 0, then the null entry. */
extern const char* GameModeBase_RTTI_806CF1A0[2];
void* sdata_806CEFE0_data_8040F0A4[3] = { GameModeBase_RTTI_806CF1A0, 0, 0 };

/* include/game/C7Mtx44Inline.h (identity matrix of src/game/MathLib.c). */
const float lbl_806D592C = 0.0f;
const float lbl_806D5930 = 1.0f;
