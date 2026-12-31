/* Called by the stubs link_census.py generates (build/pc-census/stubs.c) for
 * functions of the console's libraries that nothing here implements: the
 * first call of each is written to the log, so a run's log lists those the
 * game really uses. */
#include <stdio.h>

void mkgp2pc_stub_hit(int* seen, const char* func, const char* file, int line) {
  if (*seen) {
    return;
  }
  *seen = 1;
  fprintf(stderr, "stub: %s (%s:%d)\n", func, file, line);
}
