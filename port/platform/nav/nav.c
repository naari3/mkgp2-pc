/*
 * Going somewhere else than the game would by itself: the port's menu
 * (port/gfx/port_menu.cpp), its keys and the script reach the game through
 * the requests kept here. Two places in the game's sources ask, through
 * port/patches:
 *
 *   MainLoop__14FlowDispatcherFv          at the top of every frame: is another of the
 *                         top-level flows wanted (mkgp2pc_nav_flow_hook)
 *   Update__6clFlowFv    after the current selection screen's update: is
 *                         the screen before it wanted (mkgp2pc_nav_scene_hook)
 *
 * No game symbol is used here; what the game has to set for a request is
 * done by the patched source with the values handed back.
 */
#include <mkgp2pc/nav.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- top-level flows -------------------------------------------------- */

static int s_flowWanted, s_flowPending;
static int s_flowEntry;
static int s_flowNow = -1;      /* the flow MainLoop__14FlowDispatcherFv is running */
static unsigned s_flowTicks;    /* counts the hook's calls */

/* One cabinet of a linked play cannot begin the race again, go back or go to
 * another selection screen by itself: the link stays up, so it would wait for
 * the others' signal for ever, and they for its. Only the title ends the link
 * (the others then show the link error). The game mode behind s_playLinked
 * outlives the play: it counts in the screens and the race of a play only. */
static int s_playLinked;
static int s_scene; /* the selection screen running now, 0: unknown */
void mkgp2pc_nav_play_linked(int linked) { s_playLinked = linked; }
int mkgp2pc_linkflow_network(void); /* port/platform/triforce/linkflow.c */
static int in_linked_play(void) {
  /* The mode is set only behind the screen where the cabinets find each
   * other (7), and that one waits for a cabinet that has gone, too. */
  int linked = s_playLinked || mkgp2pc_linkflow_network() || s_scene == 7;
  return linked && (s_flowNow == MKGP2PC_FLOW_RACE || s_flowNow == 13 /* result */ ||
                    (s_flowNow == MKGP2PC_FLOW_MENU && s_scene > MKGP2PC_SCENE_ENTRY));
}
int mkgp2pc_nav_can_restart(void) { return s_flowNow == MKGP2PC_FLOW_RACE && !in_linked_play(); }
int mkgp2pc_nav_can_jump(void) { return !in_linked_play(); }
int mkgp2pc_nav_linked_play(void) { return in_linked_play(); }

void mkgp2pc_nav_request_flow(int flow, int entry) {
  if (in_linked_play() && !(flow == MKGP2PC_FLOW_MENU && entry == MKGP2PC_ENTRY_TITLE)) {
    fprintf(stderr, "nav: one cabinet of a linked play can only go to the title (not to flow %d, entry %d)\n", flow, entry);
    return;
  }
  s_flowWanted = flow;
  s_flowEntry = entry;
  s_flowPending = 1;
}

int mkgp2pc_nav_flow_pending(void) { return s_flowPending; }
int mkgp2pc_nav_current_flow(void) { return s_flowNow; }
unsigned mkgp2pc_nav_flow_ticks(void) { return s_flowTicks; }

static void scene_reset(void);
static int s_menuLeft; /* the menu flow has given up its screen for a flow request */
static unsigned s_sceneTick = ~0u; /* s_flowTicks when the dispatcher last asked */

int mkgp2pc_nav_flow_hook(int current, int* entry) {
  int wanted;
  s_flowNow = current;
  s_flowTicks++;
  *entry = -1;
  if (!s_flowPending) {
    return -2;
  }
  /* The menu flow's dispatcher ran in the frame before (under whichever
   * index of the flow table: 3, or 8 from the developers' scene list): its
   * screen goes first, see mkgp2pc_nav_scene_hook. */
  if (s_sceneTick == s_flowTicks - 1 && !s_menuLeft) {
    return -2;
  }
  fprintf(stderr, "nav: flow %d -> %d (entry %d)\n", current, s_flowWanted, s_flowEntry);
  wanted = s_flowWanted;
  *entry = s_flowEntry;
  s_flowPending = 0;
  s_menuLeft = 0;
  scene_reset();
  s_flowNow = wanted;
  return wanted;
}

/* The link error screen, once a frame (it runs in a loop of its own, the
 * flow under it stands still): is another flow wanted? The main loop then
 * goes on and mkgp2pc_nav_flow_hook does the rest. The two counters stay as
 * far apart as they were, so that it still knows whether the menu flow ran
 * last. */
static unsigned s_errorTick = ~0u;
static unsigned s_errorFrames; /* of the link error screen shown now */

/* MKGP2PC_LINK_ERROR_TITLE=<seconds> (a trial, off by default): the link
 * error screen goes to the title by itself after so many seconds, as the
 * port's menu does when "to the title" is chosen there. The cabinet stays
 * on that screen until the operator presses TEST, and so does the port
 * without the switch (docs/port/cabinet_link.md, "When a cabinet leaves"). */
static unsigned error_title_frames(void) {
  static int frames = -1;
  if (frames < 0) {
    const char* v = getenv("MKGP2PC_LINK_ERROR_TITLE");
    long seconds = v != NULL ? strtol(v, NULL, 10) : 0;
    frames = seconds > 0 && seconds < 3600 ? (int)seconds * 60 : 0;
    if (frames > 0) {
      fprintf(stderr, "nav: MKGP2PC_LINK_ERROR_TITLE=%ld: the link error screen goes to the title after %ld s\n", seconds,
              seconds);
    }
  }
  return (unsigned)frames;
}

