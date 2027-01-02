/*
 * Game controllers and racing wheels as the cabinet's controls
 * (docs/port/controller.md).
 *
 * The cabinet's wheel and pedals are potentiometers read through the JVS
 * board's analog channels; the keyboard can only give them all or nothing.
 * A controller's axes give the positions in between: this file reads one
 * SDL joystick each frame and hands video_aurora.c the wheel position
 * (-1 .. 1) and the two pedals (0 .. 1), plus button presses as the same
 * actions the keys have.
 *
 *   MKGP2PC_PAD=off                      no controller
 *   MKGP2PC_PAD="device=G29;steer=a0;accel=a2~;brake=a3~;item=b0,b4;range=30"
 *
 * Entries are separated by ';'. What is not named keeps its default.
 *   device=<text>   the controller whose name contains the text (letter case
 *                   ignored), or #<n> for the n-th one listed in the log.
 *                   Default: the first wheel, else the first gamepad, else
 *                   the first joystick.
 *   steer=<axis>    the wheel
 *   <action>=<source>[,<source>...]   an action of MKGP2PC_KEYS (accel,
 *                   brake, item, cancel, coin, left, right, ...). For accel
 *                   and brake an axis gives the pedal's position; anywhere
 *                   else an axis counts as pressed beyond half its travel.
 *                   Nothing after '=' leaves the action without a source.
 *   deadzone=<n>    percent of the steering axis around its centre that
 *                   counts as centre (default 10, wheels 0)
 *   range=<n>       percent of the steering axis' travel that is full lock
 *                   (default 100; a 900 degree wheel set to 30 turns like
 *                   the cabinet's 270 degree one)
 *   curve=<x>       how the wheel's position follows the axis beyond the
 *                   deadzone: position = travel ^ x. 1 (default) is a
 *                   straight line; 2 gives finer control around the centre
 *                   (a stick at half its travel turns a quarter), 0.5 the
 *                   other way. 0.2 .. 5
 *   pedalcurve=<x>  the same for the accelerator and the brake (default 1)
 *   pedalrange=<n>  percent of a pedal's travel that is the floor (default
 *                   100; for one that does not reach the end of its axis)
 *   player=<n>      without device=: take the n-th controller of the default
 *                   order (wheels, then gamepads, then joysticks, each in
 *                   the log's order) instead of the first, so that copies
 *                   of the game on one PC (two cabinets) each take their
 *                   own. Default MKGP2PC_PAD_PLAYER, which the launcher
 *                   sets to the copy's number (1 for the first game it
 *                   starts, 2 for the second, ...), else 1
 *   background=0    the controller counts only while the window has the
 *                   focus. Default 1: it drives its copy also when another
 *                   window has the focus, as each cabinet's wheel does
 *   rumble=<n>      percent of the controller's vibration (default 100, 0 =
 *                   none): what shakes the cabinet's wheel (kerbs,
 *                   landings, bumps) runs the controller's motors instead
 *   force=<n>       percent of the cabinet wheel's motor on a wheel with
 *                   force feedback (default 0 = off): the pull back to the
 *                   centre, the damping, the shakes, and where the game
 *                   holds the wheel (docs/port/controller.md, "Wheel
 *                   force"). Nothing changes on a controller without it.
 *                   MKGP2PC_PAD_FORCE_TEST=1 writes what would be sent to
 *                   the log instead (no wheel needed)
 * A source is
 *   a<n>            joystick axis n, its whole travel: lowest value =
 *                   released (pedal) or left (wheel)
 *   a<n>~           the same, the other way round
 *   a<n>+  a<n>-    only the upper / lower half of the axis from its centre
 *                   (two pedals sharing one axis, a stick pushed forward)
 *   b<n>            joystick button n
 *   h<n>u h<n>d h<n>l h<n>r   a direction of hat n
 *   leftx lefty rightx righty lefttrigger righttrigger   (with ~ + - too)
 *   a b x y back start guide leftshoulder rightshoulder leftstick rightstick
 *   dpup dpdown dpleft dpright
 *                   the named axis or button of a controller SDL knows the
 *                   layout of
 * Numbers are SDL's; the log lists every controller with its counts at
 * start, and MKGP2PC_PAD_LOG=1 prints each axis and button as it changes.
 *
 * Until the controller has been touched (a button, or an axis moved by more
 * than a seventh of its travel) it gives nothing, so that a script
 * (MKGP2PC_SCRIPT) is not disturbed by one that merely lies there.
 *
 * MKGP2PC_PAD_TEST=wheel|gamepad adds a controller made of nothing (an SDL
 * virtual joystick: wheel = 4 axes, 12 buttons, 1 hat) that the script
 * commands vax<n>=<value>, vbt<n>=<0|1> and vhat<n>=<bits> (vout, vin: pulled out, put back) move: the only
 * way to try this without hardware. A list (wheel,gamepad) adds several;
 * v2ax<n>=, v2bt<n>=, v2hat<n>= move the second, and so on.
 */
#include <SDL3/SDL.h>

#include <ctype.h>
#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mkgp2pc/triforce.h>

enum { SRC_NONE, SRC_AXIS, SRC_BUTTON, SRC_HAT, SRC_GP_AXIS, SRC_GP_BUTTON };
enum { AX_WHOLE, AX_REVERSED, AX_UPPER, AX_LOWER };
typedef struct {
  unsigned char kind;
  unsigned char mode; /* axes: AX_*; hats: SDL_HAT_* bit */
  short index;
} Source;

