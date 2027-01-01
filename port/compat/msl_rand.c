/* The game's rand() and srand(): its C library's (MSL), 15 bits a call.
 *
 * The game scales the result by 1/32767 everywhere (Rand_RangeInt,
 * Rand_RangeFloat in src/game/MathLib.cpp, through Rand15 in
 * src/game/Rand.cpp). The host's rand() gives 31 bits on Linux, so a
 * "random index 0..2" came out in the thousands and the first landing
 * effect of a race read far outside a three-entry table (census section
 * 56). Same generator as MSL's (src/MSL_C/rand.c is the arcade program's
 * own copy), so a race seeded with a number draws the numbers it draws on
 * the cabinet.
 *
 * Defined under the plain names, so the game's calls bind to them; the link
 * keeps the names out of the dynamic symbol table so that the host
 * libraries go on using their own (port/tools/link_census.py).
 */
unsigned long mkgp2pc_rand_next = 1; /* also read by the frame trace (control.c) */

int rand(void) {
  mkgp2pc_rand_next = (mkgp2pc_rand_next * 1103515245 + 12345) & 0xFFFFFFFFul;
  return (int)((mkgp2pc_rand_next >> 16) & 0x7FFF);
}

void srand(unsigned int seed) {
  mkgp2pc_rand_next = seed;
}
