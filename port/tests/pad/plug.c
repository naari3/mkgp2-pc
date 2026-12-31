/* port/gfx/input_pad.c with SDL alone and its test controllers: one is
 * pulled out while its pedal is pressed and put back
 * (docs/port/interruptions.md). Built and run by hand:
 *   cc -w -I SDL_SOURCE/include -I port/platform/include port/tests/pad/plug.c \
 *      port/gfx/input_pad.c SDL_BUILD/libSDL3.a -lm -ldl -lpthread -o plug && ./plug */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mkgp2pc_pad_init(const char* const* names, int count, void (*fire)(int, bool));
void mkgp2pc_pad_start(void);
void mkgp2pc_pad_event(const SDL_Event* e);
void mkgp2pc_pad_poll(void);
int mkgp2pc_pad_script(const char* cmd);
unsigned mkgp2pc_wheel_vibration(int* level) { return *level = 0, 0; }

static const char* const s_names[] = {"accel", "brake", "item"};
static int s_down[3];
static void fire(int action, bool down) { s_down[action] = down; }

static char s_log[8192];
static int s_bad;
static void step(const char* cmd) {
  if (cmd != NULL) mkgp2pc_pad_script(cmd);
  for (int i = 0; i < 5; i++) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) mkgp2pc_pad_event(&e);
    mkgp2pc_pad_poll();
    SDL_Delay(5);
  }
}
static void want(const char* what, bool ok) {
  s_bad += !ok;
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
}

int main(void) {
  SDL_setenv_unsafe("MKGP2PC_PAD_TEST", "wheel,gamepad", 1);
  SDL_setenv_unsafe("MKGP2PC_PAD", "item=b0", 1);
  SDL_Init(SDL_INIT_EVENTS);
  mkgp2pc_pad_init(s_names, 3, fire);
  mkgp2pc_pad_start();
  step(NULL);
  step("vbt0=1");
  want("the wheel is used, its button presses", s_down[2] == 1);
  step("vout");
  want("pulled out: nothing stays pressed", s_down[2] == 0);
  step("v2bt0=1");
  want("the gamepad stands in for it", s_down[2] == 1);
  step("vin");
  want("the wheel is back: the gamepad's button is let go", s_down[2] == 0);
  step("vbt0=1");
  want("and the wheel is used again", s_down[2] == 1);
  step("vbt0=0");
  step("v2bt0=0");
  step("v2bt0=1");
  want("the gamepad no longer", s_down[2] == 0);
  step("v2bt0=0");
  step("v2out");
  step("vout");
  step("vbt0=1");
  want("none left: nothing pressed, no crash", s_down[2] == 0);
  step("v2in");
  step("v2bt0=1");
  want("another one than the lost: taken", s_down[2] == 1);
  printf(s_bad ? "FAILED: %d\n" : "PASS\n", s_bad);
  return s_bad != 0;
}
