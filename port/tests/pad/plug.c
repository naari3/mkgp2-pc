/* port/gfx/input_pad.c with SDL alone and its test controllers: one is
 * pulled out while its pedal is pressed and put back
 * (docs/port/interruptions.md). Built and run by hand:
 *   cc -w -I SDL_SOURCE/include -I port/platform/include port/tests/pad/plug.c \
 *      port/gfx/input_pad.c SDL_BUILD/libSDL3.a -lm -ldl -lpthread -o plug && ./plug
 * port/tools/device_check.py builds it for Windows. With "none": no test
 * controllers, and whatever this computer has (CI: nothing). */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mkgp2pc_pad_init(const char* const* names, int count, void (*fire)(int, bool));
void mkgp2pc_pad_start(void);
void mkgp2pc_pad_event(const SDL_Event* e);
void mkgp2pc_pad_poll(void);
int mkgp2pc_pad_script(const char* cmd);
bool mkgp2pc_pad_axes(float* steer, float* accel, float* brake);
unsigned mkgp2pc_wheel_vibration(int* level) { return *level = 0, 0; }
typedef struct { int position, spring, damper, vibration, running; } MkgpWheelForce;
unsigned mkgp2pc_wheel_force(MkgpWheelForce* out) { memset(out, 0, sizeof(*out)); return 0; }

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

int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "none") == 0) {
    float a = 0, b = 0, c = 0;
    int n = 0;
    SDL_Init(SDL_INIT_EVENTS);
    mkgp2pc_pad_init(s_names, 3, fire);
    mkgp2pc_pad_start();
    const Uint64 start = SDL_GetTicksNS();
    for (int i = 0; i < 100; i++) step(NULL);
    SDL_free(SDL_GetJoysticks(&n));
    printf("%d controllers, 500 polls in %.0f ms\n", n, (double)(SDL_GetTicksNS() - start) / 1e6);
    if (n == 0) want("no controller: no pedal, no wheel, nothing pressed", !mkgp2pc_pad_axes(&a, &b, &c) && s_down[0] + s_down[1] + s_down[2] == 0);
    printf(s_bad ? "FAILED: %d\n" : "PASS\n", s_bad);
    return s_bad != 0;
  }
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