#define MAX_ACTIONS 40
#define SOURCES 4
enum { CTL_STEER = MAX_ACTIONS, CONTROLS };

static Source s_map[CONTROLS][SOURCES];
static bool s_given[CONTROLS]; /* named in MKGP2PC_PAD: no default */
static bool s_held[MAX_ACTIONS];
static const char* const* s_names;
static int s_actions, s_accel = -1, s_brake = -1;
static void (*s_fire)(int action, bool down);

static bool s_off, s_log, s_ready, s_used;
static char s_wanted[128]; /* device= */
static int s_deadzone = -1, s_range = 100, s_pedalRange = 100;
static float s_curve = 1.0f, s_pedalCurve = 1.0f;
static SDL_Joystick* s_joy;
static SDL_Gamepad* s_gamepad;
static SDL_JoystickID s_id;
/* A controller that was pulled out (or whose battery was changed) is taken
 * again when it comes back, also when another one stood in for it: SDL
 * lists it last then, so the default order alone would give it to nobody,
 * or this copy the controller of a second one. */
static SDL_GUID s_guid;    /* the kind in use */
static SDL_GUID s_lostGuid;
static bool s_lost;
static SDL_JoystickID s_back; /* the one to take, whatever the order */
#define VIRTUALS 4
static SDL_Joystick* s_virtual[VIRTUALS];
static int s_rumble = 100;
static int s_force; /* force= percent, 0 off */
static bool s_forceOn; /* the opened controller takes the commands */
static int s_player; /* player= (0: MKGP2PC_PAD_PLAYER, else 1) */
static bool s_background = true;
static float s_rest[3]; /* steer, accel, brake when the controller was opened */
static bool s_restKnown;
static void force_open(void);
static void force_close(void);

static int find_action(const char* name, size_t len) {
  if (len == 5 && strncmp(name, "steer", 5) == 0) {
    return CTL_STEER;
  }
  for (int i = 0; i < s_actions; i++) {
    if (strlen(s_names[i]) == len && strncmp(s_names[i], name, len) == 0) {
      return i;
    }
  }
  return -1;
}

static bool parse_source(const char* text, Source* out) {
  char name[32];
  size_t len = strlen(text);
  int mode = AX_WHOLE;
  char* stop;
  memset(out, 0, sizeof(*out));
  if (len == 0 || len >= sizeof(name)) {
    return false;
  }
  strcpy(name, text);
  if (name[0] == 'h' && isdigit((unsigned char)name[1])) {
    long n = strtol(name + 1, &stop, 10);
    int bit = *stop == 'u' ? SDL_HAT_UP : *stop == 'd' ? SDL_HAT_DOWN : *stop == 'l' ? SDL_HAT_LEFT
              : *stop == 'r' ? SDL_HAT_RIGHT : 0;
    if (bit == 0 || stop[1] != 0 || n > 255) {
      return false;
    }
    out->kind = SRC_HAT;
    out->mode = (unsigned char)bit;
    out->index = (short)n;
    return true;
  }
  if (name[0] == 'b' && isdigit((unsigned char)name[1])) {
    long n = strtol(name + 1, &stop, 10);
    if (*stop != 0 || n > 1023) {
      return false;
    }
    out->kind = SRC_BUTTON;
    out->index = (short)n;
    return true;
  }
  if (len > 1 && (name[len - 1] == '~' || name[len - 1] == '+' || name[len - 1] == '-')) {
    mode = name[len - 1] == '~' ? AX_REVERSED : name[len - 1] == '+' ? AX_UPPER : AX_LOWER;
    name[--len] = 0;
  }
  if (name[0] == 'a' && isdigit((unsigned char)name[1])) {
    long n = strtol(name + 1, &stop, 10);
    if (*stop != 0 || n > 1023) {
      return false;
    }
    out->kind = SRC_AXIS;
    out->mode = (unsigned char)mode;
    out->index = (short)n;
    return true;
  }
  SDL_GamepadAxis axis = SDL_GetGamepadAxisFromString(name);
  if (axis != SDL_GAMEPAD_AXIS_INVALID) {
    out->kind = SRC_GP_AXIS;
    out->mode = (unsigned char)mode;
    out->index = (short)axis;
    return true;
  }
  SDL_GamepadButton button = mode == AX_WHOLE ? SDL_GetGamepadButtonFromString(name) : SDL_GAMEPAD_BUTTON_INVALID;
  if (button != SDL_GAMEPAD_BUTTON_INVALID) {
    out->kind = SRC_GP_BUTTON;
    out->index = (short)button;
    return true;
  }
  return false;
}

static void set_sources(int control, const char* list) {
  int n = 0;
  memset(s_map[control], 0, sizeof(s_map[control]));
  while (*list != 0) {
    char one[32];
    size_t len = strcspn(list, ",");
    Source src;
    snprintf(one, sizeof(one), "%.*s", (int)len, list);
    if (!parse_source(one, &src)) {
      if (len != 0) fprintf(stderr, "MKGP2PC_PAD: unknown source '%s'\n", one);
    } else if (n < SOURCES) {
      s_map[control][n++] = src;
    }
    list += len;
    if (*list == ',') list++;
  }
}

