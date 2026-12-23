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

/*
 * The same kind, reached by distance instead of by name: card_pack and its
 * neighbours (src/game/PlayerDataCard.cpp) take the names of the card's
 * fields from PlayerData's first table plus a constant, where the image has
 * the string literals of the field tables in src/game/PlayerData.cpp. Each
 * goes into the input section the link script looks for
 * (port/tools/mwcc_data_layout.py), which puts it at the original distance.
 * Found by port/tools/anchor_census.py (lines marked MISSING).
 */
#define PLACED(sec, name) char name[] __attribute__((section("mw." #sec "." #name), aligned(4)))

PLACED(rodata, lbl_8039D9A4) = "APP-CODE";
PLACED(rodata, lbl_8039D9B0) = "CHECKSUM";
PLACED(rodata, lbl_8039D9BC) = "CAMERA-TAG";
PLACED(rodata, lbl_8039D9C8) = "LAST_CHARA_TAG";
PLACED(rodata, lbl_8039D9D8) = "LAST_KART_TAG";
PLACED(rodata, lbl_8039D9E8) = "TITLE-PARAM";
PLACED(rodata, lbl_8039D9F4) = "GET-ITEM-LIST";
PLACED(rodata, lbl_8039DA04) = "LAST-GET-ITEM";
PLACED(rodata, lbl_8039DA14) = "COIN_MILAGE_TAG";
PLACED(rodata, lbl_8039DA24) = "ITEMPACK-1";
PLACED(rodata, lbl_8039DCD0) = "PLAYCOUNT-TAG";
PLACED(rodata, lbl_8039DCE0) = "TA-RECORD-TA";
PLACED(rodata, lbl_8039DCF0) = "TA-RECORD-STG";
PLACED(rodata, lbl_8039DD00) = "TA-RECORD-CRS";
PLACED(rodata, lbl_8039DD10) = "TA-RECORD-DIR";
PLACED(rodata, lbl_8039DD20) = "TITLE-PARAM2";
PLACED(rodata, lbl_8039DD30) = "TA-RECORD-CLASS";
PLACED(rodata, lbl_8039DD40) = "TA-RECORD-CHARA";
PLACED(rodata, lbl_8039DD50) = "TA-RECORD-KART";
PLACED(rodata, lbl_8039DD60) = "LAST-CLEAR-CUP-CLASS-TAG";
PLACED(rodata, lbl_8039DD7C) = "LAST-CLEAR-CUP-URA-TAG";
PLACED(rodata, lbl_8039DD94) = "LIVE-TAG";
PLACED(rodata, lbl_8039DDA0) = "RANKIN-TAG";

/* The coin prompts of the yes/no window (clMnSelYes::DrawCredits in
 * src/game/clMnYesNoWindow.cpp reads them 0x148.. bytes after its first
 * table). Shift-JIS, as the game's text is (docs/port/text_encoding.md). */
PLACED(rodata, YesNoPool_string_803C26F0) = "\x81" "@\x83" "R\x83" "C\x83" "\x93" "\x82" "\xF0" "%d\x96" "\x87";  /* 　コインを%d枚 */
PLACED(rodata, YesNoPool_string_803C2700) = "\x81" "@\x83" "R\x83" "C\x83" "\x93" "\x82" "\xF0" "\x82" "\xA0" "\x82" "\xC6" "%d\x96" "\x87";  /* 　コインをあと%d枚 */
PLACED(rodata, YesNoPool_string_803C2714) = "\x81" "@%d00\x89" "~";  /* 　%d00円 */
PLACED(rodata, YesNoPool_string_803C2720) = "\x81" "@\x82" "\xA0" "\x82" "\xC6" "%d00\x89" "~";  /* 　あと%d00円 */
PLACED(rodata, YesNoPool_string_803C2730) = "\x81" "@ \x93" "\xFC" "\x82" "\xEA" "\x82" "\xC4" "\x82" "\xAD" "\x82" "\xBE" "\x82" "\xB3" "\x82" "\xA2";  /* 　 入れてください */
PLACED(rodata, YesNoPool_string_803C2744) = "\x81" "@Please insert";
PLACED(rodata, YesNoPool_string_803C2754) = "\x81" "@ %d coin(s)";