int mkgp2pc_nav_link_error_hook(void) {
  const unsigned limit = error_title_frames();
  s_errorFrames = s_errorTick == s_flowTicks ? s_errorFrames + 1 : 1;
  if (s_sceneTick == s_flowTicks) {
    s_sceneTick++;
  }
  s_flowTicks++;
  s_errorTick = s_flowTicks;
  if (limit != 0 && s_errorFrames == limit && !s_flowPending) {
    fprintf(stderr, "nav: the link error screen has been up for %u s: to the title (MKGP2PC_LINK_ERROR_TITLE)\n",
            limit / 60);
    mkgp2pc_nav_request_flow(MKGP2PC_FLOW_MENU, MKGP2PC_ENTRY_TITLE);
  }
  return s_flowPending;
}
int mkgp2pc_nav_link_error_shown(void) { return s_errorTick == s_flowTicks; }

/* ---- selection screens: one step back ---------------------------------- */

/*
 * The selection screens between the coin and the race are children of one
 * flow ("kart2", Update__6clFlowFv): each one's update returns -1 while it
 * stays and the number of the next screen when it is done; the dispatcher
 * deletes it and builds the next from that number. Every screen builds
 * itself from the choices made so far (they are globals), so going back is
 * the same operation with the number of the screen before: the numbers
 * passed are kept on a stack here.
 */
enum { STACK = 16 };
static int s_stack[STACK];
static int s_top;
static int s_backWanted;

static void scene_reset(void) {
  s_top = 0;
  s_scene = 0;
  s_backWanted = 0;
}

/* Screens one can go back from and back to. The others (entry, title,
 * attract, card, the "please wait" of a linked play, ranking) either have
 * nothing before them or belong to a step that must not be repeated. */
static int backable(int scene) {
  switch (scene) {
  case MKGP2PC_SCENE_CLASS:
  case MKGP2PC_SCENE_CHARACTER:
  case MKGP2PC_SCENE_KART:
  case MKGP2PC_SCENE_CUP:
  case MKGP2PC_SCENE_ROUND:
  case MKGP2PC_SCENE_COURSE:
  case MKGP2PC_SCENE_ITEM:
  case MKGP2PC_SCENE_GP_PLEASE:
  case MKGP2PC_SCENE_TA_PLEASE:
    return 1;
  default:
    return 0;
  }
}

/* The menu flow has built its first screen (its constructor says which). */
void mkgp2pc_nav_scene_begin(int scene) {
  scene_reset();
  s_menuLeft = 0;
  s_scene = scene;
}

void mkgp2pc_nav_request_back(void) { s_backWanted = 1; }
int mkgp2pc_nav_can_back(void) { return backable(s_scene) && s_top > 0 && !in_linked_play(); }
int mkgp2pc_nav_current_scene(void) { return s_scene; }

int mkgp2pc_nav_scene_hook(int next) {
  int back = s_backWanted;
  s_backWanted = 0;
  s_sceneTick = s_flowTicks;
  /*
   * Another flow is wanted while the menu flow runs. Its destructor does not
   * delete the screen it is showing (the game only ever leaves this flow
   * through the dispatcher, with the screen already gone) but does purge the
   * resources that screen draws with: the screen has to be deleted first.
   * 0 makes the dispatcher delete it and build none; the flow is changed at
   * the top of the next frame.
   */
  if (s_flowPending) {
    if (!s_menuLeft) {
      s_menuLeft = 1;
      scene_reset();
      return 0;
    }
    return -1;
  }
  if (next == -1) {
    if (back && mkgp2pc_nav_can_back()) {
      int to = s_stack[--s_top];
      fprintf(stderr, "nav: back, screen %d -> %d\n", s_scene, to);
      s_scene = to;
      return to;
    }
    return -1;
  }
  /* forward: screens that cannot be gone back to are passed over */
  fprintf(stderr, "nav: screen %d -> %d\n", s_scene, next);
  if (backable(s_scene)) {
    if (s_top == STACK) {
      memmove(s_stack, s_stack + 1, sizeof(s_stack) - sizeof(s_stack[0]));
      s_top--;
    }
    s_stack[s_top++] = s_scene;
  }
  if (next == MKGP2PC_SCENE_ENTRY || next == MKGP2PC_SCENE_DONE) {
    s_top = 0; /* a play has ended or the race begins */
  }
  s_scene = next;
  return next;
}

/* A race flow was asked for with no race set up; the normal flow is started
 * instead (src/game/FlowDispatcher.cpp patch). */
void mkgp2pc_nav_refused(int flow, int character, int ccClass) {
  fprintf(stderr, "nav: flow %d not started, no race is set up (character %d, class %d): flow 3 instead\n", flow, character,
          ccClass);
}

/* The flow made no scene (the challenge game without its cup). */
void mkgp2pc_nav_refused_empty(int flow) {
  fprintf(stderr, "nav: flow %d has no scene now: flow 3 instead\n", flow);
  s_flowNow = 3;
}

/* A race was asked for on a course without data (the developers' set-up
 * page offers some); the normal flow is started instead
 * (src/game/FlowDispatcher.cpp patch). */
void mkgp2pc_nav_refused_course(int flow, int cup, const char* file) {
  fprintf(stderr, "nav: flow %d not started, the course of stage %d has no data (%s): flow 3 instead\n", flow, cup, file);
}