static void parse_settings(void) {
  const char* p = getenv("MKGP2PC_PAD");
  if (p != NULL && (strcmp(p, "off") == 0 || strcmp(p, "0") == 0)) {
    s_off = true;
    return;
  }
  while (p != NULL && *p != 0) {
    char item[160];
    size_t len = strcspn(p, ";");
    snprintf(item, sizeof(item), "%.*s", (int)len, p);
    p += len;
    if (*p == ';') p++;
    char* eq = strchr(item, '=');
    if (eq == NULL) {
      if (item[0] != 0) fprintf(stderr, "MKGP2PC_PAD: unknown entry '%s'\n", item);
      continue;
    }
    *eq++ = 0;
    if (strcmp(item, "device") == 0) {
      snprintf(s_wanted, sizeof(s_wanted), "%s", eq);
    } else if (strcmp(item, "deadzone") == 0) {
      s_deadzone = atoi(eq) < 0 ? 0 : atoi(eq) > 90 ? 90 : atoi(eq);
    } else if (strcmp(item, "player") == 0) {
      s_player = atoi(eq) < 1 ? 1 : atoi(eq) > 8 ? 8 : atoi(eq);
    } else if (strcmp(item, "force") == 0) {
      s_force = atoi(eq) < 0 ? 0 : atoi(eq) > 100 ? 100 : atoi(eq);
    } else if (strcmp(item, "rumble") == 0) {
      s_rumble = atoi(eq) < 0 ? 0 : atoi(eq) > 100 ? 100 : atoi(eq);
    } else if (strcmp(item, "background") == 0) {
      s_background = atoi(eq) != 0;
    } else if (strcmp(item, "curve") == 0 || strcmp(item, "pedalcurve") == 0) {
      float x = strtof(eq, NULL);
      x = !(x >= 0.2f) ? (x > 0.0f ? 0.2f : 1.0f) : x > 5.0f ? 5.0f : x;
      if (item[0] == 'c') {
        s_curve = x;
      } else {
        s_pedalCurve = x;
      }
    } else if (strcmp(item, "pedalrange") == 0) {
      s_pedalRange = atoi(eq) < 1 ? 1 : atoi(eq) > 100 ? 100 : atoi(eq);
    } else if (strcmp(item, "range") == 0) {
      s_range = atoi(eq) < 1 ? 1 : atoi(eq) > 100 ? 100 : atoi(eq);
    } else {
      int control = find_action(item, strlen(item));
      if (control < 0) {
        fprintf(stderr, "MKGP2PC_PAD: unknown entry '%s'\n", item);
      } else {
        s_given[control] = true;
        set_sources(control, eq);
      }
    }
  }
}

static void set_default(const char* action, const char* list) {
  int control = find_action(action, strlen(action));
  if (control >= 0 && !s_given[control]) {
    set_sources(control, list);
  }
}

/* What a controller does when MKGP2PC_PAD does not say. */
static void default_map(bool gamepad) {
  for (int i = 0; i < CONTROLS; i++) {
    if (!s_given[i]) {
      memset(s_map[i], 0, sizeof(s_map[i]));
    }
  }
  if (gamepad) {
    set_default("steer", "leftx");
    set_default("accel", "righttrigger");
    set_default("brake", "lefttrigger");
    set_default("item", "a,start");
    set_default("cancel", "b");
    set_default("coin", "back");
    set_default("card", "y");
    set_default("left", "dpleft");
    set_default("right", "dpright");
  } else {
    /* a plain joystick: the stick, forward to go; wheels differ too much to guess */
    set_default("steer", "a0");
    set_default("accel", "a1-");
    set_default("brake", "a1+");
    set_default("item", "b0");
    set_default("cancel", "b1");
    set_default("coin", "b2");
    set_default("card", "b3");
  }
}

static bool name_has(const char* name, const char* part) {
  size_t n = strlen(part);
  for (; name != NULL && *name != 0; name++) {
    if (SDL_strncasecmp(name, part, n) == 0) {
      return true;
    }
  }
  return false;
}

/* Two copies on one PC: each says which controller it drives, so that the
 * other does not take it in place of one that was pulled out. */
#ifdef _WIN32
__declspec(dllimport) void* __stdcall CreateMutexA(void*, int, const char*);
__declspec(dllimport) int __stdcall CloseHandle(void*);
__declspec(dllimport) unsigned long __stdcall GetLastError(void);
static void* s_claim;
static void* claim(SDL_JoystickID id, bool* others) {
  const char* path = SDL_GetJoystickPathForID(id);
  char name[64];
  Uint32 h = 2166136261u; /* FNV-1a */
  *others = false;
  if (path == NULL) {
    return NULL;
  }
  for (const char* p = path; *p != 0; p++) {
    h = (h ^ (unsigned char)*p) * 16777619u;
  }
  snprintf(name, sizeof(name), "Local\\mkgp2pc-pad-%08x", (unsigned)h);
  void* m = CreateMutexA(NULL, 0, name);
  *others = m != NULL && GetLastError() == 183; /* ERROR_ALREADY_EXISTS */
  return m;
}
static bool taken_elsewhere(SDL_JoystickID id) {
  bool others;
  void* m = claim(id, &others);
  if (m != NULL) CloseHandle(m);
  return others;
}
#else
static bool taken_elsewhere(SDL_JoystickID id) { return (void)id, false; }
#endif

