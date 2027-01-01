#ifndef MKGP2PC_CONTROL_H
#define MKGP2PC_CONTROL_H

/*
 * Development control port (port/platform/debug/control.c,
 * docs/port/control.md): closed unless MKGP2PC_CONTROL names a TCP port.
 */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Once per VIWaitForRetrace and in every pass of a loop that holds the game
 * (pause, the port's menu). at: the retrace a command given now applies to.
 * counted: this call belongs to a new retrace ("press" durations count
 * those). */
void mkgp2pc_control_tick(uint32_t at, int counted);
/* One line on where the game is (flow, screen, mode, cup and round, time,
 * cabinet, menus), for the log and crash folders (docs/port/crash_trail.md). */
void mkgp2pc_where(char* out, size_t size, unsigned retrace);
/* MKGP2PC_FRAME_TRACE: a line of state a retrace, to compare two runs */
void mkgp2pc_frame_trace(uint32_t retrace);

enum {
  MKGP2PC_CONTROL_LEFT, MKGP2PC_CONTROL_RIGHT, MKGP2PC_CONTROL_ACCEL, MKGP2PC_CONTROL_BRAKE,
  MKGP2PC_CONTROL_ITEM, MKGP2PC_CONTROL_CANCEL, MKGP2PC_CONTROL_TEST, MKGP2PC_CONTROL_SERVICE,
  MKGP2PC_CONTROL_DEVUP, MKGP2PC_CONTROL_DEVDOWN, MKGP2PC_CONTROL_DEVSTART, MKGP2PC_CONTROL_DEVSUB,
  MKGP2PC_CONTROL_BUTTONS
};
typedef struct {
  int button[MKGP2PC_CONTROL_BUTTONS]; /* held down now */
  int axisSet[3];                      /* steer, accel, brake: a position was given */
  float axis[3];                       /* -1..1, 0..1, 0..1 */
} Mkgp2pcControlInputs;
/* What the port's clients hold down. 0: no client has touched the controls. */
int mkgp2pc_control_inputs(Mkgp2pcControlInputs* in);

/* What only the executable around the game can do (port/gfx); any entry may
 * be missing. */
typedef struct {
  int mergesInputs; /* the executable reads mkgp2pc_control_inputs itself, with its keys */
  int (*paused)(void);
  int (*menu_open)(void);
  int (*shot)(const char* path); /* 1: begun, 0: busy */
  int (*shot_state)(void);       /* 0 on its way, 1 written, -1 failed */
  void (*quit)(void);
  int (*symbol)(const char* name, uintptr_t* addr);
  size_t (*readable)(uintptr_t addr); /* bytes readable from there on */
} Mkgp2pcControlHost;
void mkgp2pc_control_host(const Mkgp2pcControlHost* host);
/* The control port's "speed" (full speed as with F10, or a frame rate):
 * -1 nothing asked, 0 full speed, N frames a second (the build with a
 * window knows only full speed and its own limit: any N switches full speed
 * off). The video code takes it and sets it back to -1. */
extern volatile int mkgp2pc_control_speed;
/* 1 while the game runs without its frame limit (full speed, F10/Tab, or the
 * no-graphics build without MKGP2PC_HZ); set by the video code each frame. */
extern volatile int mkgp2pc_full_speed;

#ifdef __cplusplus
}
#endif

#endif
