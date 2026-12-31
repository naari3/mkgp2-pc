/* Loaded into the game by crash_together.sh: four threads that write to a
 * bad address together as soon as the file `die_now` is there. */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char* program_invocation_short_name;
static pthread_barrier_t s_together;

static void* die(void* where) {
  while (access("die_now", F_OK) != 0) {
    usleep(500);
  }
  pthread_barrier_wait(&s_together);
  *(volatile int*)where = 1;
  return 0;
}

__attribute__((constructor)) static void start(void) {
  const char* game = getenv("CRASH_TOGETHER");
  pthread_t t;
  if (game == 0 || strcmp(program_invocation_short_name, game) != 0) {
    return; /* `timeout`, a shell */
  }
  pthread_barrier_init(&s_together, 0, 4);
  for (int i = 0; i < 4; i++) {
    pthread_create(&t, 0, die, (void*)(size_t)(0x10 + 0x10 * i));
  }
}
