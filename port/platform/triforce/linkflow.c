/* Port-side decisions about when the cabinet link shows itself to the
 * player (docs/port/cabinet_link.md, "Start-up without the wait"). The
 * sockets are in netlink.c; this file only answers the game's flow. */
#include <stdlib.h>

/* Called from BootPCBCheck_Init (port/patches/src/game/PCBCheck.cpp.patch)
 * with the arcade program's length of the "PCB ID : n CHECKING..." screen
 * in frames (0xE10, 60 seconds). The screen only shows which boards have
 * connected; the link is kept up by PCBComm_Process on every frame of the
 * game afterwards and nothing reads a result of the wait. The port skips
 * it. MKGP2PC_BOOT_CHECK=1 gives the arcade length, any other number that
 * many seconds. */
int mkgp2pc_boot_check_frames(int arcade) {
  const char* e = getenv("MKGP2PC_BOOT_CHECK");
  int seconds;
  if (e == NULL) {
    return 0;
  }
  seconds = atoi(e);
  if (seconds == 1) {
    return arcade;
  }
  return seconds > 0 && seconds <= 600 ? seconds * 60 : 0;
}

/* ---- Network versus on demand ------------------------------------------
 *
 * The arcade program keeps the link up from start-up and decides at the coin
 * whether the entry screen (clFlowEntry, scene 7) is shown: only when another
 * cabinet is connected. The port keeps the link switched off instead and
 * asks the player after the coin. "Network versus" switches the link on,
 * takes a free cabinet number, restarts the game's link objects and enters
 * the entry screen, which then stays open until somebody presses the button
 * (see mkgp2pc_linkflow_lobby_timer). Back in the attract loop the link is
 * switched off again.
 *
 * This file holds the decisions only; what touches game data is in the
 * patches (clFlowTitle.cpp, clFlowEntry.cpp, PCBCheck.cpp, Backup.cpp). MKGP2PC_LINK_MODE=arcade gives the
 * arcade behaviour: link always on with the cabinet number of MKGP2PC_PCB_ID,
 * no question. MKGP2PC_LINK=0: no link and no question. */
#include <string.h>
#include <stdio.h>

#include "mkgp2pc/gameui.h"
#include "netmeet.h"

void mkgp2pc_netlink_set_active(int on);
unsigned mkgp2pc_netlink_heard_mask(void);
int mkgp2pc_netlink_mismatch(void);
int mkgp2pc_netlink_address_ok(void);
unsigned mkgp2pc_netlink_claimed_mask(unsigned nonce);
int mkgp2pc_netlink_claim(int index, unsigned nonce);
void mkgp2pc_netlink_claim_end(void);
unsigned mkgp2pc_netlink_nonce(void);
/* linkjournal.c: the room server's answers are kept for a playback too */
int mkgp2pc_journal_playing(void);
uint64_t mkgp2pc_journal_answer(int tag, uint64_t value);
#define JOURNAL(tag, live) mkgp2pc_journal_answer(tag, mkgp2pc_journal_playing() ? 0 : (uint64_t)(uint32_t)(live))

static int s_onDemand = -1;
static int s_choosing; /* the question is on the screen */
static int s_age;      /* frames the question has been up */
static int s_drawn;    /* its sprites and text are loaded */
static int s_armed;    /* the pedal has been let go since the question came */
static int s_up;       /* frames in a row the pedal has been up */
#define ARM_FRAMES 3
#define CHOICE_GUARD 15 /* frames the window takes to open */
static int s_cursor;   /* 0 alone, 1 network */
static int s_network;  /* this game was started as network versus */
static int s_go;       /* somebody closed the entry screen */
static int s_counting; /* the entry screen's timer has been seen running */
static int s_frames;   /* frames of the entry screen so far */
static float s_timer;  /* the entry screen's timer as last seen */
static int s_lobbyDrawn;
static int s_claiming;     /* a cabinet number is being claimed (mkgp2pc_linkflow_begin) */
static int s_starting;     /* the frame before that */
static int s_claimId;      /* the number */
static int s_claimFrames;  /* frames it has been claimed with nothing against it */
static unsigned s_nonce;   /* this claim's nonce: the smaller wins */
#define CLAIM_FRAMES 30    /* half a second: five claim datagrams (netlink.c) */

/* MKGP2PC_LINK_MODE, set before the start (the launcher's 通信 page):
 *   solo     no question, a coin goes on alone (also when not set)
 *   network  no question, a coin goes to the network entry screen
 *   ask      the question after the coin
 *   arcade   the cabinet's behaviour: link always on, MKGP2PC_PCB_ID
 * MKGP2PC_LINK=0 (no link at all) plays alone whatever the mode says. */
static int s_preset; /* 0 ask, 1 alone, 2 network */

