/* Included by src/game/PathManager.cpp (its patch in port/patches). */

/* PC port: the search before this covers the first pieces of the path only.
 * The normal game starts six karts; the developers' set-up page starts
 * up to eight, and on some courses grid places 7 and 8 lie behind the
 * path's first node. Such a kart kept node -1, which is also the mark of
 * a free entry: the next kart took its entry, the course map found no
 * kart of the player and read through a null pointer
 * (clCrsDisp::UpdateMarkers). The pieces before the first node are tried
 * as well, and failing that the kart stands at node 0. */
static void PortStartNode(PathCursor &cursor, PathEntry *e, int slot, float *px, float *py, float *pz) {
    if (e->node < 0) {
        e->node = cursor.FindBestAhead(0, -8, -1, *px, *py, *pz, &e->distance);
        OSPanic(__FILE__, __LINE__, "port: kart entry %d starts at (%.0f, %.0f), outside the path's first pieces; node %d used",
                slot, *px, *pz, e->node < 0 ? 0 : e->node);
        if (e->node < 0) {
            e->node = 0;
            e->distance = 0.0f;
        }
    }
}

/* PC port: a client of a linked race times the laps in the host's
 * frames, not in its own. Its race clock is the host's, copied from each
 * frame it steps, and it moves only in a frame the host has stepped. On
 * the cabinet the two are the same frames. Over a longer way they are
 * not: the client starts its countdown before the host does (the port
 * evens out the start, netlink.c mkgp2pc_link_start_due), and it steps
 * the last frame again when the next one is late. Every such frame went
 * into its lap times, so a client's result came out later than the
 * host's (0.1 s at 50 ms there and back, up to 1.5 s with four copies and
 * lost datagrams; docs/port/census.md 72). */
static int PortLapClockMoved() {
    static float s_lapClock;
    if (g_gameMode == GAMEMODE_VS && !g_isCommHost) {
        int moved = g_raceTimeRemaining != s_lapClock;
        s_lapClock = g_raceTimeRemaining;
        return moved;
    }
    return 1;
}
