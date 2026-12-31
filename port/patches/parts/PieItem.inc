/* Included by src/game/PieItem.cpp (its patch in port/patches). */

/* PC port. main.dol keeps radius[] at 0x2C(r1) and inverse at 0x58(r1), so
 * radius[11] and [12] (Waluigi, Mametchi) are inverse.m[0][0] and [0][1].
 * Only the first frame (ITEM_STEP_SETUP) writes them. On later frames the
 * words hold what the calls before this tick left there: the ticks of the
 * items in the lower slots and their animations, all called from
 * TickActiveItems at the same depth, or before them the rest of the game's
 * frame. That depends on which items are about, so it cannot be told from
 * the code. A GUESS: the first frame's two values stay for the pie's whole
 * time on the face (docs/notes/original_bugs.md, docs/port/census.md 91). */
static struct { ItemObject *item; float cell[2]; } s_portStaleRadius[16];
static void PortKeepStaleRadius(ItemObject *self, const float *cells) {
    int at = 0;
    for (int i = 0; i < 16; i++) {
        if (s_portStaleRadius[i].item == self) { at = i; break; }
        if (s_portStaleRadius[i].item == 0) at = i;
    }
    s_portStaleRadius[at].item = self;
    s_portStaleRadius[at].cell[0] = cells[0];
    s_portStaleRadius[at].cell[1] = cells[1];
}
static void PortStaleRadius(ItemObject *self, float *out) {
    out[0] = out[1] = 0.0f;
    for (int i = 0; i < 16; i++) {
        if (s_portStaleRadius[i].item == self) {
            out[0] = s_portStaleRadius[i].cell[0];
            out[1] = s_portStaleRadius[i].cell[1];
            return;
        }
    }
}