int mkgp2pc_linkflow_on_demand(void) {
  if (s_onDemand < 0) {
    const char* mode = getenv("MKGP2PC_LINK_MODE");
    const char* link = getenv("MKGP2PC_LINK");
    s_onDemand = 1;
    s_preset = 1;
    if (mode != NULL && strcmp(mode, "arcade") == 0) {
      s_onDemand = 0;
    } else if (mode != NULL && strcmp(mode, "network") == 0) {
      s_preset = 2;
    } else if (mode != NULL && strcmp(mode, "ask") == 0) {
      s_preset = 0;
    } else if (mode != NULL && mode[0] != 0 && strcmp(mode, "solo") != 0) {
      fprintf(stderr, "link: MKGP2PC_LINK_MODE=%s is not solo, network, ask or arcade; taken as solo\n", mode);
    }
    if (link != NULL && link[0] == '0') {
      s_onDemand = 0;
    }
  }
  return s_onDemand;
}

/* The coin was confirmed with the link on demand: 1 on alone, 2 network
 * versus, 0 put the question up. */
int mkgp2pc_linkflow_preset(void) {
  mkgp2pc_linkflow_on_demand();
  return s_preset;
}

/* GameBoot_Init, before the game gives the board its address. */
void mkgp2pc_linkflow_boot(void) {
  if (mkgp2pc_linkflow_on_demand()) {
    mkgp2pc_netlink_set_active(0);
  }
}

/* The attract loop starts (clFlowTitle): a network game, if any, is over. */
void mkgp2pc_linkflow_idle(void) {
  if (s_claiming) {
    s_claiming = 0;
    mkgp2pc_netlink_claim_end();
  }
  s_choosing = 0;
  s_starting = 0;
  s_network = 0;
  s_go = 0;
  if (mkgp2pc_linkflow_on_demand()) {
    mkgp2pc_netlink_set_active(0);
  }
}

int mkgp2pc_linkflow_network(void) { return s_network; }
/* The question is up, or the number for network versus is being claimed:
 * clFlowTitle asks mkgp2pc_linkflow_choose every frame. */
int mkgp2pc_linkflow_choosing(void) { return s_choosing || s_starting || s_claiming; }
/* Network versus was chosen and nobody has heard of this copy yet: the last
 * frame in which the game may be held for long (video_aurora.c, list_wait). */
int mkgp2pc_linkflow_starting(void) { return s_starting; }

/* The coin was confirmed: put the question up. */
void mkgp2pc_linkflow_ask(void) {
  s_choosing = 1;
  s_cursor = 0;
  s_age = 0;
  s_armed = 0;
  s_up = 0;
}

/* clFlowTitle::Draw, every frame: the question, drawn with the game's own
 * text and sprites (port/platform/ui/gameui.c). */
#define CHOICE_LAYER 7
void mkgp2pc_linkflow_draw(void) {
  static const char* const ja[] = {"ひとりで遊ぶ", "通信対戦"};
  static const char* const en[] = {"1 PLAYER", "NETWORK VS"};
  if (!s_choosing) {
    if (s_drawn) {
      mkgp2pc_gameui_end();
      s_drawn = 0;
    }
    return;
  }
  if (!s_drawn) {
    mkgp2pc_gameui_begin(CHOICE_LAYER);
    s_drawn = 1;
  }
  if (mkgp2pc_gameui_english()) {
    mkgp2pc_gameui_choice("SELECT GAME", en, 2, s_cursor, s_age);
  } else {
    mkgp2pc_gameui_choice("遊び方を選んでください", ja, 2, s_cursor, s_age);
  }
  s_age++;
}

/* One frame of the question. Returns 0 while open, 1 for a game alone, 2 for
 * network versus. MKGP2PC_NET_CHOICE=1 or 2 answers at once (for scripted
 * runs). */
int mkgp2pc_linkflow_choose(int left, int right, int decide) {
  const char* e;
  if ((s_starting || s_claiming) && !s_choosing) {
    return 2; /* network versus, still claiming the number: go on with it */
  }
  e = getenv("MKGP2PC_NET_CHOICE");
  int scripted = e != NULL && (e[0] == '1' || e[0] == '2');
  if (scripted) {
    s_cursor = e[0] - '1';
    decide = 1;
  }
  if (left) {
    s_cursor = 0;
  }
  if (right) {
    s_cursor = 1;
  }
  /* The pedal that confirmed the coin is usually still down when the
   * question comes up. The answer has to be a press made after the pedal was
   * let go, with the window open. (`decide` is the moment it goes down, the
   * game's IsPressed; this works for its state just as well.) */
  s_up = decide || s_age < CHOICE_GUARD ? 0 : s_up + 1;
  if (s_up >= ARM_FRAMES) {
    s_armed = 1;
  }
  if (!scripted && (!decide || !s_armed)) {
    return 0;
  }
  s_choosing = 0;
  if (s_drawn) {
    mkgp2pc_gameui_end();
    s_drawn = 0;
  }
  return s_cursor + 1;
}

