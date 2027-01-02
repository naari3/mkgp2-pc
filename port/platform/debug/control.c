/*
 * Development control port: a way for a program (a test script, a coding
 * agent) to drive a running copy of the game without its window having the
 * focus, and to see what it does. docs/port/control.md has the commands and
 * the client, port/tools/mkgp2ctl.py.
 *
 *   MKGP2PC_CONTROL=29701
 *
 * opens TCP port 29701 on 127.0.0.1 only. Without the variable nothing
 * listens: a player's copy has no such door. Every copy on one PC gets its
 * own port number, which is how two copies are told apart.
 *
 * The conversation is lines of text. A client says "mkgp2ctl" first (a web
 * page that talks to the port by accident, or on purpose, cannot begin with
 * that line and is dropped); after that every command line is answered by
 * zero or more lines beginning "= " and then one line "ok" or
 * "error <why>".
 *
 * Nothing here has a thread: the sockets are polled from the game's thread
 * once per VIWaitForRetrace (and while the game is paused), so a command
 * reads and changes the game between two frames, where a key would.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET HostSocket;
#define NO_SOCKET INVALID_SOCKET
#define close_host closesocket
static int would_block(void) { return WSAGetLastError() == WSAEWOULDBLOCK; }
static void non_blocking(HostSocket s) {
  u_long on = 1;
  ioctlsocket(s, FIONBIO, &on);
}
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int HostSocket;
#define NO_SOCKET (-1)
#define close_host close
static int would_block(void) { return errno == EWOULDBLOCK || errno == EAGAIN; }
static void non_blocking(HostSocket s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#endif

#include "mkgp2pc/control.h"
#include "mkgp2pc/debug.h"
#include "mkgp2pc/nav.h"
#include "mkgp2pc/secret_env.h"
#include "mkgp2pc/usage.h"

int mkgp2pc_script_try(const char* cmd, uint32_t at); /* port/nogfx/input_script.c */
void mkgp2pc_jvs_set_switches(const uint8_t* bytes, int count);
void mkgp2pc_jvs_set_analog(int channel, uint16_t value);
void mkgp2pc_baseboard_set_operator_switches(uint8_t pressed);
int mkgp2pc_card_enabled(void);
int mkgp2pc_card_fault(int cmd, const char* status, int times);
int mkgp2pc_card_fault_left(void);

/* the game's own (read only) */
extern void* g_carObjects[4];
/* Frame hook 0 (BootDispatcher.cpp): each race sets it to its camera
 * before it makes the karts and the path manager, and clears it first when
 * it frees them; the pointers above are cleared only at the end of that,
 * after loading frames (ProcessSystemTick) have run with them freed. */
extern struct { void* begin; void* end; } g_frameHooks;
static int race_objects_live(void) { return g_frameHooks.begin != NULL; }
/* The kart the player drives (SetPlayerCarObject, clGame.cpp). A challenge
 * game sets it after making its kart and clears it before freeing it. */
extern void* g_playerCarObj;
static void* challenge_kart(void) {
  return mkgp2pc_nav_current_flow() == MKGP2PC_FLOW_CHALLENGE ? g_playerCarObj : NULL;
}
float* GetTransformMatrix__11clCarObjectFv(void* car);
extern int g_vsMyPcb; /* this cabinet's kart */
extern unsigned char g_isCommHost;
extern unsigned char g_raceEnded;
extern float g_raceTimeRemaining; /* the race's TIME, seconds */
unsigned char IsRaceStarted__Fv(void);
/* The managers of the course's path, one per kind of race (solo race,
 * versus, time attack); each is set while its race runs. Eight entries of
 * 0x98 bytes from +0x10 on, one per kart that follows the path. */
extern void* g_pathManager;
extern void* g_vsPathManager;
extern void* g_taPathManager;
int GetTotalCount__10PathCursorFv(void* manager);
float* GetWaypointPtr__10PathCursorFi(void* manager, int node); /* a node: [1] x, [2] y, [3] z */
/* A kart's item roulette (include/game/types/ItemSelect.h), one per kart
 * of a race that has items; the automatic driver reads the held item. */
typedef struct {
  int kart;
  struct { int itemId, uses; } slots[10];
  int slot, lastSlot, result; /* slot: the item held, -1 none */
  unsigned char spinning, stopSoundDue, pad62[2];
  int timer; /* > 0 while the roulette spins */
} ItemSelectView;
extern ItemSelectView* g_itemSelects[4];
extern int g_taBoostItemsLeft; /* time attack: the dash mushrooms left */
unsigned char IsJumping__11clCarObjectFv(void* car);  /* in a hop */
unsigned char IsAirborne__11clCarObjectFv(void* car); /* no wheel on the ground */
#define CAR_DRIFTING 0xB1 /* clCarObject::drifting: from a hop's landing until the kart runs straight again */
int InputCmd_GetJumpMode__Fv(void); /* the operator's choice of hop input: 0 both pedals, 1 brake added, 2 pedal twice */
extern unsigned char g_backupData[]; /* +0x21: the cabinet's number in a link (GameBoot_Init) */

#define MAX_CLIENTS 4
#define LINE_MAX_ 4000
#define OUT_MAX (1 << 16)

typedef struct {
  HostSocket s;
  int greeted;
  char in[4096];
  size_t inLen;
  char* out; /* answer bytes not sent yet */
  size_t outLen;
  uint32_t waitUntil; /* "wait": no further command before this retrace */
  int waitShot;       /* "shot": the picture is on its way */
} Client;

/* "sound": a line of the sound's times into the log (port/gfx/audio_musyx.c) */
void (*mkgp2pc_sound_report_hook)(const char* what);

static int s_state; /* 0 not asked yet, 1 listening, -1 off */
static HostSocket s_listen = NO_SOCKET;
static Client s_clients[MAX_CLIENTS];
static const Mkgp2pcControlHost* s_hooks;
static uint32_t s_at;

/* what the port holds down for its clients */
static const char* const s_buttonNames[MKGP2PC_CONTROL_BUTTONS] = {
    "left", "right", "accel", "brake", "item", "cancel", "test", "service", "devup", "devdown", "devstart", "devsub"};
static int s_held[MKGP2PC_CONTROL_BUTTONS];    /* 0 up, -1 down until released, n > 0: down for n more retraces */
static float s_axis[3];                        /* steer -1..1, accel 0..1, brake 0..1 */
static int s_axisSet[3];
static int s_used; /* a client has touched the controls at least once */

/* ---- the course's path, and a driver that follows it ---------------------- */
typedef struct {
  int pad0;
  int node; /* the path node the kart is at */
  int field8;
  float *px, *py, *pz; /* where the kart is: into its transform matrix */
  char pad18[0x34];
  float totalTime; /* the race time it took, set at its goal (PathEntry::totalTime) */
  int lap;
  float distance;
  int rank;
} PathEntryView;

/* The path manager of the race that runs and the entry of the kart whose
 * transform matrix is `m`: found by the entry's pointer into that matrix,
 * so a manager left over from an earlier race is never taken. */
static int entry_in(void* manager, const float* m, int* entry) {
  for (int i = 0; i < 8; i++) {
    const PathEntryView* e = (const PathEntryView*)((const char*)manager + 0x10 + i * 0x98);
    if (e->node >= 0 && e->px == m + 12) {
      *entry = i;
      return 1;
    }
  }
  return 0;
}
static void* path_of(const float* m, int* entry) {
  void* const managers[3] = {g_vsPathManager, g_pathManager, g_taPathManager};
  for (int k = 0; k < 3; k++) {
    if (managers[k] != NULL && entry_in(managers[k], m, entry)) {
      return managers[k];
    }
  }
  return NULL;
}
/* The kart this copy drives: in a linked race the game says which, in the
 * other races it is the first. */
static int own_kart(void) {
  int own = g_vsMyPcb;
  return g_vsPathManager != NULL && own >= 0 && own < 4 ? own : 0;
}
static const PathEntryView* path_entry(void* manager, int entry) {
  return (const PathEntryView*)((const char*)manager + 0x10 + entry * 0x98);
}

/*
 * "autodrive on": this copy's kart follows the middle of the course, which
 * is the path the game's own computer karts and its wrong-way sign use. The
 * driver only turns the wheel and presses the pedal, like a client would
 * with "steer" and "accel": in a linked race the other cabinets see an
 * ordinary player. Each frame it aims at the path node a set distance
 * ahead of the kart and steers by the angle between that and the way the
 * kart moves.
 */
#define AUTO_GAP 600.0f /* longer than any piece of road between two path nodes */
static struct {
  int on;
  float lookahead; /* how far ahead the node aimed at is */
  float gain;      /* wheel per radian of error */
  int sign;        /* +1 / -1: which way the wheel turns the kart */
  float last[3];
  int haveLast;
  float forwardSign; /* which way along the matrix's third axis the kart moves */
  int stuck;         /* frames since `mark` was taken */
  float mark[2];     /* where the kart was then */
  int backing;       /* frames left of backing away from what stopped the kart */
  int around;        /* -1 / +1 while it turns round to a point behind it */
  float blend;       /* 0: steers by the way the kart moves, 1: by the way its nose points */
  FILE* trace;       /* "autodrive trace <file>": one line per frame */
  /* for "autodrive" without arguments */
  int active, node, lap, rank;
  float angle, speed, targetDistance;
  float clock; /* the race clock at the last step seen */
  /* items and hops: "autodrive on" has both, "autodrive on plain" neither */
  int items, hops;  /* the switches */
  float hopAngle;   /* a hop when the kart's nose is this many radians off the way it moves */
  int itemHeld;     /* steps the kart has held an item */
  int itemSpin;     /* steps the roulette has spun */
  int itemDown;     /* steps left of the driver's own press of the item button */
  int itemMine;     /* the button is down because the driver holds it */
  int itemWait;     /* steps before the next press */
  int hopStep;      /* the step of the hop input that is being made, 0: none */
  int hopWait;      /* steps before the next hop */
  int itemsUsed, hopsMade, drifting; /* for "autodrive" without arguments */
  float bend;                        /* how much the road turns in the next 400 units */
  float slip;                        /* the angle between the kart's nose and the way it moves */
} s_auto = {0, 300.0f, 1.6f, 1, {0, 0, 0}, 0, 0.0f, 0, {0, 0}, 0, 0, 0.5f, NULL, 0, 0, 0, 0, 0.0f, 0.0f, 0.0f, 0.0f,
            1, 1, 0.25f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.0f, 0.0f};
/* "autodrive goto <x> <z>": in a challenge game, which has no course path,
 * the automatic driver aims at this point; a script moves it. */
static struct {
  int set;
  float x, z;
  float accel; /* the pedal while aiming at it, 0..1 */
  void* path;  /* "autodrive path <addr>": a challenge game's own PathManager to follow */
} s_goal;
static int s_clockHeld; /* "clock hold": the race's TIME stays where it is */
static float s_clockAt;

/* The path node nearest to a place among nodes first..first+count-1. */
static int nearest_node(void* manager, int total, int first, int count, const float* at, float* best) {
  int found = -1;
  *best = 0;
  for (int k = 0; k < count; k++) {
    int i = ((first + k) % total + total) % total;
    const float* node = GetWaypointPtr__10PathCursorFi(manager, i);
    float dx, dy, dz, d;
    if (node == NULL) {
      continue;
    }
    dx = node[1] - at[0], dy = node[2] - at[1], dz = node[3] - at[2];
    d = dx * dx + dy * dy + dz * dz;
    if (found < 0 || d < *best) {
      found = i;
      *best = d;
    }
  }
  return found;
}

static void auto_axes(float steer, float accel, float brake) {
  if (!s_auto.on) {
    return; /* tracing only: the wheel and pedals stay the client's */
  }
  s_axis[0] = steer, s_axis[1] = accel, s_axis[2] = brake;
  s_axisSet[0] = s_axisSet[1] = s_axisSet[2] = 1;
  s_used = 1;
}