static void close_device(void) {
#ifdef _WIN32
  if (s_claim != NULL) CloseHandle(s_claim);
  s_claim = NULL;
#endif
  for (int i = 0; i < s_actions; i++) {
    if (s_held[i]) {
      s_held[i] = false;
      s_fire(i, false);
    }
  }
  force_close();
  if (s_gamepad != NULL) SDL_CloseGamepad(s_gamepad);
  if (s_joy != NULL) SDL_CloseJoystick(s_joy);
  s_gamepad = NULL;
  s_joy = NULL;
  s_id = 0;
  s_restKnown = false;
}

static void open_device(bool list) {
  int count = 0;
  SDL_JoystickID* ids = SDL_GetJoysticks(&count);
  int pick = -1, rank = -1;
  int ranks[64];
  for (int i = 0; ids != NULL && i < count; i++) {
    const char* name = SDL_GetJoystickNameForID(ids[i]);
    bool wheel = SDL_GetJoystickTypeForID(ids[i]) == SDL_JOYSTICK_TYPE_WHEEL;
    bool pad = SDL_IsGamepad(ids[i]);
    int r = wheel ? 2 : pad ? 1 : 0;
    if (list) {
      fprintf(stderr, "pad: #%d '%s'%s\n", i + 1, name != NULL ? name : "?", wheel ? " (wheel)" : pad ? " (gamepad)" : "");
    }
    if (s_wanted[0] == '#') {
      r = atoi(s_wanted + 1) == i + 1 ? 3 : -1;
    } else if (s_wanted[0] != 0) {
      r = name_has(name, s_wanted) ? 3 : -1;
    }
    if (s_lost && s_back == 0 && taken_elsewhere(ids[i])) {
      r = -1;
    }
    if (i < 64) {
      ranks[i] = r;
    }
    if (r > rank) {
      rank = r;
      pick = i;
    }
  }
  if (s_wanted[0] == 0 && s_player > 1) {
    /* the s_player-th of the order: wheels, gamepads, joysticks */
    int seen = 0;
    pick = -1;
    for (int r = 2; r >= 0 && pick < 0; r--) {
      for (int i = 0; i < count && i < 64 && pick < 0; i++) {
        if (ranks[i] == r && ++seen == s_player) {
          pick = i;
        }
      }
    }
    if (pick < 0 && list) {
      fprintf(stderr, "pad: player %d: only %d controller%s found, so this copy has none\n", s_player, seen,
              seen == 1 ? "" : "s");
    }
  }
  for (int i = 0; s_back != 0 && ids != NULL && i < count; i++) {
    if (ids[i] == s_back) {
      pick = i;
    }
  }
  if (pick >= 0) {
    s_joy = SDL_OpenJoystick(ids[pick]);
    if (s_joy == NULL) {
      fprintf(stderr, "pad: cannot open '%s': %s\n", SDL_GetJoystickNameForID(ids[pick]), SDL_GetError());
    } else {
      bool wheel = SDL_GetJoystickType(s_joy) == SDL_JOYSTICK_TYPE_WHEEL;
      s_id = ids[pick];
      s_guid = SDL_GetJoystickGUIDForID(s_id);
#ifdef _WIN32
      bool others;
      s_claim = claim(s_id, &others);
#endif
      s_gamepad = SDL_IsGamepad(s_id) ? SDL_OpenGamepad(s_id) : NULL;
      default_map(s_gamepad != NULL);
      force_open();
      char player[24] = "";
      if (s_wanted[0] == 0 && s_player > 1) {
        snprintf(player, sizeof(player), "; player %d", s_player);
      }
      char curves[48] = "";
      if (s_curve != 1.0f || s_pedalCurve != 1.0f) {
        snprintf(curves, sizeof(curves), "; curve %.2g, pedals %.2g", s_curve, s_pedalCurve);
      }
      fprintf(stderr, "pad: using #%d '%s'%s: %d axes, %d buttons, %d hats; deadzone %d%%, range %d%%%s%s%s\n", pick + 1,
              SDL_GetJoystickName(s_joy), s_gamepad != NULL ? " (layout known)" : "", SDL_GetNumJoystickAxes(s_joy),
              SDL_GetNumJoystickButtons(s_joy), SDL_GetNumJoystickHats(s_joy),
              s_deadzone >= 0 ? s_deadzone : wheel ? 0 : 10, s_range, curves, player,
              s_background ? "; also without the focus" : "");
    }
  } else if (list && s_wanted[0] != 0) {
    fprintf(stderr, "pad: no controller matches '%s'\n", s_wanted);
  }
  SDL_free(ids);
}

/* -1 .. 1 */
static float axis_value(const Source* src) {
  int v;
  if (src->kind == SRC_AXIS) {
    if (s_joy == NULL || src->index >= SDL_GetNumJoystickAxes(s_joy)) {
      return 0.0f;
    }
    v = SDL_GetJoystickAxis(s_joy, src->index);
  } else {
    if (s_gamepad == NULL) {
      return 0.0f;
    }
    v = SDL_GetGamepadAxis(s_gamepad, (SDL_GamepadAxis)src->index);
    if (src->index == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || src->index == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
      v = v * 2 - 32767; /* triggers rest at 0 */
    }
  }
  return v < 0 ? (float)v / 32768.0f : (float)v / 32767.0f;
}