/* Network versus was chosen: link on, and the cabinet number to take: the
 * lowest one not heard, starting after `taken` (0 for the first try; the
 * number just tried when mkgp2pc_netlink_address_ok() said no); with a room
 * first the one its server gives. 0: all four are in use.
 *
 * The first try claims the number before it is taken (netlink.c, "claiming
 * a cabinet number"): -1 while that goes on. clFlowTitle calls again on the
 * next frames (mkgp2pc_linkflow_choosing) until a number is settled; one
 * that another copy has or claims first is given up for the next free one.
 * Players who press start in the same instant, on one PC or on several,
 * then get numbers of their own instead of one number each playing alone. */
static int first_free(int after, unsigned taken) {
  for (int id = after + 1; id <= 4; id++) {
    if ((taken & (1u << (id - 1))) == 0) {
      return id;
    }
  }
  return 0;
}

static int none_free(void) {
  s_claiming = 0;
  mkgp2pc_netlink_claim_end();
  s_network = 0;
  mkgp2pc_netlink_set_active(0);
  fprintf(stderr, "link: network versus: four cabinets are already there\n");
  return 0;
}

static int settled(int id) {
  s_claiming = 0;
  mkgp2pc_netlink_set_active(1);
  s_network = 1;
  s_go = 0;
  s_counting = 0;
  s_frames = 0;
  fprintf(stderr, "link: network versus, this copy is cabinet %d\n", id);
  return id;
}

int mkgp2pc_linkflow_begin(int taken) {
  unsigned heard;
  int room = 0, r;
  if (taken != 0) { /* the port of the number settled was not free after all: the next one at once */
    int id;
    s_starting = 0;
    s_claiming = 0;
    mkgp2pc_netlink_claim_end();
    id = first_free(taken, mkgp2pc_netlink_heard_mask());
    return id != 0 ? settled(id) : none_free();
  }
  if (!s_claiming && !s_starting) {
    s_starting = 1;
    return -1;
  }
  if (!s_claiming) {
    s_starting = 0;
    /* The link stays asleep while the number is claimed (the claim has
     * sockets of its own): switched on now, the game's link objects of the
     * attract loop would run on it for those frames, under the old number,
     * and leave their game port and connections to the ones started next
     * (seen: the entry screen of every copy refusing the others). */
    heard = mkgp2pc_netlink_heard_mask();
    if (JOURNAL('I', mkgp2pc_meet_on())) {
      /* With a room the players are not heard before the link is on, and all
       * of them would take cabinet 1: the room's server says which number is
       * free (the one it gave at boot if nobody took it since). It forgot this
       * copy while the link slept, so ask again. Waits for the answer, five
       * seconds at most (twice), as at boot. */
      room = (int)(uint32_t)JOURNAL('J', mkgp2pc_meet_boot_id(mkgp2pc_meet_given()));
      if (room >= 1 && room <= 4 && (heard & (1u << (room - 1))) == 0) {
        taken = room - 1;
      }
    }
    s_nonce = mkgp2pc_netlink_nonce();
    s_claimId = first_free(taken, heard | mkgp2pc_netlink_claimed_mask(s_nonce));
    if (s_claimId == 0) {
      return none_free();
    }
    s_claiming = 1;
    s_claimFrames = 0;
  }
  r = mkgp2pc_netlink_claim(s_claimId - 1, s_nonce);
  if (r != 0) {
    int next = first_free(s_claimId, mkgp2pc_netlink_heard_mask() | mkgp2pc_netlink_claimed_mask(s_nonce));
    fprintf(stderr, "link: cabinet %d is another copy's, trying %d\n", s_claimId, next);
    if (next == 0) {
      return none_free();
    }
    s_claimId = next;
    s_claimFrames = 0;
    return -1;
  }
  if (++s_claimFrames < CLAIM_FRAMES) {
    return -1;
  }
  return settled(s_claimId);
}

/* PCBComm_UpdateSyncPhase1, on the cabinet that counts the entry screen's
 * shared timer down (15 s on the cabinet). In a network game the timer stays
 * at 10 s until a player in the entry screen presses the button (the arcade
 * program's "hurry" flag, `pressed`), then runs out from 3 s. */
float mkgp2pc_linkflow_lobby_timer(float timer, int pressed) {
  if (!s_network) {
    return timer;
  }
  if (pressed) {
    s_go = 1;
  }
  if (!s_go) {
    return timer < 10.0f ? 10.0f : timer;
  }
  return timer > 3.0f ? 3.0f : timer;
}