/* The driver lets go of the item button if it is the one holding it. */
static void auto_item_up(void) {
  if (s_auto.itemMine && s_held[MKGP2PC_CONTROL_ITEM] == -1) {
    s_held[MKGP2PC_CONTROL_ITEM] = 0;
  }
  s_auto.itemDown = s_auto.itemMine = 0;
}

/* How much the road turns between the kart's place on the path (piece `at`,
 * `t` along it) and `ahead` further on: the angle between the two pieces'
 * directions, radians, its sign the wheel's. 0 where the path has a piece
 * that is not road. */
static float path_bend(void* manager, int total, int at, float t, float ahead) {
  const float* a = GetWaypointPtr__10PathCursorFi(manager, at);
  const float* b = GetWaypointPtr__10PathCursorFi(manager, (at + 1) % total);
  float ax = b[1] - a[1], az = b[3] - a[3], len = sqrtf(ax * ax + az * az), bx = ax, bz = az, along = len - t;
  if (len > AUTO_GAP) {
    return 0.0f;
  }
  for (int k = 1; k <= 40 && along < ahead; k++) {
    a = GetWaypointPtr__10PathCursorFi(manager, (at + k) % total);
    b = GetWaypointPtr__10PathCursorFi(manager, (at + k + 1) % total);
    bx = b[1] - a[1], bz = b[3] - a[3];
    len = sqrtf(bx * bx + bz * bz);
    if (len > AUTO_GAP) {
      return 0.0f;
    }
    along += len;
  }
  return atan2f(ax * bz - az * bx, ax * bx + az * bz);
}

/*
 * The item button, once a step of the race. While the roulette spins the
 * driver stops it after half a second, as a player does (in a linked race
 * only the leading cabinet's press counts). A held item is used as soon as
 * another kart is close ahead and in the way the kart points, and after
 * three seconds whatever is there: most items need no target. The press is
 * held for three steps of the race, not retraces: a copy that waits for the
 * other cabinets takes the buttons only when it steps.
 *
 * A time attack has no roulette but three dash mushrooms: one goes every
 * five seconds where the road ahead is straight.
 */
/* With MKGP2PC_HITCH_LOG, the driver's items and drifts go in the log
 * beside the "hitch:" lines, to tell what a frame's new pipelines or
 * textures came with (docs/port/census.md 123). */
static int auto_events(void) {
  static int on = -1;
  if (on < 0) {
    const char* e = getenv("MKGP2PC_HITCH_LOG");
    on = e != NULL && *e != 0 && strcmp(e, "0") != 0;
  }
  return on;
}

static void auto_items(void* manager, int entry, void* car, const float* m, float hx, float hz) {
  /* (the solo race leaves its pointer behind when it frees the roulette, so
   * it is read only in the two kinds of race that make one) */
  const ItemSelectView* sel = manager == g_pathManager || manager == g_vsPathManager ? g_itemSelects[own_kart()] : NULL;
  int press = 0;
  if (s_auto.itemDown > 0) {
    if (--s_auto.itemDown == 0) {
      auto_item_up();
      s_auto.itemWait = 20;
    }
    return;
  }
  auto_item_up(); /* (a press the race's end or "off" cut short) */
  if (s_auto.itemWait > 0) {
    s_auto.itemWait--;
  }
  if (!s_auto.items || !s_auto.on || manager == s_goal.path || s_held[MKGP2PC_CONTROL_ITEM] != 0) {
    s_auto.itemHeld = s_auto.itemSpin = 0;
    return;
  }
  if (sel == NULL) {
    if (manager == g_taPathManager && g_taBoostItemsLeft > 0 && ++s_auto.itemHeld >= 300 && fabsf(s_auto.bend) < 0.1f &&
        !IsJumping__11clCarObjectFv(car)) {
      press = 1;
      s_auto.itemsUsed++;
      s_auto.itemHeld = 0;
      if (auto_events()) {
        fprintf(stderr, "autodrive: dash mushroom used at retrace %u\n", (unsigned)s_at);
      }
    }
  } else if (sel->timer > 1) {
    s_auto.itemHeld = 0;
    press = ++s_auto.itemSpin == 30;
  } else if (sel->slot >= 0 && sel->timer == 0) {
    s_auto.itemSpin = 0;
    s_auto.itemHeld++;
    if (s_auto.itemWait == 0 && !IsJumping__11clCarObjectFv(car)) {
      float n = sqrtf(hx * hx + hz * hz);
      press = s_auto.itemHeld >= 180;
      for (int i = 0; i < 8 && !press && n > 1e-3f; i++) {
        const PathEntryView* e = path_entry(manager, i);
        float dx, dz, d;
        if (i == entry || e->node < 0 || e->px == NULL || e->pz == NULL) {
          continue;
        }
        dx = *e->px - m[12], dz = *e->pz - m[14];
        d = sqrtf(dx * dx + dz * dz);
        /* within 500 units and 0.3 radians of straight ahead */
        press = s_auto.itemHeld >= 20 && d > 1.0f && d < 500.0f && (dx * hx + dz * hz) / (d * n) > 0.955f;
      }
      if (press) {
        s_auto.itemsUsed++;
        s_auto.itemHeld = 0;
        if (auto_events() && sel->slot < 10) {
          fprintf(stderr, "autodrive: item %d used at retrace %u\n", sel->slots[sel->slot].itemId, (unsigned)s_at);
        }
      }
    }
  } else {
    s_auto.itemHeld = s_auto.itemSpin = 0;
  }
  if (press) {
    s_held[MKGP2PC_CONTROL_ITEM] = -1;
    s_auto.itemDown = 3, s_auto.itemMine = 1;
    s_used = 1;
  }
}

/*
 * The hop: the pedals' input the operator chose (InputCmd, src/game/cmd.cpp),
 * three steps of the race for each part of it. Returns 1 while one is being
 * made and sets the two pedals for this step.
 *   brake added (the default): the accelerator stays down, the brake joins it
 *   both pedals: both up, then both down
 *   pedal twice: up, down, up (the game hops at the second letting go)
 */
static int auto_hop(float* accel, float* brake) {
  int mode = InputCmd_GetJumpMode__Fv(), part;
  if (s_auto.hopStep == 0) {
    return 0;
  }
  part = (s_auto.hopStep - 1) / 3;
  s_auto.hopStep++;
  if (mode == 1) {
    *accel = 1.0f, *brake = 1.0f;
    s_auto.hopStep = s_auto.hopStep > 3 ? 0 : s_auto.hopStep;
  } else if (mode == 2) {
    *accel = part == 1 ? 1.0f : 0.0f, *brake = 0.0f;
    s_auto.hopStep = s_auto.hopStep > 9 ? 0 : s_auto.hopStep;
  } else {
    *accel = *brake = part == 0 ? 0.0f : 1.0f;
    s_auto.hopStep = s_auto.hopStep > 6 ? 0 : s_auto.hopStep;
  }
  return 1;
}