/* 0 .. 1: how far the source is pressed */
static float pressed(const Source* src) {
  float v;
  switch (src->kind) {
  case SRC_BUTTON:
    return s_joy != NULL && src->index < SDL_GetNumJoystickButtons(s_joy) && SDL_GetJoystickButton(s_joy, src->index) ? 1.0f
                                                                                                                         : 0.0f;
  case SRC_HAT:
    return s_joy != NULL && src->index < SDL_GetNumJoystickHats(s_joy) && (SDL_GetJoystickHat(s_joy, src->index) & src->mode) != 0
               ? 1.0f
               : 0.0f;
  case SRC_GP_BUTTON:
    return s_gamepad != NULL && SDL_GetGamepadButton(s_gamepad, (SDL_GamepadButton)src->index) ? 1.0f : 0.0f;
  case SRC_AXIS:
  case SRC_GP_AXIS:
    v = axis_value(src);
    switch (src->mode) {
    case AX_REVERSED: return (1.0f - v) * 0.5f;
    case AX_UPPER: return v > 0.0f ? v : 0.0f;
    case AX_LOWER: return v < 0.0f ? -v : 0.0f;
    default: return (v + 1.0f) * 0.5f;
    }
  default:
    return 0.0f;
  }
}

static bool is_axis(const Source* src) { return src->kind == SRC_AXIS || src->kind == SRC_GP_AXIS; }

/* `shaped`: with the curve; without it for telling whether the controller
 * has been touched, which goes by the axis itself. */
static float steer_value(bool shaped) {
  const Source* src = &s_map[CTL_STEER][0];
  int dead = s_deadzone >= 0 ? s_deadzone : s_joy != NULL && SDL_GetJoystickType(s_joy) == SDL_JOYSTICK_TYPE_WHEEL ? 0 : 10;
  float v, a, d = (float)dead / 100.0f;
  if (!is_axis(src)) {
    return 0.0f;
  }
  v = axis_value(src);
  if (src->mode == AX_REVERSED) {
    v = -v;
  }
  a = v < 0.0f ? -v : v;
  a = a <= d ? 0.0f : (a - d) / (1.0f - d);
  a = a * 100.0f / (float)s_range;
  if (a > 1.0f) {
    a = 1.0f;
  }
  if (shaped && s_curve != 1.0f) {
    a = powf(a, s_curve);
  }
  return v < 0.0f ? -a : a;
}

/* A wheel's pedal that has not moved since the wheel was attached: many
 * wheels (and SDL, until a first report) say 0 for it, the middle of the
 * axis, which would hold the throttle and the brake half pressed until each
 * has been pressed once. An axis taken by half rests at 0 and needs no care. */
static bool pedal_silent(const Source* src) {
  static SDL_JoystickID id;
  static bool heard[64];
  if (s_joy == NULL || src->kind != SRC_AXIS || (src->mode != AX_WHOLE && src->mode != AX_REVERSED) || src->index >= 64) {
    return false;
  }
  if (SDL_GetJoystickID(s_joy) != id) {
    id = SDL_GetJoystickID(s_joy);
    memset(heard, 0, sizeof(heard));
  }
  heard[src->index] |= SDL_GetJoystickAxis(s_joy, src->index) != 0;
  return !heard[src->index];
}

static float pedal_value(int action, bool shaped) {
  float best = 0.0f;
  for (int i = 0; action >= 0 && i < SOURCES; i++) {
    if (is_axis(&s_map[action][i]) && !pedal_silent(&s_map[action][i])) {
      float v = pressed(&s_map[action][i]);
      best = v > best ? v : best;
    }
  }
  best = best * 100.0f / (float)s_pedalRange;
  best = best > 1.0f ? 1.0f : best;
  if (shaped && s_pedalCurve != 1.0f) {
    best = powf(best, s_pedalCurve);
  }
  return best;
}

static float steer_now(void) { return steer_value(true); }
static float pedal_now(int action) { return pedal_value(action, true); }

static void log_changes(void) {
  static short axes[16];
  static bool buttons[64];
  static unsigned char hats[4];
  static SDL_JoystickID seen;
  bool first = seen != s_id;
  seen = s_id;
  for (int i = 0; i < 16 && i < SDL_GetNumJoystickAxes(s_joy); i++) {
    int v = SDL_GetJoystickAxis(s_joy, i);
    if (first || abs(v - axes[i]) > 3000) {
      axes[i] = (short)v;
      fprintf(stderr, "pad: a%d = %d\n", i, v);
    }
  }
  for (int i = 0; i < 64 && i < SDL_GetNumJoystickButtons(s_joy); i++) {
    bool v = SDL_GetJoystickButton(s_joy, i);
    if (v != buttons[i]) {
      buttons[i] = v;
      fprintf(stderr, "pad: b%d %s\n", i, v ? "down" : "up");
    }
  }
  for (int i = 0; i < 4 && i < SDL_GetNumJoystickHats(s_joy); i++) {
    unsigned char v = SDL_GetJoystickHat(s_joy, i);
    if (v != hats[i]) {
      hats[i] = v;
      fprintf(stderr, "pad: h%d =%s%s%s%s%s\n", i, v == 0 ? " centre" : "", v & SDL_HAT_UP ? " u" : "",
              v & SDL_HAT_DOWN ? " d" : "", v & SDL_HAT_LEFT ? " l" : "", v & SDL_HAT_RIGHT ? " r" : "");
    }
  }
}

