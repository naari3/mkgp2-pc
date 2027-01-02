#ifndef MKGP2PC_TALLY_H
#define MKGP2PC_TALLY_H

/* Kinds of the per-race counters of every kart (mkgp2pc_race_tally in
 * port/platform/debug/debug.c, control port `tally`). The first six are the
 * game's own (clRankLog, RankLog.cpp's patch); the rest measure
 * MKGP2PC_LINK_HITS=owner ("Hits decided by the kart's cabinet" in
 * port/platform/triforce/netlink.c). */
enum {
  MKGP2PC_TALLY_RESET,      /* initStartRace (slot -1) */
  MKGP2PC_TALLY_USED,       /* OnItemUsed: the kart used an item */
  MKGP2PC_TALLY_HIT_GIVEN,  /* OnItemHitKart: an item the kart threw hit a kart */
  MKGP2PC_TALLY_HIT_TAKEN,  /* OnHit: an item hit the kart */
  MKGP2PC_TALLY_BLOCKED,    /* OnShieldBlock: the drift's shield took an item */
  MKGP2PC_TALLY_HOP,        /* IncJumpCount */
  MKGP2PC_TALLY_BOX,        /* OnItemBoxHit */
  MKGP2PC_TALLY_TOUCHED,    /* an item reached the kart here and was left to the cabinet that drives it */
  MKGP2PC_TALLY_REPLAYED,   /* a hit that the kart's cabinet said, started here */
  MKGP2PC_TALLY_MISSED,     /* touched here, and its cabinet said no hit within a second */
  MKGP2PC_TALLY_UNSEEN,     /* its cabinet said a hit with no touch here within a second */
  MKGP2PC_TALLY_USE_WAITS,  /* own kart: items used after the item button went down */
  MKGP2PC_TALLY_USE_MS,     /* own kart: ms from the button going down to the use, summed */
  MKGP2PC_TALLY_USE_DROPPED, /* a use said by the kart's cabinet that could not be made here within three seconds */
  MKGP2PC_TALLY_BOX_ASK,    /* an item box asked for the kart's roulette, the kart free for one (ItemSelect::StartRouletteSpin) */
  MKGP2PC_TALLY_ROULETTE,   /* the kart's roulette started (from a box, or on a client from the host's frame) */
  MKGP2PC_TALLY_KINDS
};

#endif