static void auto_tick(void) {
  int own = own_kart(), entry = 0;
  void* car;
  void* manager;
  const float* m;
  const float* target = NULL;
  float vx, vz, speed, hx, hz, tx = 0, tz = 0, distance = 0, angle, steer, accel, brake = 0;
  s_auto.active = 0;
  if (challenge_kart() == NULL) {
    s_goal.set = 0, s_goal.path = NULL; /* they belong to the game that set them */
  }
  s_auto.bend = 0.0f;
  if (s_goal.set && (car = challenge_kart()) != NULL && (m = GetTransformMatrix__11clCarObjectFv(car)) != NULL) {
    static float point[4];
    vx = s_auto.haveLast ? m[12] - s_auto.last[0] : 0;
    vz = s_auto.haveLast ? m[14] - s_auto.last[2] : 0;
    speed = sqrtf(vx * vx + vz * vz);
    s_auto.last[0] = m[12], s_auto.last[1] = m[13], s_auto.last[2] = m[14];
    s_auto.haveLast = 1;
    s_auto.speed = speed;
    if (!IsRaceStarted__Fv() || g_raceEnded) {
      auto_axes(0, 0, 0);
      return;
    }
    point[1] = s_goal.x, point[3] = s_goal.z;
    target = point;
    tx = s_goal.x - m[12], tz = s_goal.z - m[14];
    distance = sqrtf(tx * tx + tz * tz);
    goto steer;
  }
  if (s_goal.path != NULL && (car = challenge_kart()) != NULL) {
    /* a challenge game with a path (the Rainbow race): its kart on it; the
     * game frees the path only after it has cleared the kart */
    m = GetTransformMatrix__11clCarObjectFv(car);
    manager = m != NULL && entry_in(s_goal.path, m, &entry) ? s_goal.path : NULL;
    if (manager == NULL) {
      s_auto.haveLast = 0;
      auto_axes(0, 0, 0);
      return;
    }
  } else if (own < 0 || own > 3 || mkgp2pc_nav_current_flow() != MKGP2PC_FLOW_RACE || !race_objects_live() ||
      (car = g_carObjects[own]) == NULL ||
      (m = GetTransformMatrix__11clCarObjectFv(car)) == NULL || (manager = path_of(m, &entry)) == NULL) {
    s_auto.haveLast = 0;
    s_auto.hopStep = s_auto.itemHeld = s_auto.itemSpin = 0;
    auto_item_up();
    auto_axes(0, 0, 0);
    return;
  }
  if (s_auto.haveLast && IsRaceStarted__Fv() && !g_raceEnded && g_raceTimeRemaining == s_auto.clock &&
      m[12] == s_auto.last[0] && m[13] == s_auto.last[1] && m[14] == s_auto.last[2]) {
    /* No step of the race since the last retrace: in a linked race a copy
     * at full speed waits for the other cabinets in most of its retraces
     * (docs/port/cabinet_link.md "Full speed in a linked game"). Counted,
     * they made the kart seem to stand and back away from nothing. The
     * wheel and pedals stay as they were. */
    return;
  }
  s_auto.clock = g_raceTimeRemaining;
  vx = s_auto.haveLast ? m[12] - s_auto.last[0] : 0;
  vz = s_auto.haveLast ? m[14] - s_auto.last[2] : 0;
  speed = sqrtf(vx * vx + vz * vz);
  s_auto.last[0] = m[12], s_auto.last[1] = m[13], s_auto.last[2] = m[14];
  s_auto.haveLast = 1;
  s_auto.node = path_entry(manager, entry)->node;
  s_auto.lap = path_entry(manager, entry)->lap;
  s_auto.rank = path_entry(manager, entry)->rank;
  s_auto.speed = speed;
  if (!IsRaceStarted__Fv() || g_raceEnded) {
    s_auto.hopStep = s_auto.itemHeld = s_auto.itemSpin = 0;
    auto_item_up();
    auto_axes(0, 0, 0);
    return;
  }
  /* Where on the path the kart is: the node nearest to it among those
   * around the one the game's ranking has it at. A kart put somewhere else
   * (a fall, a hit, a short cut) can be far from all of those while the
   * ranking's node stands still; then the whole path is searched. */
  {
    int total = GetTotalCount__10PathCursorFv(manager);
    static float point[4];
    float best = 0, along, left, ax, az, len, t;
    const float *a, *b;
    int at;
    if (total <= 1) {
      auto_axes(0, 1, 0);
      return;
    }
    at = nearest_node(manager, total, s_auto.node - 4, total < 20 ? total : 20, m + 12, &best);
    if (at < 0 || best > 500.0f * 500.0f) {
      at = nearest_node(manager, total, 0, total, m + 12, &best);
    }
    if (at < 0) {
      auto_axes(0, 1, 0);
      return;
    }
    /* The kart's place on the line through the nodes: on the piece that
     * ends at the nearest node or on the one that begins there. */
    a = GetWaypointPtr__10PathCursorFi(manager, at);
    b = GetWaypointPtr__10PathCursorFi(manager, (at + 1) % total);
    ax = b[1] - a[1], az = b[3] - a[3];
    len = sqrtf(ax * ax + az * az);
    t = len > 1e-3f ? ((m[12] - a[1]) * ax + (m[14] - a[3]) * az) / len : 0;
    if (t < 0) {
      at = (at + total - 1) % total;
      a = GetWaypointPtr__10PathCursorFi(manager, at);
      b = GetWaypointPtr__10PathCursorFi(manager, (at + 1) % total);
      ax = b[1] - a[1], az = b[3] - a[3];
      len = sqrtf(ax * ax + az * az);
      t = len > 1e-3f ? ((m[12] - a[1]) * ax + (m[14] - a[3]) * az) / len : 0;
      t = t < 0 ? 0 : t;
    }
    t = t > len ? len : t;
    s_auto.bend = path_bend(manager, total, at, t, 400.0f);
    /* The point `lookahead` further along the line is aimed at. Where the
     * game carries the karts from one part of a course to another (a pipe,
     * a cannon), the line has a few pieces far longer than any piece of
     * road, and they do not lie along the road: a kart coming to one keeps
     * straight on as the road was going, and a kart inside one aims at the
     * road beyond it. */
    left = s_auto.lookahead;
    if (len > AUTO_GAP) {
      const float* p = GetWaypointPtr__10PathCursorFi(manager, (at + total - 1) % total);
      float px = a[1] - p[1], pz = a[3] - p[3], plen = sqrtf(px * px + pz * pz);
      if (plen <= AUTO_GAP && plen > 1e-3f) {
        float on = ((m[12] - a[1]) * px + (m[14] - a[3]) * pz) / plen;
        on = (on < 0 ? 0 : on) + left;
        point[1] = a[1] + px / plen * on, point[2] = a[2], point[3] = a[3] + pz / plen * on;
        target = point;
      } else {
        t = len;
      }
    }
    along = len - t;
    for (int k = 1; k <= 40 && target == NULL; k++) {
      const float *na, *nb;
      float nx, nz, nlen;
      if (along >= left) {
        float f = len > 1e-3f ? (len - (along - left)) / len : 1;
        point[1] = a[1] + ax * f, point[2] = a[2], point[3] = a[3] + az * f;
        target = point;
        break;
      }
      na = GetWaypointPtr__10PathCursorFi(manager, (at + k) % total);
      nb = GetWaypointPtr__10PathCursorFi(manager, (at + k + 1) % total);
      nx = nb[1] - na[1], nz = nb[3] - na[3];
      nlen = sqrtf(nx * nx + nz * nz);
      if (nlen > AUTO_GAP && len <= AUTO_GAP && len > 1e-3f) {
        point[1] = na[1] + ax / len * (left - along), point[2] = na[2], point[3] = na[3] + az / len * (left - along);
        target = point;
        break;
      }
      a = na, b = nb, ax = nx, az = nz, len = nlen;
      along += len;
    }
    if (target != NULL) {
      tx = target[1] - m[12], tz = target[3] - m[14];
      distance = sqrtf(tx * tx + tz * tz);
    }
    if (target == NULL) {
      target = b;
      tx = b[1] - m[12], tz = b[3] - m[14];
      distance = sqrtf(tx * tx + tz * tz);
    }
  }
steer:
  if (target == NULL || distance < 1e-3f) {
    auto_axes(0, 1, 0);
    return;
  }
  /* The way the kart points: the way it moves when it does, which also
   * tells which end of the matrix's third axis is the front; that axis
   * when it stands (the start, a wall). */
  hx = m[8], hz = m[10];
  if (speed > 0.5f) {
    float n = sqrtf(hx * hx + hz * hz);
    if (s_auto.forwardSign == 0.0f || speed > 3.0f) {
      s_auto.forwardSign = vx * hx + vz * hz < 0 ? -1.0f : 1.0f;
    }
    /* between the way it moves and the way its nose points: with the pedal
     * down a kart slides, and its nose is where it will be going */
    n = n > 1e-3f ? s_auto.forwardSign / n : 0.0f;
    hx = vx / speed * (1.0f - s_auto.blend) + hx * n * s_auto.blend;
    hz = vz / speed * (1.0f - s_auto.blend) + hz * n * s_auto.blend;
  } else {
    hx *= s_auto.forwardSign == 0.0f ? 1.0f : s_auto.forwardSign;
    hz *= s_auto.forwardSign == 0.0f ? 1.0f : s_auto.forwardSign;
  }
  angle = atan2f(hx * tz - hz * tx, hx * tx + hz * tz);
  /* The point is behind the kart (it bounced off a wall and faces the
   * wrong way): keep turning the way it began to, or the wheel would flip
   * from one lock to the other each time the point passes dead astern and
   * the kart would run straight on the wrong way. */
  if (fabsf(angle) > 1.7f) {
    if (s_auto.around == 0) {
      s_auto.around = angle < 0 ? -1 : 1;
    }
    angle = (float)s_auto.around * fabsf(angle);
  } else if (fabsf(angle) < 1.2f) {
    s_auto.around = 0;
  }
  steer = angle * s_auto.gain * (float)s_auto.sign;
  steer = steer < -1.0f ? -1.0f : steer > 1.0f ? 1.0f : steer;
  /* The pedal stays down the whole race. In this game letting go of it in
   * a turn and pressing it again starts a slide that takes the kart from
   * top speed down to walking pace, and getting the speed back takes
   * seconds; a kart that never lets go only runs a little wide. */
  accel = s_goal.set && challenge_kart() != NULL ? s_goal.accel : 1.0f;
  /* Items, and a hop in a turn. A hop's landing starts a drift, which adds
   * speed and holds a shield, but only while the kart's nose is more than
   * ten degrees off the way it moves (clCarObject::PerFrameStep ends the
   * drift otherwise, in the frame it began): so the hop comes once the kart
   * slides that much, which it does in every turn with the pedal down.
   * Only in a race (its own karts, its item roulette), not in the
   * challenge games. */
  if (challenge_kart() == NULL && s_auto.on) {
    int drifting = ((const unsigned char*)car)[CAR_DRIFTING] != 0;
    float slip = 0.0f;
    if (drifting && !s_auto.drifting && auto_events()) {
      fprintf(stderr, "autodrive: drift (shield) begins at retrace %u\n", (unsigned)s_at);
    }
    s_auto.drifting = drifting;
    auto_items(manager, entry, car, m, hx, hz);
    if (s_auto.hopWait > 0) {
      s_auto.hopWait--;
    }
    if (speed > 5.0f) {
      float fx = m[8] * s_auto.forwardSign, fz = m[10] * s_auto.forwardSign;
      slip = atan2f(vx * fz - vz * fx, vx * fx + vz * fz);
    }
    s_auto.slip = slip;
    if (s_auto.hops && s_auto.hopStep == 0 && s_auto.hopWait == 0 && s_auto.backing == 0 && !drifting && speed > 5.0f &&
        fabsf(slip) > s_auto.hopAngle && fabsf(angle) < 1.2f && !IsJumping__11clCarObjectFv(car) &&
        !IsAirborne__11clCarObjectFv(car)) {
      s_auto.hopStep = 1;
      s_auto.hopWait = 90;
      s_auto.hopsMade++;
    }
    if (s_auto.backing == 0) {
      auto_hop(&accel, &brake);
    } else {
      s_auto.hopStep = 0;
    }
  }
  if (s_auto.trace != NULL) {
    if (!s_auto.on) {
      steer = s_axis[0], accel = s_axis[1], brake = s_axis[2];
    }
    const ItemSelectView* sel =
        challenge_kart() == NULL && (manager == g_pathManager || manager == g_vsPathManager) ? g_itemSelects[own] : NULL;
    fprintf(s_auto.trace, "%u %d %d %.1f %.1f %.1f %.2f %.3f %.2f %.0f %d %.1f %.3f %.3f %d %d %d %d %.3f\n", (unsigned)s_at, s_auto.node,
            s_auto.lap, (double)m[12], (double)m[13], (double)m[14], (double)speed, (double)angle, (double)steer,
            (double)(accel - brake), s_auto.backing, (double)g_raceTimeRemaining, (double)atan2f(vx, vz),
            (double)atan2f(m[8] * s_auto.forwardSign, m[10] * s_auto.forwardSign),
            challenge_kart() == NULL ? IsJumping__11clCarObjectFv(car) : 0,
            challenge_kart() == NULL ? ((const unsigned char*)car)[CAR_DRIFTING] : 0,
            sel != NULL && sel->timer == 0 && sel->slot >= 0 && sel->slot < 10 ? sel->slots[sel->slot].itemId : -1,
            s_held[MKGP2PC_CONTROL_ITEM] != 0, (double)s_auto.bend);
  }
  s_auto.active = 1;
  s_auto.angle = angle;
  s_auto.targetDistance = distance;
  /* Two seconds without getting anywhere (against a wall, nose in a
   * corner; the kart may still shake about): back away for a second and a
   * half with the wheel the other way, then go on. */
  if (s_auto.backing > 0) {
    s_auto.backing--;
    s_auto.stuck = 0;
    auto_axes(-steer, 0, 1);
    return;
  }
  if (s_auto.stuck == 0) {
    s_auto.mark[0] = m[12], s_auto.mark[1] = m[14];
  }
  if (++s_auto.stuck >= 120) {
    float dx = m[12] - s_auto.mark[0], dz = m[14] - s_auto.mark[1];
    if (dx * dx + dz * dz < 60.0f * 60.0f) {
      s_auto.backing = 90;
    }
    s_auto.stuck = 0;
  }
  auto_axes(steer, accel, brake);
}

void mkgp2pc_control_host(const Mkgp2pcControlHost* host) { s_hooks = host; }
volatile int mkgp2pc_control_speed = -1;
volatile int mkgp2pc_full_speed;

int mkgp2pc_control_inputs(Mkgp2pcControlInputs* in) {
  memset(in, 0, sizeof(*in));
  if (!s_used) {
    return 0;
  }
  for (int i = 0; i < MKGP2PC_CONTROL_BUTTONS; i++) {
    in->button[i] = s_held[i] != 0;
  }
  for (int i = 0; i < 3; i++) {
    in->axisSet[i] = s_axisSet[i];
    in->axis[i] = s_axis[i];
  }
  return 1;
}

/* A recording without graphics (MKGP2PC_RECORD=<folder>, the executable
 * without graphics only): the script's commands and what the control port
 * puts on the switches and pedals go to <folder>/input.txt as script lines
 * of the retrace they are applied in, as the graphics build's input.txt has
 * them; `record` adds what a playback starts from (backup_start.bin,
 * card_start.bin, trail.bin, state.txt: docs/port/crash_trail.md, Step 3).
 * The control port's memory writes and calls are not in it. */