static bool SDLCALL virtual_rumble(void* slot, Uint16 low, Uint16 high) {
  fprintf(stderr, "pad: test controller %d rumble %u %u\n", (int)(intptr_t)slot + 1, low, high);
  return true;
}

static void make_virtual(int slot, const char* kind) {
  SDL_VirtualJoystickDesc desc;
  SDL_INIT_INTERFACE(&desc);
  if (strncmp(kind, "gamepad", 7) == 0) {
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = 15;
    desc.name = "mkgp2pc test gamepad";
  } else {
    desc.type = SDL_JOYSTICK_TYPE_WHEEL;
    desc.naxes = 4;
    desc.nbuttons = 12;
    desc.nhats = 1;
    desc.name = "mkgp2pc test wheel";
  }
  desc.userdata = (void*)(intptr_t)slot;
  desc.Rumble = virtual_rumble;
  SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
  s_virtual[slot] = id != 0 ? SDL_OpenJoystick(id) : NULL;
  if (s_virtual[slot] == NULL) {
    fprintf(stderr, "pad: no test controller: %s\n", SDL_GetError());
  }
}

/* vax<n>=<value>, vbt<n>=<0|1>, vhat<n>=<bits>: 1 if the command was one of these */
int mkgp2pc_pad_script(const char* cmd) {
  unsigned n;
  int v;
  int slot = 0;
  if (cmd[0] == 'v' && cmd[1] >= '2' && cmd[1] <= '0' + VIRTUALS) {
    /* v2ax0=...: the second test controller */
    slot = cmd[1] - '1';
    static char shifted[64];
    snprintf(shifted, sizeof(shifted), "v%s", cmd + 2);
    cmd = shifted;
  }
  SDL_Joystick* virt = s_virtual[slot];
  static char kinds[VIRTUALS]; /* pulled out: what it was */
  if (strcmp(cmd, "vout") == 0) { /* the test controller is pulled out */
    if (virt != NULL) {
      kinds[slot] = SDL_GetJoystickType(virt) == SDL_JOYSTICK_TYPE_GAMEPAD ? 'g' : 'w';
      const SDL_JoystickID id = SDL_GetJoystickID(virt);
      SDL_CloseJoystick(virt);
      s_virtual[slot] = NULL;
      SDL_DetachVirtualJoystick(id);
    }
    return 1;
  }
  if (strcmp(cmd, "vin") == 0) { /* and put back */
    if (virt == NULL && kinds[slot] != 0) {
      make_virtual(slot, kinds[slot] == 'g' ? "gamepad" : "wheel");
    }
    return 1;
  }
  if (sscanf(cmd, "vax%u=%d", &n, &v) == 2) {
    if (virt != NULL) SDL_SetJoystickVirtualAxis(virt, (int)n, (Sint16)v);
  } else if (sscanf(cmd, "vbt%u=%d", &n, &v) == 2) {
    if (virt != NULL) SDL_SetJoystickVirtualButton(virt, (int)n, v != 0);
  } else if (sscanf(cmd, "vhat%u=%d", &n, &v) == 2) {
    if (virt != NULL) SDL_SetJoystickVirtualHat(virt, (int)n, (Uint8)v);
  } else {
    return 0;
  }
  return 1;
}

/* names: the action names of MKGP2PC_KEYS; fire: what a key of the action does */
void mkgp2pc_pad_init(const char* const* names, int count, void (*fire)(int action, bool down)) {
  s_names = names;
  s_actions = count < MAX_ACTIONS ? count : MAX_ACTIONS;
  s_fire = fire;
  s_accel = find_action("accel", 5);
  s_brake = find_action("brake", 5);
  s_log = getenv("MKGP2PC_PAD_LOG") != NULL;
  parse_settings();
  if (s_player == 0) {
    const char* player = getenv("MKGP2PC_PAD_PLAYER");
    s_player = player != NULL && atoi(player) > 1 ? (atoi(player) > 8 ? 8 : atoi(player)) : 1;
  }
}

/* After aurora_initialize, before the first frame. */
void mkgp2pc_pad_start(void) {
  const char* test = getenv("MKGP2PC_PAD_TEST");
  if (s_off) {
    fprintf(stderr, "pad: off (MKGP2PC_PAD)\n");
    return;
  }
  /* Two cabinets on one PC are two windows, and only one has the focus:
   * each copy's controller must drive it all the same. */
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, s_background ? "1" : "0");
  if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD)) {
    fprintf(stderr, "pad: SDL has no joystick support here: %s\n", SDL_GetError());
    s_off = true;
    return;
  }
  s_ready = true;
  for (int slot = 0; test != NULL && *test != 0 && slot < VIRTUALS; slot++) {
    make_virtual(slot, test);
    test = strchr(test, ',');
    test = test != NULL ? test + 1 : NULL;
  }
  open_device(true);
  if (s_joy == NULL && s_wanted[0] == 0) {
    fprintf(stderr, "pad: no controller found\n");
  }
}

