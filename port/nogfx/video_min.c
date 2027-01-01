/*
 * VI retrace and GX draw-done callbacks for the bring-up executable: nothing
 * is drawn, but the game's frame hand-shake (sysdolphin video.c) needs the
 * callbacks to arrive. Both run with "interrupts" disabled, as on the console.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdio.h>

#include "mkgp2pc/control.h"

/* port/platform/debug/debug.c */
void mkgp2pc_debug_overlay_clear(void);
void mkgp2pc_debug_frame(void);

int OSDisableInterrupts(void);
int OSRestoreInterrupts(int);
void mkgp2pc_mediaboard_tick(void); /* port/platform/triforce/mediaboard.c */
void mkgp2pc_netlink_pump(void);   /* port/platform/triforce/netlink.c */
void mkgp2pc_script_tick(uint32_t retrace); /* input_script.c */
void mkgp2pc_control_tick(uint32_t at, int counted); /* port/platform/debug/control.c */
void mkgp2pc_frame_trace(uint32_t retrace);          /* port/platform/debug/control.c */

typedef void (*VIRetraceCallback)(uint32_t retraceCount);
typedef void (*GXDrawDoneCallback)(void);

static VIRetraceCallback s_pre, s_post;
static GXDrawDoneCallback s_drawDone;
static uint32_t s_retrace;

VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback cb) {
  VIRetraceCallback old = s_pre;
  s_pre = cb;
  return old;
}
VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback cb) {
  VIRetraceCallback old = s_post;
  s_post = cb;
  return old;
}
extern volatile uint32_t mkgp2pc_os_retrace; /* os_min.c: MKGP2PC_FRAME_CLOCK */
uint32_t VIGetRetraceCount(void) { return s_retrace; }

void mkgp2pc_ni_mode_frame(void); /* gekko_math.c */

void VIWaitForRetrace(void) {
  mkgp2pc_ni_mode_frame();
  struct timespec ts = {0, 1000000}; /* 1 ms: fast-forward, not 60 Hz */
  static int hz = -1;
  static struct timespec next;
  int level;
  if (hz < 0) { /* MKGP2PC_HZ=60: real time instead, for measurements of the cabinet link */
    const char* e = getenv("MKGP2PC_HZ");
    hz = e != NULL ? atoi(e) : 0;
    clock_gettime(CLOCK_MONOTONIC, &next);
  }
  if (mkgp2pc_control_speed >= 0) { /* the control port's "speed" */
    hz = mkgp2pc_control_speed;
    mkgp2pc_control_speed = -1;
    clock_gettime(CLOCK_MONOTONIC, &next);
    fprintf(stderr, "speed: %s at retrace %u\n", hz > 0 ? "frame limit on" : "full speed", (unsigned)s_retrace);
  }
  mkgp2pc_full_speed = hz <= 0;
  if (hz > 0) {
    /* MKGP2PC_HZ_CATCHUP=gfx: a late frame is made up as the rendering
     * build does it (port/gfx/video_aurora.c frame_limit: up to 4 periods,
     * each frame half a period after the one before; later than that
     * all given up); =221: only less than
     * a period, the rest given up (mkgp2-pc PR 221); =old: up to 4 at once,
     * all given up beyond (before PR 221). Unset: up to a second, at once.
     * For census.md 87. */
    static int mode = -1;
    static long long lastStart;
    long long period = 1000000000 / hz, nextNs, nowNs, target;
    struct timespec now;
    if (mode < 0) {
      const char* c = getenv("MKGP2PC_HZ_CATCHUP");
      mode = c == NULL ? 0 : strcmp(c, "gfx") == 0 ? 1 : strcmp(c, "221") == 0 ? 2 : strcmp(c, "old") == 0 ? 3 : 0;
    }
    next.tv_nsec += 1000000000 / hz;
    if (next.tv_nsec >= 1000000000) {
      next.tv_nsec -= 1000000000, next.tv_sec++;
    }
    clock_gettime(CLOCK_MONOTONIC, &now);
    nextNs = (long long)next.tv_sec * 1000000000 + next.tv_nsec;
    nowNs = (long long)now.tv_sec * 1000000000 + now.tv_nsec;
    target = nextNs;
    if (nowNs >= nextNs) {
      long long late = nowNs - nextNs;
      if (mode == 0 && late > 1000000000) {
        nextNs = nowNs; /* fell far behind (loading): do not catch up */
      } else if (mode == 1) {
        if (late > 4 * period) {
          target = nextNs = nowNs; /* video_aurora.c: beyond 4 periods given up */
        } else {
          target = lastStart + period / 2;
        }
      } else if (mode == 2 && late >= period) {
        nextNs += late / period * period;
      } else if (mode == 3 && late > 4 * period) {
        nextNs = nowNs;
      }
      next.tv_sec = (time_t)(nextNs / 1000000000);
      next.tv_nsec = (long)(nextNs % 1000000000);
    }
    for (;;) {
      clock_gettime(CLOCK_MONOTONIC, &now);
      if ((long long)now.tv_sec * 1000000000 + now.tv_nsec >= target) {
        break;
      }
      nanosleep(&ts, 0);
      level = OSDisableInterrupts();
      mkgp2pc_netlink_pump();
      OSRestoreInterrupts(level);
    }
    lastStart = (long long)now.tv_sec * 1000000000 + now.tv_nsec;
  } else {
    nanosleep(&ts, 0);
  }
  level = OSDisableInterrupts();
  s_retrace++;
  mkgp2pc_os_retrace = s_retrace;
  mkgp2pc_frame_trace(s_retrace); /* MKGP2PC_FRAME_TRACE, as the graphics build */
  mkgp2pc_control_tick(s_retrace, 1);
  mkgp2pc_script_tick(s_retrace);
  mkgp2pc_mediaboard_tick();
  mkgp2pc_debug_overlay_clear(); /* nothing draws the game's debug overlay here */
  mkgp2pc_debug_frame();
  if (s_pre) {
    s_pre(s_retrace);
  }
  if (s_post) {
    s_post(s_retrace);
  }
  OSRestoreInterrupts(level);
}

GXDrawDoneCallback GXSetDrawDoneCallback(GXDrawDoneCallback cb) {
  GXDrawDoneCallback old = s_drawDone;
  s_drawDone = cb;
  return old;
}
static void draw_done(void) {
  if (s_drawDone) {
    int level = OSDisableInterrupts();
    s_drawDone();
    OSRestoreInterrupts(level);
  }
}
void GXSetDrawDone(void) { draw_done(); }
void GXDrawDone(void) { draw_done(); }
void GXWaitDrawDone(void) {}
