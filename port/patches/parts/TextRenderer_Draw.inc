/* Included by src/game/TextRenderer_Draw.cpp (its patch in port/patches). */

/* PC: this function is given two kinds of text. Card names are 16-bit codes
 * (native words here). The game also hands it ordinary Shift-JIS char strings
 * (course names, prompts), which are the same bytes as 16-bit codes on the
 * console only. PORT_WORD reads the word at the cursor either way, and
 * PortMisses counts the characters the glyph table does not have under one
 * reading; the reading with fewer is the text's. Equal counts: a card name
 * has no one-byte character, so a text that has one under the native
 * reading is a char string (docs/port/text_encoding.md). */
#define PORT_WORD(p, bytes) \
    ((bytes) ? (unsigned short)(((const unsigned char *)(p))[0] << 8 | ((const unsigned char *)(p))[1]) \
             : *(const unsigned short *)(p))

static int PortMisses(const char *text, int bytes, int *narrow) {
    const char *p;
    int misses = 0;
    int i;
    *narrow = 0;
    for (p = text; *p; ++p) {
        unsigned short word = PORT_WORD(p, bytes);
        if (word & 0x8000) {
            if (p[1] == 0) {
                return misses + 1;
            }
            for (i = 0; i < 654; ++i) {
                if (word == sGlyphTable[i].code) {
                    break;
                }
            }
            misses += i == 654;
            ++p;
        } else if (*p != '\n') {
            for (i = 654; i < 739; ++i) {
                if ((unsigned char)*p == sGlyphTable[i].code) {
                    break;
                }
            }
            misses += i == 739;
            ++*narrow;
        }
    }
    return misses;
}

/* PC port: the port's own screens draw with the game's characters
 * (port/platform/ui/gameui.c); the table is local to this unit. */
extern "C" CharEntry *mkgp2pc_glyph_table(void) { return sGlyphTable; }

static int PortIsCharString(const char *text) {
    int narrowBytes, narrowNative;
    int asBytes = PortMisses(text, 1, &narrowBytes);
    int asNative = PortMisses(text, 0, &narrowNative);
    return asBytes < asNative || (asBytes == asNative && narrowNative > 0);
}
