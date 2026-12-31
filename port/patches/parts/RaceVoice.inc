/* Included by src/game/voice/RaceVoice.cpp (its patch in port/patches). */

/* PC port: the tables "entry at each rank" are read without a check, and a
 * race with fewer karts than ranks asked for (the developers' set-up page,
 * "enemy max 00" to 01) has nobody there. Such a rank gets an entry that
 * takes part in nothing instead of a null pointer. */
static RaceEntry s_mkgp2pcNobody;
static RaceEntry *RaceVoice_FindByRankOrNobody(int rank) {
    RaceEntry *entry = RaceVoice_FindEntryByPlayer(rank);
    if (entry == 0) {
        for (unsigned k = 0; k < sizeof s_mkgp2pcNobody; ++k) ((unsigned char *)&s_mkgp2pcNobody)[k] = 0;
        s_mkgp2pcNobody.id = -1;
        entry = &s_mkgp2pcNobody;
    }
    return entry;
}