extern void (*mkgp2pc_script_record)(uint32_t at, const char* cmd); /* port/nogfx/input_script.c */
int mkgp2pc_baseboard_save_start(const char* path);                  /* port/platform/triforce/baseboard.c */
int mkgp2pc_card_save_start(const char* path);                       /* port/platform/triforce/card_reader.c */
int mkgp2pc_trail_save(const char* path);                            /* port/nogfx/os_min.c */
static FILE* s_recFile;
static char s_recDir[400];
static void rec_line(uint32_t at, const char* cmd) {
  if (s_recFile != NULL) {
    fprintf(s_recFile, "%u %.40s\n", (unsigned)at, cmd);
  }
}
static void rec_open(void) {
  const char* dir = getenv("MKGP2PC_RECORD");
  char path[460];
  if (dir == NULL || *dir == 0 || mkgp2pc_script_record != NULL) {
    return; /* the graphics build keeps its own */
  }
  snprintf(s_recDir, sizeof(s_recDir), "%s", dir);
  snprintf(path, sizeof(path), "%s/input.txt", s_recDir);
  s_recFile = fopen(path, "w");
  if (s_recFile == NULL) {
    fprintf(stderr, "control: cannot write %s; no recording\n", path);
    return;
  }
  mkgp2pc_script_record = rec_line;
}
#ifdef _WIN32
#define rec_environ _environ
#else
extern char** environ;
#define rec_environ environ
#endif
/* what a playback of input.txt starts from; 0 without a recording */
static int rec_write(void) {
  char path[460];
  FILE* f;
  if (s_recFile == NULL) {
    return 0;
  }
  fflush(s_recFile);
  snprintf(path, sizeof(path), "%s/backup_start.bin", s_recDir);
  mkgp2pc_baseboard_save_start(path);
  snprintf(path, sizeof(path), "%s/card_start.bin", s_recDir);
  mkgp2pc_card_save_start(path);
  snprintf(path, sizeof(path), "%s/trail.bin", s_recDir);
  mkgp2pc_trail_save(path);
  snprintf(path, sizeof(path), "%s/state.txt", s_recDir);
  f = fopen(path, "w");
  if (f != NULL) {
    fprintf(f, "retrace %u\n", (unsigned)s_at);
    for (char** e = rec_environ; e != NULL && *e != NULL; e++) {
      if (strncmp(*e, "MKGP2", 5) == 0 && mkgp2pc_env_secret(*e)) {
        fprintf(f, "hidden %.*s\n", (int)strcspn(*e, "="), *e);
      } else if (strncmp(*e, "MKGP2", 5) == 0) {
        fprintf(f, "env %s\n", *e);
      }
    }
    fclose(f);
  }
  return 1;
}
/* a switch or pedal value as the script line that sets it, when it changed */
static void rec_value(int which, unsigned value, const char* fmt) {
  static long last[5] = {-1, -1, -1, -1, -1};
  char cmd[40];
  if (s_recFile == NULL || last[which] == (long)value) {
    return;
  }
  last[which] = (long)value;
  snprintf(cmd, sizeof(cmd), fmt, value);
  rec_line(s_at, cmd);
}

/* The bring-up executable has no keyboard to merge with: the controls go
 * to the board stand-ins directly, as port/gfx/video_aurora.c does it. */
static void apply_direct(void) {
  uint8_t sw[5] = {0, 0, 0, 0, 0};
  Mkgp2pcControlInputs in;
  if (!mkgp2pc_control_inputs(&in)) {
    return;
  }
  float steer = in.axisSet[0] ? in.axis[0] : 0.0f;
  steer += (in.button[MKGP2PC_CONTROL_RIGHT] ? 1.0f : 0.0f) - (in.button[MKGP2PC_CONTROL_LEFT] ? 1.0f : 0.0f);
  steer = steer < -1.0f ? -1.0f : steer > 1.0f ? 1.0f : steer;
  const uint16_t an0 = (uint16_t)(0x8000 + (int)(steer * 0x7FFF));
  const uint16_t an1 = in.button[MKGP2PC_CONTROL_ACCEL] ? 0xFFFF : (uint16_t)(in.axis[1] * 0xFFFF);
  const uint16_t an2 = in.button[MKGP2PC_CONTROL_BRAKE] ? 0xFFFF : (uint16_t)(in.axis[2] * 0xFFFF);
  mkgp2pc_jvs_set_analog(0, an0);
  mkgp2pc_jvs_set_analog(1, an1);
  mkgp2pc_jvs_set_analog(2, an2);
  rec_value(0, an0, "an0=%x");
  rec_value(1, an1, "an1=%x");
  rec_value(2, an2, "an2=%x");
  sw[2] = (uint8_t)((in.button[MKGP2PC_CONTROL_ITEM] ? 0x20 : 0) | (in.button[MKGP2PC_CONTROL_CANCEL] ? 0x02 : 0));
  if (mkgp2pc_debug_on()) {
    sw[2] |= (uint8_t)((in.button[MKGP2PC_CONTROL_DEVUP] ? 0x80 : 0) | (in.button[MKGP2PC_CONTROL_DEVDOWN] ? 0x40 : 0) |
                       (in.button[MKGP2PC_CONTROL_DEVSUB] ? 0x10 : 0) | (in.button[MKGP2PC_CONTROL_DEVSTART] ? 0x02 : 0));
  }
  mkgp2pc_jvs_set_switches(sw, 5);
  const uint8_t op = (uint8_t)((mkgp2pc_card_enabled() ? 0 : 0x01) | (in.button[MKGP2PC_CONTROL_TEST] ? 0x40 : 0) |
                               (in.button[MKGP2PC_CONTROL_SERVICE] ? 0x80 : 0));
  mkgp2pc_baseboard_set_operator_switches(op);
  rec_value(3, sw[2], "sw=00,00,%02x");
  rec_value(4, op, "op=%x");
}

static void start(void) {
  const char* e = getenv("MKGP2PC_CONTROL");
  rec_open();
  int port = e != NULL ? atoi(e) : 0;
  struct sockaddr_in a;
  int on = 1;
  s_state = -1;
  if (e == NULL || *e == 0 || strcmp(e, "0") == 0) {
    return;
  }
  if (port < 1024 || port > 65535) {
    fprintf(stderr, "control: MKGP2PC_CONTROL=%s is not a port number (1024..65535); the control port stays closed\n", e);
    return;
  }
#ifdef _WIN32
  {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
      return;
    }
  }
#endif
  s_listen = socket(AF_INET, SOCK_STREAM, 0);
  if (s_listen == NO_SOCKET) {
    return;
  }
#ifndef _WIN32
  /* (on Windows the option would let a second copy take the same port) */
  setsockopt(s_listen, SOL_SOCKET, SO_REUSEADDR, (const char*)&on, sizeof(on));
#else
  (void)on;
#endif
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons((uint16_t)port);
  a.sin_addr.s_addr = htonl(0x7F000001); /* this machine only */
  if (bind(s_listen, (struct sockaddr*)&a, sizeof(a)) != 0 || listen(s_listen, MAX_CLIENTS) != 0) {
    fprintf(stderr, "control: port %d on 127.0.0.1 cannot be opened (is another copy using it?)\n", port);
    close_host(s_listen);
    s_listen = NO_SOCKET;
    return;
  }
  non_blocking(s_listen);
  for (int i = 0; i < MAX_CLIENTS; i++) {
    s_clients[i].s = NO_SOCKET;
  }
  s_state = 1;
  fprintf(stderr, "control: development control port open on 127.0.0.1:%d (MKGP2PC_CONTROL)\n", port);
}

static void drop(Client* c) {
  if (c->s != NO_SOCKET) {
    close_host(c->s);
  }
  free(c->out);
  memset(c, 0, sizeof(*c));
  c->s = NO_SOCKET;
}

static void flush(Client* c) {
  while (c->s != NO_SOCKET && c->outLen != 0) {
    int n = (int)send(c->s, c->out, (int)c->outLen, 0);
    if (n <= 0) {
      if (!would_block()) {
        drop(c);
      }
      return;
    }
    memmove(c->out, c->out + n, c->outLen - (size_t)n);
    c->outLen -= (size_t)n;
  }
}

static void say(Client* c, const char* fmt, ...) {
  char line[1200];
  va_list ap;
  int n;
  va_start(ap, fmt);
  n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
  va_end(ap);
  if (n < 0 || c->s == NO_SOCKET) {
    return;
  }
  if (n > (int)sizeof(line) - 2) {
    n = (int)sizeof(line) - 2;
  }
  line[n++] = '\n';
  if (c->outLen + (size_t)n > OUT_MAX) { /* nobody reads: let go */
    drop(c);
    return;
  }
  if (c->out == NULL) {
    c->out = (char*)malloc(OUT_MAX);
    if (c->out == NULL) {
      drop(c);
      return;
    }
  }
  memcpy(c->out + c->outLen, line, (size_t)n);
  c->outLen += (size_t)n;
}

static int button_of(const char* name) {
  for (int i = 0; i < MKGP2PC_CONTROL_BUTTONS; i++) {
    if (strcmp(name, s_buttonNames[i]) == 0) {
      return i;
    }
  }
  return -1;
}

/* "name", "name+0x10", "0x1234": an address in this process */
void mkgp2pc_os_slots(int* threads, int* queues, int* alarms, int* armed); /* port/nogfx/os_thread.c */
void mkgp2pc_mediaboard_waiting(int* later, int* answers);                 /* triforce/mediaboard.c */
void mkgp2pc_netlink_in_use(int* sockets, int* channels);                  /* triforce/netlink.c */
void mkgp2pc_acsock_busy(int* sockets, int* channels);                     /* port/patches/parts/acsocket.inc */

static int address_of(const char* text, uintptr_t* addr) {
  char name[128];
  char* end;
  const char* plus = strchr(text, '+');
  size_t n = plus != NULL ? (size_t)(plus - text) : strlen(text);
  unsigned long off = plus != NULL ? strtoul(plus + 1, NULL, 0) : 0;
  if (n == 0 || n >= sizeof(name)) {
    return 0;
  }
  memcpy(name, text, n);
  name[n] = 0;
  *addr = (uintptr_t)strtoul(name, &end, 0);
  if (*end != 0) {
    if (s_hooks == NULL || s_hooks->symbol == NULL || !s_hooks->symbol(name, addr)) {
      return 0;
    }
  }
  *addr += off;
  return 1;
}

static int readable(uintptr_t addr, size_t size) {
  return s_hooks != NULL && s_hooks->readable != NULL && s_hooks->readable(addr) >= size;
}

/* Where the game is, in one line, for the log and the folders written when
 * it dies or stalls (docs/port/crash_trail.md): enough to say which screen
 * a crash came from and to find the same place when the recorded inputs are
 * played back. Reads plain variables only: it may run in a dying thread. */
extern int g_gameMode, g_cupId, g_roundIndex, g_longRoundFlag, g_reverseRoundFlag;
static const char* where_flow(int flow) {
  switch (flow) {
  case -1: return "boot screens, before the game's main loop";
  case MKGP2PC_FLOW_MENU: return "attract loop and selection screens (kart2)";
  case MKGP2PC_FLOW_RACE: return "race (GameMain)";
  case MKGP2PC_FLOW_TEST: return "test menu";
  case MKGP2PC_FLOW_CHALLENGE: return "challenge game";
  case MKGP2PC_FLOW_SPRITE_VIEW: return "sprite viewer";
  case MKGP2PC_FLOW_FLASH_VIEW: return "flash viewer";
  default: return "another flow";
  }
}
/* the kart2 flow's steps, named as enum FlowStep of include/game/GameIds.h */
static const char* where_scene(int scene) {
  switch (scene) {
  case 2: return "title";
  case 6: return "figure";
  case 7: return "entry";
  case 9: return "card";
  case 11: return "class";
  case 13: return "character";
  case 15: return "kart";
  case 19: return "photo (namcam)";
  case 21: return "cup";
  case 23: return "course";
  case 25: return "course (versus)";
  case 27: return "round";
  case 33: return "item";
  case 34: return "roulette";
  case 37: return "GP notice";
  case 38: return "TA notice";
  case 39: return "versus notice";
  case 42: return "finished";
  case 48: return "figure (versus)";
  case 49: return "entry (versus)";
  default: return "";
  }
}
void mkgp2pc_where(char* out, size_t size, unsigned retrace) {
  static const char* const modes[] = {"GP", "TA", "VS"};
  const int flow = mkgp2pc_nav_current_flow(), scene = mkgp2pc_nav_current_scene();
  const int menu = s_hooks != NULL && s_hooks->menu_open != NULL ? s_hooks->menu_open() : 0;
  const int paused = s_hooks != NULL && s_hooks->paused != NULL ? s_hooks->paused() : 0;
  const char* race = "";
  if (flow == MKGP2PC_FLOW_RACE) {
    race = g_raceEnded ? ", race over" : IsRaceStarted__Fv() ? ", racing" : ", before the start";
  }
  snprintf(out, size,
           "retrace %u, %s, scene %d%s%s, %s cup %d round %d%s%s, time %.2f%s, cabinet %d%s%s%s%s",
           retrace, where_flow(flow), scene, where_scene(scene)[0] ? " " : "", where_scene(scene),
           g_gameMode >= 0 && g_gameMode <= 2 ? modes[g_gameMode] : "mode ?", g_cupId, g_roundIndex,
           g_longRoundFlag ? " long" : "", g_reverseRoundFlag ? " reverse" : "", (double)g_raceTimeRemaining, race,
           (int)(signed char)g_backupData[0x21], g_isCommHost ? " (host)" : "",
           mkgp2pc_nav_link_error_shown() ? ", link error screen" : "", menu ? ", port menu open" : "",
           paused ? ", paused" : "");
}

