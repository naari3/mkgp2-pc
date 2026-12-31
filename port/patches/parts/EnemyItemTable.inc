/* Included by src/game/EnemyItemTable.cpp (its patch in port/patches). */

/* port: the table has 159 entries and the callers let item numbers up to
 * 0x114 through; an item the normal game never puts on this path (the
 * developers' race set-up page offers them all) read the data behind the
 * table as a steering action number.  Such an item gets entry 0 (no
 * reaction) and a line in the log. */
static int mkgp2pc_entry(int idx)
{
    if (idx < 0 || idx >= 159) {
        OSPanic(__FILE__, __LINE__, "port: item %d has no entry in the hit reaction table (159 entries), treated as 0", idx);
        return 0;
    }
    return idx;
}
/* The accessors below this line of the source index this instead. */
static const struct {
    __typeof__(g_enemyItemTable[0]) &operator[](int idx) const { return g_enemyItemTable[mkgp2pc_entry(idx)]; }
} s_mkgp2pcCheckedTable = {};
#define g_enemyItemTable s_mkgp2pcCheckedTable