/* Controllers coming and going. */
void mkgp2pc_pad_event(const SDL_Event* e) {
  if (!s_ready) {
    return;
  }
  if (e->type == SDL_EVENT_JOYSTICK_REMOVED && s_joy != NULL && e->jdevice.which == s_id) {
    fprintf(stderr, "pad: controller removed\n");
    if (!s_lost) { /* (else: the one that stood in for it; the first is waited for) */
      s_lost = true;
      s_lostGuid = s_guid;
    }
    close_device();
    open_device(false);
  } else if (e->type == SDL_EVENT_JOYSTICK_ADDED && s_lost && e->jdevice.which != s_id) {
    const SDL_GUID guid = SDL_GetJoystickGUIDForID(e->jdevice.which);
    if (memcmp(&guid, &s_lostGuid, sizeof(guid)) == 0) {
      fprintf(stderr, "pad: the controller is back\n");
      close_device();
      s_back = e->jdevice.which;
      open_device(false);
      s_lost = s_joy == NULL;
      s_back = 0;
    } else if (s_joy == NULL) {
      open_device(false);
    }
  } else if (e->type == SDL_EVENT_JOYSTICK_ADDED && s_joy == NULL) {
    open_device(false);
  }
}

/*
 * The cabinet's wheel vibration on the controller's motors. The game sends
 * the wheel board one command packet per frame; a shake swings to one side
 * for two or three frames, rests for one and swings back. Only the strength
 * means something to a rumble motor, and one frame's rest is shorter than
 * its run-down, so a level is held for HOLD frames after its last packet.
 * Each call to SDL lasts a fifth of a second at most and is renewed: when
 * the game stops sending (pause, end), the motors stop by themselves.
 */
static void rumble(void) {
  enum { HOLD = 3 };
  static unsigned packets;
  static int level, held, sent, age;
  int now;
  unsigned n = mkgp2pc_wheel_vibration(&now);
  if (s_rumble == 0 || !s_used || s_forceOn) { /* with force the wheel's motor shakes instead */
    return;
  }
  if (n == packets) {
    now = 0;
  }
  packets = n;
  if (now >= level) {
    level = now;
    held = HOLD;
  } else if (held > 0) {
    held--;
  } else {
    level = now;
    held = HOLD;
  }
  if (level == sent && (level == 0 || ++age < 6)) {
    return;
  }
  sent = level;
  age = 0;
  Uint16 strength = (Uint16)((level > 127 ? 127 : level) * s_rumble * 65535 / (127 * 100));
  static bool told;
  if (!SDL_RumbleJoystick(s_joy, strength, strength, 200) && !told) {
    told = true;
    fprintf(stderr, "pad: this controller does not vibrate: %s\n", SDL_GetError());
  }
}

/*
 * The cabinet wheel's motor on a wheel with force feedback (force=).
 *
 * The cabinet's drive board is a position servo: each frame the game names
 * where the wheel is to be held (the calibrated centre, moved aside by
 * some effects), how hard it pulls there (spring, 0..127), how much it
 * damps (0..127) and a vibration (-127..127, flipped every few frames for
 * a shake). In a race it keeps a spring of about 40 and a damper of 20-30,
 * so the wheel comes back to the centre by itself; with the motor off
 * (attract loop, menus, steering power OFF in the test menu) the wheel is
 * free. Here the spring is SDL's spring effect with its centre where the
 * game holds the wheel, the damper SDL's damper, the vibration a constant
 * force whose level follows it. Each is sent only when it changed. When the
 * game stops sending (pause, the end) or lowers the motor bit, all stop.
 * Which side is which has not been seen on a real wheel (next_pc_build.md).
 */
static SDL_Haptic* s_haptic;
static int s_fx[3] = {-1, -1, -1}; /* spring, damper, constant */
static bool s_forceTest;

static void force_close(void) {
  if (s_haptic != NULL) {
    SDL_StopHapticEffects(s_haptic);
    SDL_CloseHaptic(s_haptic);
  }
  s_haptic = NULL;
  s_fx[0] = s_fx[1] = s_fx[2] = -1;
  s_forceOn = false;
}

static void force_effect(SDL_HapticEffect* e, int which, int centre, int level) {
  memset(e, 0, sizeof(*e));
  if (which < 2) {
    e->condition.type = which == 0 ? SDL_HAPTIC_SPRING : SDL_HAPTIC_DAMPER;
    e->condition.length = SDL_HAPTIC_INFINITY;
    e->condition.right_sat[0] = e->condition.left_sat[0] = 0xFFFF;
    e->condition.right_coeff[0] = e->condition.left_coeff[0] = (Sint16)level;
    e->condition.center[0] = (Sint16)centre;
  } else {
    e->constant.type = SDL_HAPTIC_CONSTANT;
    e->constant.direction.type = SDL_HAPTIC_CARTESIAN;
    e->constant.direction.dir[0] = 1;
    e->constant.length = SDL_HAPTIC_INFINITY;
    e->constant.level = (Sint16)level;
  }
}