/* MKGP2PC_FRAME_TRACE=<file>: one line a retrace with what tells two runs
 * apart (docs/port/crash_trail.md, "Playing it back"): flow, screen, the
 * game's random number state, the race's TIME and every kart's position,
 * floats as their bits, then L (the main thread's takings of the
 * "interrupts" lock), T and S (bytes of the real-time trail's times and
 * sound steps so far). Two traces differ from the first retrace the runs
 * went apart. */
extern unsigned long mkgp2pc_rand_next;
extern volatile uint64_t mkgp2pc_main_locks;                               /* os_thread.c */
extern uint32_t mkgp2pc_trail_time_bytes(void), mkgp2pc_trail_sound_bytes(void); /* os_min.c */
void mkgp2pc_frame_trace(uint32_t retrace) {
  static FILE* f;
  static int looked;
  if (!looked) {
    const char* path = getenv("MKGP2PC_FRAME_TRACE");
    looked = 1;
    f = path != NULL && path[0] != 0 ? fopen(path, "w") : NULL;
  }
  if (f == NULL) {
    return;
  }
  union {
    float f;
    uint32_t u;
  } t = {g_raceTimeRemaining};
  fprintf(f, "%u %d %d %08lx %08x", (unsigned)retrace, mkgp2pc_nav_current_flow(), mkgp2pc_nav_current_scene(),
          mkgp2pc_rand_next, t.u);
  for (int i = 0; i < 4; i++) {
    void* car = race_objects_live() ? g_carObjects[i] : NULL;
    const float* m = car != NULL ? GetTransformMatrix__11clCarObjectFv(car) : NULL;
    if (m != NULL) {
      uint32_t b[3];
      memcpy(b, m + 12, sizeof(b));
      fprintf(f, " %08x,%08x,%08x", b[0], b[1], b[2]);
    }
  }
  fprintf(f, " L%llu T%u S%u", (unsigned long long)mkgp2pc_main_locks, mkgp2pc_trail_time_bytes(),
          mkgp2pc_trail_sound_bytes());
  fputc('\n', f);
  if (retrace % 600 == 0) {
    fflush(f);
  }
}

static void cmd_status(Client* c) {
  say(c, "= retrace %u", (unsigned)s_at - 1);
  say(c, "= paused %d", s_hooks != NULL && s_hooks->paused != NULL ? s_hooks->paused() : 0);
  say(c, "= menu %d", s_hooks != NULL && s_hooks->menu_open != NULL ? s_hooks->menu_open() : 0);
  say(c, "= flow %d", mkgp2pc_nav_current_flow());
  say(c, "= flow_ticks %u", mkgp2pc_nav_flow_ticks()); /* stands still while a flow loads: the menu's rows are grey then */
  say(c, "= scene %d", mkgp2pc_nav_current_scene());
  say(c, "= link_error %d", mkgp2pc_nav_link_error_shown());
  say(c, "= cabinet %d", (int)(signed char)g_backupData[0x21]);
  say(c, "= host %d", (int)g_isCommHost);
  say(c, "= debug %d", mkgp2pc_debug_on());
  say(c, "= race_started %d", mkgp2pc_nav_current_flow() == MKGP2PC_FLOW_RACE ? (int)IsRaceStarted__Fv() : 0);
  say(c, "= race_ended %d", (int)g_raceEnded);
  say(c, "= time %.2f", (double)g_raceTimeRemaining);
  say(c, "= autodrive %d", s_auto.on);
  {
    void* car = challenge_kart();
    const float* m = car != NULL ? GetTransformMatrix__11clCarObjectFv(car) : NULL;
    if (m != NULL) { /* the challenge game's kart: where it is and its third axis */
      say(c, "= player %.2f %.2f %.2f axis %.3f %.3f", (double)m[12], (double)m[13], (double)m[14], (double)m[8], (double)m[10]);
    }
  }
}

static void cmd_karts(Client* c) {
  for (int i = 0; i < 4; i++) {
    void* car = race_objects_live() ? g_carObjects[i] : NULL;
    if (car != NULL) {
      const float* m = GetTransformMatrix__11clCarObjectFv(car);
      if (m != NULL) {
        int entry = 0;
        void* manager = path_of(m, &entry);
        char path[96] = "";
        if (manager != NULL) { /* where the game's own ranking has it */
          const PathEntryView* e = path_entry(manager, entry);
          snprintf(path, sizeof(path), " node %d lap %d rank %d time %.3f", e->node, e->lap, e->rank, (double)e->totalTime);
        }
        say(c, "= kart %d%s x %.3f y %.3f z %.3f%s", i, i == own_kart() ? " own" : "", (double)m[12], (double)m[13],
            (double)m[14], path);
      }
    }
  }
}

/* A byte of game memory for `read`/`u32`: in the sanitizer build the
 * script may look at a heap block that has just been freed (poisoned by
 * port/sanitize/heap_redzones.c), which is not the game's fault, so these
 * loads are not checked (and memcpy, which the sanitizer checks, is not
 * used on game memory). */
#if defined(__clang__) || defined(__GNUC__)
__attribute__((no_sanitize("address")))
#endif
static uint8_t peek8(const uint8_t* p) {
  return *(const volatile uint8_t*)p;
}

static void peek(void* out, const uint8_t* p, int n) {
  uint8_t b[4];
  for (int k = 0; k < n; k++) {
    b[k] = peek8(p + k);
  }
  memcpy(out, b, (size_t)n);
}

/* For `w32`: in the sanitizer build memory the game does not hold (poisoned:
 * a block given back, or not handed out yet) is refused. A script reads a
 * pointer some frames before it writes through it, and the block may have
 * been given back in between (giveitems while a race ends). */
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define MKGP2PC_CONTROL_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) && !defined(MKGP2PC_CONTROL_ASAN)
#define MKGP2PC_CONTROL_ASAN 1
#endif
#ifdef MKGP2PC_CONTROL_ASAN
#include <sanitizer/asan_interface.h>
static int given_back(uintptr_t addr, size_t n) {
  return __asan_region_is_poisoned((void*)addr, n) != NULL;
}
#else
static int given_back(uintptr_t addr, size_t n) {
  (void)addr;
  (void)n;
  return 0;
}
#endif

static void cmd_read(Client* c, const char* where, unsigned count, int kind) {
  uintptr_t addr;
  static const unsigned width[] = {1, 4, 4, 2};
  char line[1100];
  if (s_hooks == NULL || s_hooks->readable == NULL) {
    say(c, "error memory cannot be read in this executable");
    return;
  }
  if (!address_of(where, &addr)) {
    say(c, "error no such symbol or address: %s", where);
    return;
  }
  if (count == 0 || count * width[kind] > 4096) {
    say(c, "error at most 4096 bytes at a time");
    return;
  }
  if (!readable(addr, (size_t)count * width[kind])) {
    say(c, "error 0x%08lx is not readable memory", (unsigned long)addr);
    return;
  }
  for (unsigned i = 0; i < count;) {
    int n = snprintf(line, sizeof(line), "= %08lx:", (unsigned long)(addr + i * width[kind]));
    for (unsigned k = 0; k < (kind == 0 ? 32u : 8u) && i < count; k++, i++) {
      const uint8_t* p = (const uint8_t*)addr + i * width[kind];
      uint32_t v32;
      uint16_t v16;
      float f;
      switch (kind) {
      case 0: n += snprintf(line + n, sizeof(line) - (size_t)n, "%s%02x", k % 4 == 0 ? " " : "", peek8(p)); break;
      case 1: peek(&v32, p, 4); n += snprintf(line + n, sizeof(line) - (size_t)n, " %08x", (unsigned)v32); break;
      case 2: peek(&f, p, 4); n += snprintf(line + n, sizeof(line) - (size_t)n, " %.6g", (double)f); break;
      default: peek(&v16, p, 2); n += snprintf(line + n, sizeof(line) - (size_t)n, " %04x", (unsigned)v16); break;
      }
    }
    say(c, "%s", line);
  }
  say(c, "ok");
}

/* "call [fork[=seconds]] <step> [; <step> ...]": runs steps on the game's
 * thread, between two frames, one after the other, for tests that reach a
 * function no play calls (port/tools/direct_call.py, direct_scene.py; under
 * the lockstep checker each call is compared with main.dol's like any
 * other). A step is
 *
 *   <name|addr> <v|i|f|d> [word ...]   calls a function of the game with the
 *       words as its stack arguments (i386 cdecl: an int or a pointer is one
 *       word, a float one word of its bits, a double two words, low first);
 *       the letter says what comes back. Not for functions that return a
 *       structure.
 *   w8|w16|w32 <word> <word>           writes the second word at the first
 *   rep <count> ... end                the steps between, so many times
 *   stop <word>                        leaves the innermost rep if not 0
 *   skip <word>                        ... goes on with its next turn if not 0
 *
 * A word is a number, symbol[+off], f:<float>, d:<double>, $N[+off] for what
 * call N of the line (from 1) returned last (a constructor's object, say),
 * @N for byte N of the scratch buffer (`scratch` gives its address and
 * clears it), or [word][+off]: the 32 bits at that place (up to three deep).
 *
 * With "fork" (not on Windows) the steps happen in a copy of the process,
 * which then ends: a crash or a hang (30 seconds, or as given) ends the copy
 * only, the game itself is not changed, and under the checker the copy
 * writes notes of its own. The answer is each call's last result, separated
 * by ';'. */
static uint32_t s_scratch[4096] __attribute__((aligned(32)));
typedef uint32_t W;
#ifndef _WIN32
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <ucontext.h>
/* port/lockstep/lockstep.c, when the checker is linked in */
void lockstep_child(void (*crash)(int, siginfo_t*, void*)) __attribute__((weak));
const char* lockstep_where(uint32_t host, uint32_t* off) __attribute__((weak));
void lockstep_child_done(void) __attribute__((weak));
#endif
#define MAX_CHAIN 96
#define MAX_REP 4
typedef struct {
  W v;        /* the value, or what is added to the result of call `call` */
  W off[3];   /* added after each of `at` */
  short call; /* 0: none */
  char at;    /* read the 32 bits there, so often */
} CallWord;
typedef struct {
  enum { CALL, WRITE8, WRITE16, WRITE32, REP, END, STOP, SKIP } what;
  uintptr_t fn;
  char kind;
  short no; /* a call's number in the line */
  short to; /* REP, STOP, SKIP: the step of the matching end; END: of its rep */
  int n;
  CallWord w[24];
} CallStep;
static W call_now(uintptr_t fn, char kind, const W* w, char* out, size_t size);
static int s_noStep;
static volatile int* s_step = &s_noStep; /* the step running, also seen from outside the copy */
#ifndef _WIN32
/* the copy crashed: where, and which address it wanted, into the shared page
 * behind the step (an address near 0: most likely an argument that no caller
 * would pass) */
static void child_crash(int sig, siginfo_t* si, void* ctx) {
  uint32_t eip = (uint32_t)((ucontext_t*)ctx)->uc_mcontext.gregs[14 /* REG_EIP */], off = 0;
  const char* name = lockstep_where ? lockstep_where(eip, &off) : NULL;
  if (s_step != &s_noStep)
    snprintf((char*)(uintptr_t)(s_step + 1), 300, " at %s+0x%x (0x%x) reading %p", name ? name : "?", (unsigned)off, (unsigned)eip, si->si_addr);
  signal(sig, SIG_DFL);
}
#endif