/* Poll__11clFlowEntryFv (entry screen), every frame, with this cabinet's value of the
 * shared timer: has it run out? Right after the link objects were started
 * again the timer table is empty (0) until the first exchange; in a network
 * game that does not count as run out. */
int mkgp2pc_linkflow_lobby_over(float timer) {
  if (!s_network) {
    return timer <= 0.0f;
  }
  s_frames++;
  s_timer = timer;
  if (timer > 0.0f) {
    s_counting = 1;
  }
  return s_counting && timer <= 0.0f;
}

/* The entry screen's button. The press that answered the question may still
 * be down when the entry screen starts and would close it at once, so the
 * first second and a half of a network game's entry screen does not take it. */
int mkgp2pc_linkflow_lobby_button(void) { return !s_network || s_frames > 90; }

/* PCBComm_UpdateSyncPhase1: no cabinet is in the entry screen. The next
 * entry screen starts held again, also on a cabinet that is racing and only
 * counts the timer for the others. */
void mkgp2pc_linkflow_lobby_empty(void) { s_go = 0; }

/* Another player's build or disc image differs (netlink.c, census.md 80);
 * or with a room (MKGP2PC_LINK_ROOM, netmeet.c), why nobody else may come:
 * one line above the hint, only while it says something. Otherwise a wrong
 * room name, a server that does not answer or a full room all look like
 * an empty entry screen, and the race is played alone. The 16 pixel font
 * draws the long vowel mark as a dash, so the lines do without it
 * (census.md 79). */
static void lobby_room_line(void) {
  int others, english = mkgp2pc_gameui_english();
  const char* line = NULL;
  const char* stun = english ? "NO ANSWER FROM THE STUN SERVER" : "STUNに つながりません";
  unsigned heard = mkgp2pc_netlink_heard_mask();
  int count = 0;
  for (int k = 0; k < 4; k++) {
    count += (heard >> k) & 1;
  }
  int other = mkgp2pc_netlink_mismatch();
  if (other & 1) { /* netlink.c VERSION_BUILD: the race may go apart */
    line = english ? "ANOTHER PLAYER RUNS ANOTHER BUILD" : "相手と プログラムの版が違います";
  } else if (other & 2) { /* VERSION_DISC */
    line = english ? "ANOTHER PLAYER HAS ANOTHER DISC IMAGE" : "相手と ディスクが違います";
  } else switch (others = 0, (int)(uint32_t)JOURNAL('T', mkgp2pc_meet_state(&others))) {
  case MEET_NO_SERVER:
    line = english ? "NO ANSWER FROM THE ROOM SERVER" : "へやに つながりません";
    break;
  case MEET_NO_STUN:
    line = stun;
    break;
  case MEET_FULL:
    line = english ? "THE ROOM IS FULL" : "へやは満員です";
    break;
  case MEET_REFUSED:
    line = english ? "THE ROOM SERVER REFUSED THIS PLAYER" : "へやに入れません";
    break;
  case MEET_OK:
    others = (int)(uint32_t)JOURNAL('U', others);
    if (others == 0) {
      line = english ? "NOBODY ELSE IN THIS ROOM" : "このへやには ほかの人がいません";
    } else if (count == 0) { /* heard: the others, not this one */
      line = english ? "CANNOT REACH THE OTHERS IN THE ROOM" : "へやの ほかの人に つながりません";
    }
    break;
  }
  if (line != NULL && s_frames > (line == stun ? 600 : 120)) { /* the first answers take a moment */
    mkgp2pc_gameui_text(GAMEUI_FONT_16, GAMEUI_CENTER, 320.0f, 404.0f, 1.0f, 0xFFE040FF, line);
  }
}

/* clFlowEntry::Draw, every frame. The entry screen of a network game stays
 * open until somebody presses the button; the hint for that, in the game's
 * own text, under the game's "please wait". It goes away once the timer is
 * running out (below the 10 s it is held at). */
void mkgp2pc_linkflow_lobby_draw(void) {
  if (!s_network) {
    return;
  }
  if (!s_lobbyDrawn) {
    mkgp2pc_gameui_begin(CHOICE_LAYER);
    s_lobbyDrawn = 1;
  }
  if (!s_counting || s_timer >= 10.0f) {
    mkgp2pc_gameui_hint_button(320.0f, 436.0f, s_frames, mkgp2pc_gameui_english() ? "START" : "スタート");
  }
  lobby_room_line();
}

/* clFlowEntry's destructor. */
void mkgp2pc_linkflow_lobby_closed(void) {
  if (s_lobbyDrawn) {
    mkgp2pc_gameui_end();
    s_lobbyDrawn = 0;
  }
}