static void force_open(void) {
  static const char* const names[3] = {"spring", "damper", "constant force"};
  force_close();
  if (s_force == 0 || s_joy == NULL) {
    return;
  }
  const char* name = SDL_GetJoystickName(s_joy);
  s_forceTest = getenv("MKGP2PC_PAD_FORCE_TEST") != NULL && atoi(getenv("MKGP2PC_PAD_FORCE_TEST")) != 0;
  if (s_forceTest) {
    s_forceOn = true;
    fprintf(stderr, "pad: force %d %%: test, the commands go to this log\n", s_force);
    return;
  }
  if (!SDL_WasInit(SDL_INIT_HAPTIC) && !SDL_InitSubSystem(SDL_INIT_HAPTIC)) {
    fprintf(stderr, "pad: force: SDL has no force feedback here (%s); nothing changes\n", SDL_GetError());
    return;
  }
  if (!SDL_IsJoystickHaptic(s_joy) || (s_haptic = SDL_OpenHapticFromJoystick(s_joy)) == NULL) {
    fprintf(stderr, "pad: force: '%s' has no force feedback; nothing changes\n", name ? name : "?");
    return;
  }
  Uint32 features = SDL_GetHapticFeatures(s_haptic);
  if (features & SDL_HAPTIC_AUTOCENTER) {
    SDL_SetHapticAutocenter(s_haptic, 0); /* the game's spring does it */
  }
  if (features & SDL_HAPTIC_GAIN) {
    SDL_SetHapticGain(s_haptic, 100);
  }
  char have[80] = "";
  for (int i = 0; i < 3; i++) {
    SDL_HapticEffect e;
    force_effect(&e, i, 0, 0);
    if (SDL_HapticEffectSupported(s_haptic, &e)) {
      s_fx[i] = SDL_CreateHapticEffect(s_haptic, &e);
    }
    if (s_fx[i] >= 0) {
      snprintf(have + strlen(have), sizeof(have) - strlen(have), "%s%s", have[0] ? ", " : "", names[i]);
    }
  }
  if (s_fx[0] < 0 && s_fx[2] < 0) {
    fprintf(stderr, "pad: force: '%s' has neither a spring nor a constant force; nothing changes\n", name ? name : "?");
    force_close();
    return;
  }
  s_forceOn = true;
  fprintf(stderr, "pad: force %d %% on '%s': %s\n", s_force, name ? name : "?", have);
}

static void force_tick(void) {
  static unsigned packets, quiet;
  static int sent[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
  static bool running[3];
  static int logged;
  MkgpWheelForce w;
  if (!s_forceOn) {
    return;
  }
  unsigned n = mkgp2pc_wheel_force(&w);
  quiet = n == packets ? quiet + 1 : 0;
  packets = n;
  bool on = w.running && quiet < 12; /* about 12 frames without a packet: paused or ended */
  int centre = (w.position - 0x1FF) * 32767 / 0x200;
  int want[3][2] = {
      {centre, on ? w.spring * 32767 / 127 * s_force / 100 : 0},
      {0, on ? w.damper * 32767 / 127 * s_force / 100 : 0},
      {0, on ? w.vibration * 32767 / 127 * s_force / 100 : 0},
  };
  if (s_forceTest) {
    if (memcmp(want, sent, sizeof(want)) != 0 && logged < 4000) {
      logged++;
      fprintf(stderr, "pad: force: spring centre %d strength %d, damper %d, shake %d%s\n", want[0][0], want[0][1],
              want[1][1], want[2][1], on ? "" : " (motor off)");
    }
    memcpy(sent, want, sizeof(sent));
    return;
  }
  for (int i = 0; i < 3; i++) {
    if (s_fx[i] < 0 || (want[i][0] == sent[i][0] && want[i][1] == sent[i][1])) {
      continue;
    }
    sent[i][0] = want[i][0];
    sent[i][1] = want[i][1];
    if (want[i][1] == 0) {
      if (running[i]) {
        SDL_StopHapticEffect(s_haptic, s_fx[i]);
        running[i] = false;
      }
      continue;
    }
    SDL_HapticEffect e;
    force_effect(&e, i, want[i][0], want[i][1]);
    SDL_UpdateHapticEffect(s_haptic, s_fx[i], &e);
    if (!running[i]) {
      running[i] = SDL_RunHapticEffect(s_haptic, s_fx[i], 1);
    }
  }
}

/* Once per pass over the window's events: buttons become actions. */
void mkgp2pc_pad_poll(void) {
  if (s_joy == NULL) {
    return;
  }
  if (s_log) {
    log_changes();
  }
  if (!s_restKnown) {
    s_restKnown = true;
    s_rest[0] = steer_value(false);
    s_rest[1] = pedal_value(s_accel, false);
    s_rest[2] = pedal_value(s_brake, false);
  }
  if (!s_used) {
    float now[3] = {steer_value(false), pedal_value(s_accel, false), pedal_value(s_brake, false)};
    for (int i = 0; i < 3; i++) {
      float d = now[i] - s_rest[i];
      /* the wheel's value spans twice what a pedal's does */
      if ((d < 0.0f ? -d : d) > (i == 0 ? 0.3f : 0.15f)) {
        s_used = true;
      }
    }
  }
  for (int action = 0; action < s_actions; action++) {
    bool down = false;
    bool pedal = action == s_accel || action == s_brake;
    for (int i = 0; i < SOURCES; i++) {
      const Source* src = &s_map[action][i];
      if (src->kind != SRC_NONE && !(pedal && is_axis(src))) {
        down |= pressed(src) > 0.5f;
      }
    }
    if (down != s_held[action]) {
      s_held[action] = down;
      s_used = true;
      s_fire(action, down);
    }
  }
  rumble();
  force_tick();
}

/* The wheel (-1 left .. 1 right) and the pedals (0 .. 1). false: no
 * controller, or one nobody has touched yet. */
bool mkgp2pc_pad_axes(float* steer, float* accel, float* brake) {
  if (s_joy == NULL || !s_used) {
    return false;
  }
  *steer = steer_now();
  *accel = pedal_now(s_accel);
  *brake = pedal_now(s_brake);
  return true;
}