static W word_now(const CallWord* w, const W* res) {
  W v = w->v + (w->call ? res[w->call] : 0);
  for (int k = 0; k < w->at; k++) {
    memcpy(&v, (const void*)(uintptr_t)v, 4);
    v += w->off[k];
  }
  return v;
}

static void run_chain(const CallStep* step, int count, char* out, size_t size) {
  static char last[MAX_CHAIN + 1][32];
  W res[MAX_CHAIN + 1];
  int turns[MAX_CHAIN];
  size_t used = 0;
  int calls = 0;
  memset(res, 0, sizeof res);
  memset(last, 0, sizeof last);
  for (int k = 0; k < count; k++) {
    const CallStep* s = &step[k];
    W w[24];
    *s_step = k + 1;
    for (int i = 0; i < 24; i++) w[i] = i < s->n ? word_now(&s->w[i], res) : 0;
    switch (s->what) {
    case CALL:
      res[s->no] = call_now(s->fn, s->kind, w, last[s->no], sizeof last[0]);
      if (s->no > calls) calls = s->no;
      break;
    case WRITE8: *(uint8_t*)(uintptr_t)w[0] = (uint8_t)w[1]; break;
    case WRITE16: *(uint16_t*)(uintptr_t)w[0] = (uint16_t)w[1]; break;
    case WRITE32: *(W*)(uintptr_t)w[0] = w[1]; break;
    case REP: turns[k] = (int)w[0]; if (turns[k] <= 0) k = s->to; break;
    case END: if (--turns[s->to] > 0) k = s->to; break;
    case STOP: if (w[0] != 0) k = s->to; break;
    case SKIP: if (w[0] != 0) k = s->to - 1; break;
    }
  }
  out[0] = 0;
  for (int k = 1; k <= calls && used < size; k++)
    used += (size_t)snprintf(out + used, size - used, "%s%s", k > 1 ? "; " : "", last[k][0] ? last[k] : "-");
}

/* one word of a step; 0: not one. A double takes two. */
static int word_of(const char* tok, CallWord* w, int room, int calls) {
  char text[160];
  uintptr_t a;
  memset(w, 0, sizeof *w);
  if (strncmp(tok, "f:", 2) == 0) {
    float f = strtof(tok + 2, NULL);
    memcpy(&w->v, &f, 4);
  } else if (strncmp(tok, "d:", 2) == 0) {
    double d = strtod(tok + 2, NULL);
    W two[2];
    if (room < 2) return 0;
    memset(w + 1, 0, sizeof *w);
    memcpy(two, &d, 8);
    w[0].v = two[0], w[1].v = two[1];
    return 2;
  } else if (tok[0] == '[') {
    const char* close = strrchr(tok, ']');
    if (close == NULL || (close[1] != 0 && close[1] != '+')) return 0;
    snprintf(text, sizeof text, "%.*s", (int)(close - tok - 1), tok + 1);
    if (word_of(text, w, 1, calls) != 1 || w->at == 3) return 0;
    w->off[(int)w->at++] = close[1] ? (W)strtoll(close + 2, NULL, 0) : 0;
  } else if (tok[0] == '$') {
    char* end;
    w->call = (short)strtol(tok + 1, &end, 10);
    if (w->call < 1 || w->call > calls || (*end != 0 && *end != '+')) return 0;
    w->v = *end ? (W)strtoll(end + 1, NULL, 0) : 0;
  } else if (tok[0] == '@') {
    long off = strtol(tok + 1, NULL, 0);
    if (off < 0 || off >= (long)sizeof s_scratch) return 0;
    w->v = (W)((uintptr_t)s_scratch + (uintptr_t)off);
  } else if (((tok[0] >= '0' && tok[0] <= '9') || tok[0] == '-') && strchr(tok, '+') == NULL) {
    w->v = (W)strtoll(tok, NULL, 0);
  } else if (address_of(tok, &a)) {
    w->v = (W)a;
  } else {
    return 0;
  }
  return 1;
}

static void cmd_call(Client* c, const char* arg) {
  static const char* const kWords[] = {"", "w8", "w16", "w32", "rep", "end", "stop", "skip"};
  static const int kCount[] = {0, 2, 2, 2, 1, 0, 1, 1};
  static CallStep step[MAX_CHAIN];
  int count = 0, calls = 0, fork_it = 0, seconds = 30, open[MAX_REP], depth = 0;
  char out[1100];
  if (strncmp(arg, "fork", 4) == 0 && (arg[4] == ' ' || arg[4] == '=')) {
    fork_it = 1;
    if (arg[4] == '=') seconds = atoi(arg + 5);
    arg = strchr(arg, ' ') ? strchr(arg, ' ') : "";
  }
  memset(step, 0, sizeof step);
  const char* p = arg;
  for (;;) {
    char name[160], tok[160];
    int used = 0, back = calls;
    if (sscanf(p, "%159s%n", name, &used) != 1) break;
    p += used;
    if (count == MAX_CHAIN) {
      say(c, "error at most %d steps in a line", MAX_CHAIN);
      return;
    }
    CallStep* s = &step[count];
    s->what = CALL;
    for (int k = 1; k < 8; k++)
      if (strcmp(name, kWords[k]) == 0) s->what = k;
    if (s->what == CALL) {
      if (sscanf(p, "%159s%n", tok, &used) != 1 || strchr("vifd", tok[0]) == NULL || tok[1] != 0) {
        say(c, "error %s: v, i, f or d must follow (what it returns)", name);
        return;
      }
      p += used;
      if (!address_of(name, &s->fn)) {
        say(c, "error no such symbol: %s", name);
        return;
      }
      s->kind = tok[0];
      s->no = (short)++calls;
    }
    while (sscanf(p, "%159s%n", tok, &used) == 1) {
      p += used;
      if (strcmp(tok, ";") == 0) break;
      int got = s->n < 24 ? word_of(tok, &s->w[s->n], 24 - s->n, back) : -1;
      if (got <= 0) {
        say(c, got < 0 ? "error more than 24 words: %s" : "error not a word here: %s", tok);
        return;
      }
      s->n += got;
    }
    if (s->what != CALL && s->n != kCount[s->what]) {
      say(c, "error %s takes %d words", name, kCount[s->what]);
      return;
    }
    if ((s->what >= END && depth == 0) || (s->what == REP && depth == MAX_REP)) {
      say(c, "error %s: %s", name, depth ? "too deep" : "not in a rep");
      return;
    }
    if (s->what == REP) open[depth++] = count;
    else if (s->what == END) {
      s->to = (short)open[--depth];
      step[s->to].to = (short)count;
    } else if (s->what >= STOP) s->to = (short)open[depth - 1];
    count++;
  }
  if (count == 0 || depth != 0) {
    say(c, count ? "error rep without its end" : "error call [fork] <name|addr> <v|i|f|d> [word ...] [; ...]");
    return;
  }
  for (int k = 0; k < count; k++) /* (its rep's step until now) */
    if (step[k].what == STOP || step[k].what == SKIP) step[k].to = step[step[k].to].to;
#ifndef _WIN32
  if (fork_it) {
    int fd[2];
    fflush(NULL);
    if (pipe(fd) != 0) {
      say(c, "error pipe");
      return;
    }
    if (s_step == &s_noStep) {
      void* m = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
      if (m != MAP_FAILED) s_step = m;
    }
    if (s_step != &s_noStep) s_step[1] = 0;
    pid_t pid = fork();
    if (pid == 0) {
      close(fd[0]);
      struct sigaction sa;
      memset(&sa, 0, sizeof sa);
      sa.sa_sigaction = child_crash;
      sa.sa_flags = SA_SIGINFO;
      sigaction(SIGBUS, &sa, NULL);
      sigaction(SIGFPE, &sa, NULL);
      sigaction(SIGILL, &sa, NULL);
      if (lockstep_where && lockstep_where(0xFFFFFFFFu, &(uint32_t){0})) lockstep_child(child_crash);
      else sigaction(SIGSEGV, &sa, NULL);
      run_chain(step, count, out, sizeof out);
      if (lockstep_child_done) lockstep_child_done();
      if (write(fd[1], out, strlen(out) + 1) < 0) {
      }
      _exit(0);
    }
    close(fd[1]);
    if (pid < 0) {
      close(fd[0]);
      say(c, "error fork");
      return;
    }
    int status = 0, waited = 0;
    while (waitpid(pid, &status, WNOHANG) == 0) {
      if (++waited > seconds * 100) {
        kill(pid, SIGILL); /* (child_crash says where it was) */
        usleep(200000);
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        close(fd[0]);
        say(c, "error hung in step %d (stopped after %d s)%s, pid %d", *s_step, seconds,
            s_step != &s_noStep ? (const char*)(uintptr_t)(s_step + 1) : "", (int)pid);
        return;
      }
      usleep(10000);
    }
    ssize_t got = read(fd[0], out, sizeof out - 1);
    close(fd[0]);
    if (WIFSIGNALED(status) || got <= 0) {
      say(c, "error crashed in step %d (signal %d)%s, pid %d", *s_step, WIFSIGNALED(status) ? WTERMSIG(status) : 0,
          s_step != &s_noStep ? (const char*)(uintptr_t)(s_step + 1) : "", (int)pid);
      return;
    }
    out[got] = 0;
    say(c, "= %s pid %d", out, (int)pid);
    say(c, "ok");
    return;
  }
#else
  if (fork_it) {
    say(c, "error call fork: not on Windows");
    return;
  }
#endif
  run_chain(step, count, out, sizeof out);
  say(c, "= %s", out);
  say(c, "ok");
}

static W call_now(uintptr_t fn, char kind, const W* w, char* out, size_t size) {
  W r = 0;
  out[0] = 0;
#define ARGS w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11], w[12], w[13], w[14], w[15], \
             w[16], w[17], w[18], w[19], w[20], w[21], w[22], w[23]
#define PARAMS W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W, W
  switch (kind) {
  case 'v':
    ((void (*)(PARAMS))fn)(ARGS);
    break;
  case 'i':
    r = ((W(*)(PARAMS))fn)(ARGS);
    snprintf(out, size, "0x%08lx", (unsigned long)r);
    break;
  case 'f': {
    float f = ((float (*)(PARAMS))fn)(ARGS);
    memcpy(&r, &f, 4);
    snprintf(out, size, "0x%08lx %.9g", (unsigned long)r, (double)f);
    break;
  }
  case 'd':
    snprintf(out, size, "%.17g", ((double (*)(PARAMS))fn)(ARGS));
    break;
  }
#undef ARGS
#undef PARAMS
  return r;
}

