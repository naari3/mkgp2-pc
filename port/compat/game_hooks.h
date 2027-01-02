#ifndef MKGP2PC_GAME_HOOKS_H
#define MKGP2PC_GAME_HOOKS_H

/*
 * The port's functions that the patched game sources call
 * (port/patches/src). Force-included through mwcc_compat.h, so that a patch
 * holds only the lines where the game calls into the port: declarations at
 * the top of a file broke whenever upstream moved its includes.
 *
 * Everything here has C linkage and is defined in port/platform (C) or in a
 * patch. A patch must not declare these names again with C++ linkage.
 */

#include "game/types/port_hooks.h" /* PORT_DATA_LOADED */
#include "../platform/include/mkgp2pc/nav.h" /* MKGP2PC_FLOW_*, MKGP2PC_SCENE_*, mkgp2pc_nav_* */

#ifdef __cplusplus
extern "C" {
#endif

/* The game's own panic and report (src/game/Debug.cpp). */
void OSPanic(const char *file, int line, const char *msg, ...);

/* The card reader still waits for a card (src/game/Sci2CardRW.cpp; clFlow.cpp's patch). */
extern unsigned char g_cardInsertWaiting;
/* port/platform/triforce/card_reader.c: the unit lets go of its card at once
 * (a play left through the port's menu; clFlow.cpp's patch). */
void mkgp2pc_card_give_back(void);

/* port/platform/debug/debug.c. vreport and vpanic are the bodies of OSReport
 * and OSPanic, which the retail build emptied (Debug.cpp's patch); overlay
 * text is the drawing OverlayText lost (Profiler.cpp's patch). */
void mkgp2pc_debug_vreport(const char *fmt, __builtin_va_list args);
void mkgp2pc_debug_vpanic(const char *file, int line, const char *fmt, __builtin_va_list args);
void mkgp2pc_debug_overlay_text(int layer, int column, int row, const char *text);
int mkgp2pc_debug_start_scene(int mode);
/* The game's per-race counters of every kart (RankLog.cpp's patch; the game
 * keeps them only for the kart the cabinet drives): `tally` on the control
 * port, so that the copies of a linked race can be compared. */
#include "../platform/include/mkgp2pc/tally.h" /* MKGP2PC_TALLY_* */
void mkgp2pc_race_tally(int slot, int what);

/* port/platform/runtime/boot_skip.c */
void mkgp2pc_boot_phase(int on);
/* port/platform/triforce/card_reader.c: the power-on checks run without the
 * card reader; no picture source means no camera (BootDispatcher.cpp.patch). */
void mkgp2pc_boot_checks_without_reader(void);
int mkgp2pc_boot_skip(void);

/* port/platform/runtime/wide_sprite.c: effects in front of the camera in a
 * picture wider than 4:3 */
extern float mkgp2pc_view_wide;
int mkgp2pc_view_copy(float x, int side);

/* port/platform/camera/photo.c */
void mkgp2pc_namcam_photo(void *dst, const void *src, int w, int h, int left, int top, int right, int bottom, int outW, int outH);

/* port/platform/triforce/netlink.c */
void mkgp2pc_boot_cabinet(signed char *id);
int mkgp2pc_netlink_address_ok(void);
int mkgp2pc_netlink_socket_open(int s);
int mkgp2pc_link_backlog(int kart, int queued);
unsigned mkgp2pc_netlink_ms(void);
void mkgp2pc_link_host_wait(unsigned from);
int mkgp2pc_link_client_wait(int pending);
int mkgp2pc_link_queued(int count);
int mkgp2pc_link_kart(int kart, int own, int host, void *slot, const float *matrix);
void mkgp2pc_link_kart_done(const float *matrix, float value, int part);
int mkgp2pc_link_kart_part(int kart, int host);
int mkgp2pc_link_start_due(int host, const void *ownSlot);
/* MKGP2PC_LINK_HITS=owner: items hit a kart only on the cabinet that drives it (car.cpp's patch) */
int mkgp2pc_link_hit_here(int slot);
void mkgp2pc_link_hit_taken(int slot, int id, int block);
int mkgp2pc_link_credit(int victim, int thrower, int category, int kind);
void mkgp2pc_link_peer_broadcast(int cabinet, const void *packet);
int mkgp2pc_link_box(int kart);
/* ... and item uses decided by the cabinet that drives the kart (ItemSelect.cpp's patch) */
int mkgp2pc_link_item_use(int kart, int frame, int local, int button, int ready);
void mkgp2pc_link_item_used(int kart);
unsigned mkgp2pc_link_local_buttons(void);
int mkgp2pc_link_roulette_ok(int kart, int hostSlot);
/* MKGP2PC_LINK_STAY=1, a cabinet that leaves the play (netlink.c, "a cabinet that leaves") */
int mkgp2pc_link_leave(int cabinet, int role, int entry, unsigned members);
int mkgp2pc_link_gone(int cabinet);
void mkgp2pc_link_gone_reset(void);
int mkgp2pc_link_card_place(int place, int goneAhead);

/* port/platform/triforce/linkflow.c */
void mkgp2pc_linkflow_boot(void);
int mkgp2pc_boot_check_frames(int arcade);
float mkgp2pc_linkflow_lobby_timer(float timer, int pressed);
void mkgp2pc_linkflow_lobby_empty(void);
void mkgp2pc_linkflow_idle(void);
void mkgp2pc_linkflow_draw(void);
int mkgp2pc_linkflow_on_demand(void);
int mkgp2pc_linkflow_preset(void);
int mkgp2pc_linkflow_choosing(void);
void mkgp2pc_linkflow_ask(void);
int mkgp2pc_linkflow_choose(int left, int right, int decide);
int mkgp2pc_linkflow_begin(int taken);
void mkgp2pc_link_forget_old(void); /* clFlowTitle.cpp.patch: after PCBComm_Shutdown, before PCBComm_Init */
int mkgp2pc_linkflow_network(void);
int mkgp2pc_linkflow_lobby_over(float timer);
int mkgp2pc_linkflow_lobby_button(void);
void mkgp2pc_linkflow_lobby_closed(void);
void mkgp2pc_linkflow_lobby_draw(void);

/* port/nogfx/os_min.c: the date of a time on the game's own clock; td is an
 * OSCalendarTime (OperationClockState.cpp.patch) */
void mkgp2pc_os_running_calendar(long long ticks, void *td);

/* src/triforce/acsocket.c (its patch) */
void mkgp2pc_acsock_forget(long s); /* s32 */

/* port/platform/nav/nav.c (the hooks of the flows are in nav.h): a race of
 * the developers' set-up page that cannot start */
void mkgp2pc_nav_refused(int flow, int character, int ccClass);
void mkgp2pc_nav_refused_course(int flow, int cup, const char *file);
void mkgp2pc_nav_refused_empty(int flow);

/* port/platform/ui/gamemenu.c */
int mkgp2pc_gamemenu_frame(void);

/* port/platform/runtime/wide_sprite.c: pool index and resource of the sprite being
 * drawn (wide picture), set by SpriteHandle::DrawDefault */
extern int mkgp2pc_wide_sprite, mkgp2pc_wide_sprite_res;
float mkgp2pc_sprite_out(int corner);

#ifdef __cplusplus
}
#endif

#endif
