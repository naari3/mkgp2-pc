/* Included by src/game/dnBress.cpp (its patch in port/patches). */

/* port: the original reads past g_dnBressSmokeOrigin (2 points) into
 * g_dnBressSmokeEnd, and past g_dnBressSmokeEnd (10 floats) into the next
 * .rodata bytes: on the console that is the class name "clDNBress", read
 * as the floats 0x636C444E and 0x42726573 (4.3583535e21, 60.599071). Here
 * the objects need not lie that way (the bytes after the table are 0, so
 * the second smoke box was 60 units shorter in z). The same reads by
 * index: point 2 and 3 of the origins are points 0 and 1 of the ends, and
 * the two floats past the ends are the console's bytes. */
static inline float SmokeEndPast(unsigned int bits) {
    union { unsigned int u; float f; } v;
    v.u = bits;
    return v.f;
}
Vec g_dnBressSmokeSpread[2] = {
    { g_dnBressSmokeEnd[6] - g_dnBressSmokeEnd[0], g_dnBressSmokeEnd[7] - g_dnBressSmokeEnd[1],
      g_dnBressSmokeEnd[8] - g_dnBressSmokeEnd[2] },
    { g_dnBressSmokeEnd[9] - g_dnBressSmokeEnd[3], SmokeEndPast(0x636C444Eu) - g_dnBressSmokeEnd[4],
      SmokeEndPast(0x42726573u) - g_dnBressSmokeEnd[5] }
};