static void command(Client* c, char* line) {
  char word[64] = "";
  static char arg[LINE_MAX_];
  arg[0] = 0;
  double value = 0;
  unsigned count = 0;
  int fields = sscanf(line, " %63s %3999[^\n]", word, arg);
  int b;
  if (fields < 1) {
    return; /* empty line */
  }
  if (!c->greeted) {
    if (strcmp(word, "mkgp2ctl") != 0) {
      drop(c);
      return;
    }
    c->greeted = 1;
    say(c, "ok mkgp2-pc control 1");
    return;
  }
  if (strcmp(word, "status") == 0) {
    cmd_status(c);
    say(c, "ok");
  } else if (strcmp(word, "karts") == 0) {
    cmd_karts(c);
    say(c, "ok");
  } else if (strcmp(word, "tally") == 0) {
    /* the game's own counters of this race, for every kart (RankLog.cpp's patch) */
    for (int i = 0; i < 4; i++) {
      say(c, "= kart %d%s used %d hit_given %d hit_taken %d blocked %d hops %d boxes %d touched %d replayed %d missed %d unseen %d use_waits %d use_ms %d use_dropped %d box_ask %d roulette %d",
          i, i == own_kart() ? " own" : "", mkgp2pc_race_tally_get(i, 1), mkgp2pc_race_tally_get(i, 2),
          mkgp2pc_race_tally_get(i, 3), mkgp2pc_race_tally_get(i, 4), mkgp2pc_race_tally_get(i, 5),
          mkgp2pc_race_tally_get(i, 6), mkgp2pc_race_tally_get(i, 7), mkgp2pc_race_tally_get(i, 8),
          mkgp2pc_race_tally_get(i, 9), mkgp2pc_race_tally_get(i, 10), mkgp2pc_race_tally_get(i, 11),
          mkgp2pc_race_tally_get(i, 12), mkgp2pc_race_tally_get(i, 13), mkgp2pc_race_tally_get(i, 14),
          mkgp2pc_race_tally_get(i, 15));
    }
    say(c, "ok");
  } else if (strcmp(word, "overlay") == 0) {
    /* what the game's debug overlay says on the frame just made */
    for (int i = 0;; i++) {
      int layer, column, row;
      const char* text;
      if (!mkgp2pc_debug_overlay_get(i, &layer, &column, &row, &text)) {
        break;
      }
      say(c, "= layer %d column %d row %d: %s", layer, column, row, text);
    }
    say(c, "ok");
  } else if (strcmp(word, "press") == 0 || strcmp(word, "hold") == 0) {
    char name[32] = "";
    int frames = 6;
    sscanf(arg, "%31s %d", name, &frames);
    b = button_of(name);
    if (b < 0) {
      say(c, "error no such button: %s (left right accel brake item cancel test service devup devdown devstart devsub)", name);
      return;
    }
    s_held[b] = word[0] == 'h' ? -1 : frames < 1 ? 1 : frames;
    s_used = 1;
    say(c, "ok");
  } else if (strcmp(word, "release") == 0) {
    b = button_of(arg);
    if (strcmp(arg, "all") == 0 || arg[0] == 0) {
      memset(s_held, 0, sizeof(s_held));
      memset(s_axisSet, 0, sizeof(s_axisSet));
      memset(s_axis, 0, sizeof(s_axis));
      s_auto.on = 0;
      s_auto.itemDown = s_auto.hopStep = 0;
    } else if (b >= 0) {
      s_held[b] = 0;
    } else {
      say(c, "error no such button: %s", arg);
      return;
    }
    say(c, "ok");
  } else if (strcmp(word, "cardfault") == 0) {
    /* For tests of the game's card errors (port/platform/triforce/
     * card_reader.c): "cardfault <cmd hex|any> <three status chars|mute>
     * [times]", "cardfault off". */
    char which[16] = "", status[16] = "";
    int times = 1;
    int n = sscanf(arg, "%15s %15s %d", which, status, &times);
    if (n >= 1 && strcmp(which, "off") == 0) {
      mkgp2pc_card_fault(-1, "---", 0);
    } else if (n >= 2) {
      int cmd = strcmp(which, "any") == 0 ? -1 : (int)strtol(which, NULL, 16);
      if (strcmp(status, "mute") != 0 && strlen(status) != 3) {
        say(c, "error cardfault <cmd hex|any> <status chars, 3, '-' keeps one|mute> [times] | cardfault off");
        return;
      }
      mkgp2pc_card_fault(cmd, strcmp(status, "mute") == 0 ? NULL : status, times < 1 ? 1 : times);
    } else if (n >= 1) {
      say(c, "error cardfault <cmd hex|any> <status chars, 3, '-' keeps one|mute> [times] | cardfault off");
      return;
    }
    say(c, "= cardfault left %d", mkgp2pc_card_fault_left());
    say(c, "ok");
  } else if (strcmp(word, "steer") == 0 || strcmp(word, "accel") == 0 || strcmp(word, "brake") == 0) {
    int axis = word[0] == 's' ? 0 : word[0] == 'a' ? 1 : 2;
    if (sscanf(arg, "%lf", &value) != 1 || !(value >= (axis == 0 ? -1.0 : 0.0) && value <= 1.0)) {
      say(c, "error %s takes a number from %s to 1", word, axis == 0 ? "-1" : "0");
      return;
    }
    s_axis[axis] = (float)value;
    s_axisSet[axis] = 1;
    s_used = 1;
    say(c, "ok");
  } else if (strcmp(word, "autodrive") == 0) {
    char sw[16] = "";
    float a = 0, g = 0;
    int sign = 0;
    float blend = -1;
    char file[400] = "";
    char what[16] = "";
    int n = sscanf(arg, "%15s %f %f %d %f", sw, &a, &g, &sign, &blend);
    if (n >= 1 && (strcmp(sw, "items") == 0 || strcmp(sw, "hops") == 0)) { /* "items on|off", "hops on|off [angle]" */
      int* flag = sw[0] == 'i' ? &s_auto.items : &s_auto.hops;
      float angle = 0;
      int k = sscanf(arg, "%*s %15s %f", what, &angle);
      if (k >= 1 && (strcmp(what, "on") == 0 || strcmp(what, "off") == 0)) {
        *flag = what[1] == 'n';
        if (k >= 2 && sw[0] == 'h' && angle >= 0.05f && angle <= 1.2f) {
          s_auto.hopAngle = angle;
        }
        if (!s_auto.items) {
          auto_item_up();
        }
      } else if (k >= 1) {
        say(c, "error autodrive %s on|off", sw);
        return;
      }
      say(c, "= items %d hops %d hop_angle %.2f", s_auto.items, s_auto.hops, (double)s_auto.hopAngle);
      say(c, "ok");
      return;
    }
    if (n >= 1 && strcmp(sw, "trace") == 0) { /* a line per frame into a file, for tuning; no name: stop */
      if (s_auto.trace != NULL) {
        fclose(s_auto.trace);
        s_auto.trace = NULL;
      }
      if (sscanf(arg, "%*s %399[^\n]", file) == 1) {
        s_auto.trace = fopen(file, "w");
        if (s_auto.trace == NULL) {
          say(c, "error cannot write %s", file);
          return;
        }
      }
      say(c, "ok");
      return;
    }
    if (n >= 1 && strcmp(sw, "path") == 0) { /* "path <addr>" / "path off" */
      unsigned long a = 0;
      s_goal.path = sscanf(arg, "%*s %lx", &a) == 1 ? (void*)(uintptr_t)a : NULL;
      say(c, "ok");
      return;
    }
    if (n >= 1 && strcmp(sw, "goto") == 0) { /* "goto <x> <z>" / "goto off" */
      float x, z, pedal = 1.0f;
      if (sscanf(arg, "%*s %f %f %f", &x, &z, &pedal) >= 2) {
        s_goal.set = 1, s_goal.x = x, s_goal.z = z;
        s_goal.accel = pedal < 0.0f ? 0.0f : pedal > 1.0f ? 1.0f : pedal;
      } else {
        s_goal.set = 0;
      }
      say(c, "ok");
      return;
    }
    if (n >= 1 && strcmp(sw, "on") == 0) {
      s_auto.on = 1;
      s_auto.haveLast = 0;
      /* "on plain": the wheel and the accelerator only, as the driver was
       * before it had items and hops; plays kept as references ask for it */
      if (sscanf(arg, "%*s %15s", what) == 1 && (strcmp(what, "plain") == 0 || strcmp(what, "full") == 0)) {
        s_auto.items = s_auto.hops = what[0] == 'f';
        auto_item_up();
        s_auto.hopStep = 0;
      }
      if (n >= 2 && a >= 10.0f && a <= 5000.0f) {
        s_auto.lookahead = a;
      }
      if (n >= 3 && g > 0.0f && g <= 20.0f) {
        s_auto.gain = g;
      }
      if (n >= 4 && (sign == 1 || sign == -1)) {
        s_auto.sign = sign;
      }
      if (n >= 5 && blend >= 0.0f && blend <= 1.0f) {
        s_auto.blend = blend;
      }
    } else if (n >= 1 && strcmp(sw, "off") == 0) {
      s_auto.on = 0;
      auto_item_up();
      s_auto.hopStep = 0;
      memset(s_axisSet, 0, sizeof(s_axisSet));
      memset(s_axis, 0, sizeof(s_axis));
    } else if (n >= 1) {
      say(c, "error autodrive on [plain|full] | autodrive on [lookahead] [gain] [sign] [blend] | autodrive off | "
             "autodrive items on|off | autodrive hops on|off [angle] | autodrive trace [file] | autodrive");
      return;
    }
    say(c, "= on %d driving %d lookahead %.0f gain %.2f sign %d blend %.2f", s_auto.on, s_auto.active,
        (double)s_auto.lookahead, (double)s_auto.gain, s_auto.sign, (double)s_auto.blend);
    say(c, "= node %d lap %d rank %d speed %.2f angle %.3f target %.0f backing %d", s_auto.node, s_auto.lap, s_auto.rank,
        (double)s_auto.speed, (double)s_auto.angle, (double)s_auto.targetDistance, s_auto.backing);
    say(c, "= items %d used %d hops %d made %d hop_angle %.2f drifting %d", s_auto.items, s_auto.itemsUsed, s_auto.hops,
        s_auto.hopsMade, (double)s_auto.hopAngle, s_auto.drifting);
    say(c, "ok");
  } else if (strcmp(word, "path") == 0) {
    /* the nodes of the course's path: "path" says how many, "path <first> [count]" lists them */
    int entry = 0, first = -1, count = 1, own = own_kart();
    void* car = own >= 0 && own < 4 && race_objects_live() ? g_carObjects[own] : NULL;
    const float* m = car != NULL ? GetTransformMatrix__11clCarObjectFv(car) : NULL;
    void* manager = m != NULL ? path_of(m, &entry) : NULL;
    int total = manager != NULL ? GetTotalCount__10PathCursorFv(manager) : 0;
    sscanf(arg, "%d %d", &first, &count);
    if (total <= 0) {
      say(c, "error no race with a path is running");
      return;
    }
    say(c, "= nodes %d", total);
    for (int i = 0; first >= 0 && i < count && i < 400 && first + i < total; i++) {
      const float* n = GetWaypointPtr__10PathCursorFi(manager, first + i);
      say(c, "= node %d x %.1f y %.1f z %.1f flag %d", first + i, (double)n[1], (double)n[2], (double)n[3], *(const int*)n);
    }
    say(c, "ok");
  } else if (strcmp(word, "clock") == 0) {
    /* For tests that must reach the goal whatever the driving: the race's
     * TIME stops counting down (hold) or counts again (run). */
    if (strcmp(arg, "hold") == 0) {
      s_clockHeld = 1;
      s_clockAt = 0;
    } else if (strcmp(arg, "run") == 0) {
      s_clockHeld = 0;
    } else if (arg[0] != 0) {
      say(c, "error clock hold | clock run | clock");
      return;
    }
    say(c, "= time %.2f held %d", (double)g_raceTimeRemaining, s_clockHeld);
    say(c, "ok");
  } else if (strcmp(word, "speed") == 0) {
    /* full speed on (as F10) or off, in the middle of a run: "speed full",
     * "speed 60" (the no-graphics build takes any frame rate) */
    if (strcmp(arg, "full") == 0) {
      mkgp2pc_control_speed = 0;
    } else if (atoi(arg) > 0) {
      mkgp2pc_control_speed = atoi(arg);
    } else {
      say(c, "error speed full | speed <frames a second>");
      return;
    }
    say(c, "ok");
  } else if (strcmp(word, "wait") == 0) {
    count = (unsigned)strtoul(arg, NULL, 0);
    c->waitUntil = s_at + (count > 0 ? count : 1);
    c->waitUntil += c->waitUntil == 0; /* "ok" follows when that retrace has come */
  } else if (strcmp(word, "pause") == 0 || strcmp(word, "resume") == 0) {
    int want = word[0] == 'p';
    if (s_hooks == NULL || s_hooks->paused == NULL) {
      say(c, "error this executable cannot pause");
    } else {
      if (s_hooks->paused() != want) {
        mkgp2pc_script_try("pause", s_at);
      }
      say(c, "ok");
    }
  } else if (strcmp(word, "shot") == 0) {
    if (s_hooks == NULL || s_hooks->shot == NULL) {
      say(c, "error this executable draws no picture");
    } else if (arg[0] == 0) {
      say(c, "error shot takes a file name (.png or .jpg)");
    } else if (!s_hooks->shot(arg)) {
      say(c, "error another picture is still being written");
    } else {
      c->waitShot = 1;
    }
  } else if (strcmp(word, "quit") == 0) {
    say(c, "ok");
    flush(c);
    if (s_hooks != NULL && s_hooks->quit != NULL) {
      s_hooks->quit();
    }
    exit(0);
  } else if (strcmp(word, "crash") == 0) {
    /* to try the crash folder where the script cannot reach, as in the
     * port's menu, where the retrace count stands still
     * (docs/port/crash_trail.md): a write to address 8 */
    say(c, "ok");
    flush(c);
    *(volatile int*)8 = 1;
  } else if (strcmp(word, "where") == 0) {
    char line[400];
    mkgp2pc_where(line, sizeof(line), (unsigned)s_at);
    say(c, "= %s", line);
    say(c, "ok");
  } else if (strcmp(word, "sym") == 0) {
    uintptr_t addr;
    if (!address_of(arg, &addr)) {
      say(c, "error no such symbol: %s", arg);
    } else {
      say(c, "= 0x%08lx", (unsigned long)addr);
      say(c, "ok");
    }
  } else if (strcmp(word, "read") == 0 || strcmp(word, "u32") == 0 || strcmp(word, "f32") == 0 || strcmp(word, "u16") == 0) {
    char where[160] = "";
    int kind = word[0] == 'r' ? 0 : word[0] == 'f' ? 2 : word[1] == '3' ? 1 : 3;
    count = kind == 0 ? 16 : 1;
    sscanf(arg, "%159s %u", where, &count);
    cmd_read(c, where, count, kind);
  } else if (strcmp(word, "w32") == 0) {
    /* a 32-bit word into the game's memory (host byte order): for test
     * scripts that set a choice the menus cannot reach */
    char where[160] = "";
    long long value = 0; /* wide enough for 0x80000000..0xFFFFFFFF and negative values alike */
    uintptr_t addr;
    int at = 0;
    char* end = NULL;
    if (sscanf(arg, "%159s %n", where, &at) == 1 && at > 0) {
      value = strtoll(arg + at, &end, 0);
    }
    if (end == NULL || end == arg + at || value < -2147483648LL || value > 0xFFFFFFFFLL) {
      say(c, "error w32 <name[+off]|addr> <value>");
    } else if (s_hooks == NULL || s_hooks->readable == NULL || !address_of(where, &addr)) {
      say(c, "error no such symbol or address: %s", where);
    } else if (!readable(addr, 4)) {
      say(c, "error 0x%08lx is not memory", (unsigned long)addr);
    } else if (given_back(addr, 4)) {
      say(c, "error 0x%08lx is not in a block the game holds", (unsigned long)addr);
    } else {
      uint32_t v = (uint32_t)value;
      memcpy((void*)addr, &v, 4);
      say(c, "ok");
    }
  } else if (strcmp(word, "scratch") == 0) {
    /* a buffer for the arguments of `call` that are pointers: in the
     * executable's own memory, zeroed on each request */
    say(c, "= 0x%08lx %u", (unsigned long)(uintptr_t)s_scratch, (unsigned)sizeof s_scratch);
    memset(s_scratch, 0, sizeof s_scratch);
    say(c, "ok");
  } else if (strcmp(word, "record") == 0) {
    /* MKGP2PC_RECORD: what a playback of input.txt starts from, now */
    if (!rec_write()) {
      say(c, "error no recording (MKGP2PC_RECORD=<folder>, the executable without graphics)");
    } else {
      say(c, "= retrace %u", (unsigned)s_at);
      say(c, "ok");
    }
  } else if (strcmp(word, "call") == 0) {
    cmd_call(c, arg);
  } else if (strcmp(word, "slots") == 0) {
    /* fixed tables that a long run must give back (docs/port/control.md) */
    int threads, queues, alarms, armed, later, answers, sockets, channels, busy, requests;
    mkgp2pc_os_slots(&threads, &queues, &alarms, &armed);
    mkgp2pc_mediaboard_waiting(&later, &answers);
    mkgp2pc_netlink_in_use(&sockets, &channels);
    mkgp2pc_acsock_busy(&busy, &requests);
    say(c, "= os_threads %d os_queues %d os_alarms %d os_alarms_armed %d", threads, queues, alarms, armed);
    say(c, "= board_waiting %d board_answers %d link_sockets %d link_channels %d", later, answers, sockets, channels);
    say(c, "= sdk_sockets_busy %d sdk_requests %d", busy, requests);
    say(c, "ok");
  } else if (strcmp(word, "usage") == 0) {
    Mkgp2pcUsage u;
    mkgp2pc_usage(&u);
    say(c, "= space_used %llu space_free %llu space_largest %llu regions %d", u.spaceUsed, u.spaceFree, u.spaceLargest, u.regions);
    say(c, "= private %llu threads %d handles %d", u.privateBytes, u.threads, u.handles);
    say(c, "= heap_used %llu heap_free %llu heap_largest %llu heap_blocks %d heap_holes %d", u.heapUsed, u.heapFree, u.heapLargest,
        u.heapBlocks, u.heapHoles);
    say(c, "= audio_frames %llu", u.audioFrames);
    say(c, "ok");
  } else if (strcmp(word, "sound") == 0) {
    if (mkgp2pc_sound_report_hook == NULL) {
      say(c, "error no sound here");
    } else {
      mkgp2pc_sound_report_hook(arg != NULL && *arg != 0 ? arg : "asked");
      say(c, "ok");
    }
  } else if (strcmp(word, "help") == 0) {
    say(c, "= status karts overlay | press <button> [frames] hold <button> release <button|all>");
    say(c, "= steer <-1..1> accel <0..1> brake <0..1> | wait <frames> pause resume step | shot <file>");
    say(c, "= autodrive on|off: this copy's kart follows the course by itself, with items and hops (on plain: without)");
    say(c, "= cardfault <cmd hex|any> <status chars|mute> [times] | off: the card unit answers with an error");
    say(c, "= speed full|<hz>: full speed (F10) on or off while running");
    say(c, "= usage | sym <name> read|u32|u16|f32 <name[+off]|addr> [count] | w32 <name[+off]|addr> <value> | quit");
    say(c, "= record: with MKGP2PC_RECORD=<folder>, what a playback of its input.txt starts from");
    say(c, "= scratch | call [fork] <name|addr> <v|i|f|d> [word|sym|f:x|d:x|$N|@N|[word] ...] [; rep N; ...; end; w32 word word ...]: game functions on the game's thread");
    say(c, "= and the script commands: coin card back flow=<n>,<e> menu dump debug debugpage sw= an<ch>= op=");
    say(c, "ok");
  } else if (arg[0] == 0 && mkgp2pc_script_try(word, s_at)) {
    /* everything a script line can say (port/nogfx/input_script.c) */
    say(c, "ok");
  } else {
    say(c, "error unknown command: %s (try help)", word);
  }
}

/* The complete lines a client has sent, until one of them makes it wait. */
/* The same commands from an input script ("ctl:press_item_4", '_' for a
 * blank; port/nogfx/input_script.c). Needs MKGP2PC_CONTROL; "wait" and the
 * commands that answer something do nothing useful here. */
void mkgp2pc_control_script(const char* cmd) {
  static Client none;
  char line[64];
  snprintf(line, sizeof(line), "%s", cmd);
  for (char* p = line; *p != 0; p++) {
    if (*p == '_') {
      *p = ' ';
    }
  }
  none.s = NO_SOCKET;
  none.greeted = 1;
  command(&none, line);
}

static void serve(Client* c) {
  for (;;) {
    char line[LINE_MAX_];
    char* nl;
    size_t n;
    if (c->s == NO_SOCKET) {
      return;
    }
    if (c->waitShot) {
      int done = s_hooks != NULL && s_hooks->shot_state != NULL ? s_hooks->shot_state() : -1;
      if (done == 0) {
        return;
      }
      c->waitShot = 0;
      say(c, done > 0 ? "ok" : "error the picture could not be read here");
    }
    if (c->waitUntil != 0) {
      if ((int32_t)(s_at - c->waitUntil) < 0) { /* the count may start anew at 2^32 */
        return;
      }
      c->waitUntil = 0;
      say(c, "ok");
    }
    nl = (char*)memchr(c->in, '\n', c->inLen);
    if (nl == NULL) {
      if (c->inLen == sizeof(c->in)) { /* a line longer than any command */
        drop(c);
      }
      return;
    }
    n = (size_t)(nl - c->in);
    memcpy(line, c->in, n < sizeof(line) - 1 ? n : sizeof(line) - 1);
    line[n < sizeof(line) - 1 ? n : sizeof(line) - 1] = 0;
    if (n != 0 && line[n < sizeof(line) - 1 ? n - 1 : sizeof(line) - 2] == '\r') {
      line[n < sizeof(line) - 1 ? n - 1 : sizeof(line) - 2] = 0;
    }
    memmove(c->in, nl + 1, c->inLen - n - 1);
    c->inLen -= n + 1;
    command(c, line);
  }
}

void mkgp2pc_control_tick(uint32_t at, int counted) {
  if (s_state == 0) {
    start();
  }
  if (s_state != 1) {
    return;
  }
  s_at = at;
  if (counted) {
    for (int i = 0; i < MKGP2PC_CONTROL_BUTTONS; i++) {
      if (s_held[i] > 0) {
        s_held[i]--;
      }
    }
  }
  for (;;) {
    HostSocket s = accept(s_listen, NULL, NULL);
    int on = 1, placed = 0;
    if (s == NO_SOCKET) {
      break;
    }
    non_blocking(s);
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&on, sizeof(on));
    for (int i = 0; i < MAX_CLIENTS && !placed; i++) {
      if (s_clients[i].s == NO_SOCKET) {
        s_clients[i].s = s;
        placed = 1;
      }
    }
    if (!placed) {
      close_host(s);
    }
  }
  for (int i = 0; i < MAX_CLIENTS; i++) {
    Client* c = &s_clients[i];
    if (c->s == NO_SOCKET) {
      continue;
    }
    if (c->inLen < sizeof(c->in)) {
      int n = (int)recv(c->s, c->in + c->inLen, (int)(sizeof(c->in) - c->inLen), 0);
      if (n == 0 || (n < 0 && !would_block())) {
        drop(c);
        continue;
      }
      if (n > 0) {
        c->inLen += (size_t)n;
      }
    }
    serve(c);
    flush(c);
  }
  if (counted && (s_auto.on || s_auto.trace != NULL)) {
    auto_tick();
  }
  if (counted && s_clockHeld && mkgp2pc_nav_current_flow() == MKGP2PC_FLOW_RACE && IsRaceStarted__Fv() && !g_raceEnded) {
    /* never below what it showed when the hold began in this race, and
     * never below ten seconds (the hurry-up); a new race starts afresh */
    if (s_clockAt < 10.0f || g_raceTimeRemaining > s_clockAt) {
      s_clockAt = g_raceTimeRemaining > 10.0f ? g_raceTimeRemaining : 10.0f;
    }
    g_raceTimeRemaining = s_clockAt;
    /* auto_tick tells a step of the race by this clock: from where it was put
     * back to. (Compared with what the last step left, a kart that stood
     * still under "clock hold" was never driven again.) */
    s_auto.clock = s_clockAt;
  } else if (counted && s_clockHeld) {
    s_clockAt = 0;
  }
  if (counted && (s_hooks == NULL || !s_hooks->mergesInputs)) {
    apply_direct();
  }
}
