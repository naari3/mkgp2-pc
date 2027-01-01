/*
 * The link journal: what the cabinet link (netlink.c, netmeet.c) handed the
 * game, kept in the real-time trail (port/nogfx/os_min.c, trail.bin) so
 * that one copy of a linked game plays back alone, with no network.
 *
 * The game meets the link at two kinds of places, and only there:
 *
 *  - The network board's socket commands (mediaboard.c). Each request the
 *    game sends goes through the board library's send thread, one at a
 *    time and in the order the game made them, so request k is the same
 *    request in a playback. The journal keeps, for each call into the link
 *    on its behalf (the command, and the polls of one that had to wait),
 *    the link's verdict, the result and every block it wrote into the
 *    board's memory (what arrived from the other cabinets: their messages,
 *    their photos, the addresses of connections). A playback answers
 *    request k at once with what the journal says; when the game's thread
 *    sees the answer is still set by the trail's record of its questions
 *    (NetChan_HasReply), which makes it wait for it at the same question.
 *  - Questions of the game's main thread to the link (which cabinet numbers
 *    are heard or claimed, the link's millisecond clock, the round trip to
 *    a client, whether the link is on, the room's state...). They come in
 *    the same order in a playback; the journal keeps each answer.
 *
 * A playback opens no socket: netlink.c's entry points return what the
 * journal says, and what the link does on its own (announcements, resends,
 * the room server) does not run. The parts of netlink.c that only work on
 * the game's memory (the own kart, the start) still run.
 *
 * Entries (varints unless said): 'A' k (as the difference to the last
 * entry's k + 1, zigzag), state (byte), result (its bytes swapped: the
 * board's numbers are big-endian), number of blocks, then each block's
 * address, length and contents (below); 'a' alone for the next k with state
 * 0, result 0 and no blocks (the requests of a game without the link);
 * 'Q' tag (byte), value.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mkgp2pc/triforce.h"

/* port/nogfx/os_min.c */
void mkgp2pc_trail_link_put(const uint8_t* entry, uint32_t n);
const uint8_t* mkgp2pc_trail_link_play(uint32_t* n);
int mkgp2pc_on_main_thread(void);
extern volatile uint32_t mkgp2pc_os_retrace;

typedef struct {
  uint8_t* p;
  uint32_t used, size;
} Buf;
static void put(Buf* b, const void* data, uint32_t n) {
  if (b->used + n > b->size) {
    uint32_t size = b->size ? b->size : 256;
    while (b->used + n > size) {
      size *= 2;
    }
    uint8_t* p = (uint8_t*)realloc(b->p, size);
    if (p == NULL) {
      return;
    }
    b->p = p;
    b->size = size;
  }
  memcpy(b->p + b->used, data, n);
  b->used += n;
}
static void put_varint(Buf* b, uint64_t v) {
  uint8_t out[10];
  uint32_t n = 0;
  while (v >= 0x80) {
    out[n++] = (uint8_t)(v | 0x80);
    v >>= 7;
  }
  out[n++] = (uint8_t)v;
  put(b, out, n);
}
static int get_varint(const uint8_t* p, uint32_t end, uint32_t* at, uint64_t* v) {
  uint64_t r = 0;
  for (int shift = 0; *at < end && shift < 64; shift += 7) {
    const uint8_t b = p[(*at)++];
    r |= (uint64_t)(b & 0x7f) << shift;
    if (!(b & 0x80)) {
      *v = r;
      return 1;
    }
  }
  return 0;
}

/* ---- playback: the journal, indexed ---- */
static int s_mode = -1; /* -1 not decided, 0 recording, 1 playing */
static const uint8_t* s_log;
static uint32_t s_logBytes;
static uint32_t* s_entryAt;   /* per request entry (in log order): its offset */
static uint32_t* s_entryNext; /* the number + 1 of the same request's next entry, 0 none */
static uint32_t* s_first;     /* per request: the number + 1 of its first entry, 0 none */
static uint32_t s_requests;
static int s_outOfStep;

static uint64_t zigzag(int64_t v) {
  return v < 0 ? ((uint64_t)(-(v + 1)) << 1) | 1 : (uint64_t)v << 1;
}
static int64_t unzigzag(uint64_t v) {
  return v & 1 ? -(int64_t)(v >> 1) - 1 : (int64_t)(v >> 1);
}
static uint32_t swap32(uint32_t v) {
  return v >> 24 | (v >> 8 & 0xff00) | (v << 8 & 0xff0000) | v << 24;
}
/* `*k` holds the last entry's k and becomes this one's. */
static int skip_entry(uint32_t* at, uint64_t* k) {
  uint64_t v, blocks, length;
  const uint8_t kind = s_log[(*at)++];
  if (kind == 'Q') {
    *at += 1;
    return get_varint(s_log, s_logBytes, at, &v) ? 'Q' : 0;
  }
  if (kind == 'a') {
    *k += 1;
    return 'A';
  }
  if ((kind != 'A' && kind != 'P') || !get_varint(s_log, s_logBytes, at, &v)) {
    return 0;
  }
  *k += 1 + unzigzag(v);
  *at += 1;
  if (!get_varint(s_log, s_logBytes, at, &v) || !get_varint(s_log, s_logBytes, at, &blocks)) {
    return 0;
  }
  for (uint64_t i = 0; i < blocks; i++) {
    if (!get_varint(s_log, s_logBytes, at, &v) || !get_varint(s_log, s_logBytes, at, &length)) {
      return 0;
    }
    for (uint64_t done = 0, zeros, other; done < length;) {
      if (!get_varint(s_log, s_logBytes, at, &zeros) || !get_varint(s_log, s_logBytes, at, &other) ||
          zeros + other == 0 || other > s_logBytes - *at) {
        return 0;
      }
      done += zeros + other;
      *at += (uint32_t)other;
    }
  }
  return kind;
}
static void index_log(void) {
  uint32_t at = 0, entries = 0, room = 0;
  uint32_t* last = NULL;
  uint64_t k = (uint64_t)-1;
  while (at < s_logBytes) {
    const uint32_t start = at;
    const int kind = skip_entry(&at, &k);
    if (kind == 0 || at > s_logBytes || (kind != 'Q' && k >= 0x1000000)) {
      fprintf(stderr, "link journal: broken after %u bytes; the rest is not used\n", (unsigned)start);
      s_logBytes = start;
      break;
    }
    if (kind == 'Q') {
      continue;
    }
    if (k >= s_requests) {
      const uint32_t n = (uint32_t)k + 1024;
      s_first = (uint32_t*)realloc(s_first, n * sizeof(uint32_t));
      last = (uint32_t*)realloc(last, n * sizeof(uint32_t));
      memset(s_first + s_requests, 0, (n - s_requests) * sizeof(uint32_t));
      memset(last + s_requests, 0, (n - s_requests) * sizeof(uint32_t));
      s_requests = n;
    }
    if (entries == room) {
      room = room ? room * 2 : 1024;
      s_entryAt = (uint32_t*)realloc(s_entryAt, room * sizeof(uint32_t));
      s_entryNext = (uint32_t*)realloc(s_entryNext, room * sizeof(uint32_t));
    }
    s_entryAt[entries] = start;
    s_entryNext[entries] = 0;
    if (last[k] == 0) {
      s_first[k] = entries + 1;
    } else {
      s_entryNext[last[k] - 1] = entries + 1;
    }
    last[k] = ++entries;
  }
  free(last);
  fprintf(stderr, "link journal: %u bytes, %u entries of requests\n", (unsigned)s_logBytes, (unsigned)entries);
}

int mkgp2pc_journal_playing(void) {
  if (s_mode < 0) {
    uint32_t n = 0;
    const uint8_t* p = mkgp2pc_trail_link_play(&n);
    s_mode = p != NULL;
    if (p != NULL) {
      s_log = p;
      s_logBytes = n;
      index_log();
    }
  }
  return s_mode == 1;
}

static void out_of_step(const char* why) {
  if (!s_outOfStep) {
    s_outOfStep = 1;
    fprintf(stderr, "link journal: out of step at retrace %u: %s; the link answers nothing from here on\n",
            (unsigned)mkgp2pc_os_retrace, why);
  }
}

/* ---- requests (mediaboard.c) ---- */
/* A block is kept as its difference (xor) to the last block written at the
 * same address with the same length, as runs of zeros and of other bytes:
 * what the other cabinets send changes little from one frame to the next
 * (a third of the size). Recording and playback keep the same table. */
#define LAST_BLOCKS 512
typedef struct {
  uint32_t address, length;
  uint8_t* data;
} LastBlock;
/* Two tables: one for the requests (the board library's thread, in the
 * order of the requests), one for the polls of waiting requests (the
 * game's thread, in the order of its retraces): a playback applies the two
 * kinds at different times, each in its own order. */
static LastBlock s_last[2][LAST_BLOCKS];
static uint8_t* last_block(int table, uint32_t address, uint32_t length) {
  static uint8_t* zeros;
  static uint32_t zerosLength;
  uint32_t h = (address * 2654435761u ^ length) % LAST_BLOCKS;
  for (uint32_t i = 0; i < LAST_BLOCKS; i++, h = (h + 1) % LAST_BLOCKS) {
    LastBlock* b = &s_last[table][h];
    if (b->data != NULL && b->address == address && b->length == length) {
      return b->data;
    }
    if (b->data == NULL) {
      if ((b->data = (uint8_t*)calloc(1, length)) != NULL) {
        b->address = address;
        b->length = length;
      }
      return b->data;
    }
  }
  if (zerosLength < length) { /* the table is full: against zeros */
    free(zeros);
    zeros = (uint8_t*)calloc(1, length);
    zerosLength = zeros != NULL ? length : 0;
  }
  memset(zeros, 0, zerosLength);
  return zeros;
}
static Buf s_blocks;      /* the blocks written during the call being kept */
static uint32_t s_blockCount;
static int s_capturing;
static int s_polling;

/* `poll`: a waiting request's poll on the game's thread (mediaboard.c) */
void mkgp2pc_journal_begin(int poll) {
  s_blocks.used = 0;
  s_blockCount = 0;
  s_capturing = 1;
  s_polling = poll != 0;
}
/* mediaboard.c: the link wrote into the board's memory */
void mkgp2pc_journal_store(uint32_t address, const uint8_t* data, uint32_t length) {
  if (!s_capturing) {
    return;
  }
  uint8_t* last = last_block(s_polling, address, length);
  put_varint(&s_blocks, address);
  put_varint(&s_blocks, length);
  for (uint32_t i = 0; i < length;) {
    uint32_t zeros = i, other;
    while (i < length && data[i] == last[i]) {
      i++;
    }
    zeros = i - zeros;
    other = i;
    while (i < length && (data[i] != last[i] || (i + 1 < length && data[i + 1] != last[i + 1]))) {
      i++;
    }
    put_varint(&s_blocks, zeros);
    put_varint(&s_blocks, i - other);
    for (uint32_t j = other; j < i; j++) {
      const uint8_t x = data[j] ^ last[j];
      put(&s_blocks, &x, 1);
    }
  }
  memcpy(last, data, length);
  s_blockCount++;
}
/* The call for request k is over: kept when it said something (a poll that
 * still waits and wrote nothing is left out). */
void mkgp2pc_journal_end(uint32_t k, int state, uint32_t result, int poll) {
  static Buf entry;
  static uint32_t lastK = (uint32_t)-1;
  s_capturing = 0;
  if (poll && state == MKGP2PC_NETLINK_LATER && s_blockCount == 0) {
    return;
  }
  entry.used = 0;
  if (!poll && k == lastK + 1 && state == 0 && result == 0 && s_blockCount == 0) {
    put(&entry, "a", 1);
  } else {
    put(&entry, poll ? "P" : "A", 1);
    put_varint(&entry, zigzag((int64_t)k - (int64_t)lastK - 1));
    const uint8_t st = (uint8_t)state;
    put(&entry, &st, 1);
    put_varint(&entry, swap32(result));
    put_varint(&entry, s_blockCount);
    put(&entry, s_blocks.p, s_blocks.used);
  }
  lastK = k;
  mkgp2pc_trail_link_put(entry.p, entry.used);
}
/* The entry at `at` ('A' or 'P'): its state and result, and its blocks
 * written into the board's memory when `apply`. */
static int play_entry(uint32_t at, uint32_t* result, int apply) {
  uint64_t v, blocks, address, length;
  const uint8_t kind = s_log[at++];
  get_varint(s_log, s_logBytes, &at, &v);
  const int state = s_log[at++];
  get_varint(s_log, s_logBytes, &at, &v);
  *result = swap32((uint32_t)v);
  get_varint(s_log, s_logBytes, &at, &blocks);
  for (uint64_t b = 0; apply && b < blocks; b++) {
    get_varint(s_log, s_logBytes, &at, &address);
    get_varint(s_log, s_logBytes, &at, &length);
    uint8_t* last = last_block(kind == 'P', (uint32_t)address, (uint32_t)length);
    for (uint64_t i = 0, zeros, other; i < length;) {
      get_varint(s_log, s_logBytes, &at, &zeros);
      get_varint(s_log, s_logBytes, &at, &other);
      i += zeros;
      for (uint64_t j = 0; j < other && i < length; j++, i++) {
        last[i] ^= s_log[at++];
      }
    }
    mkgp2pc_mediaboard_store((uint32_t)address, last, (uint32_t)length);
  }
  return state;
}
/* Playback of request k: writes what the request itself wrote into the
 * board's memory and gives the verdict and result (LATER: no answer in the
 * journal). A request that had to wait was answered as done whatever its
 * last poll said (mediaboard.c); what its polls wrote comes at the
 * retraces of the polls (mkgp2pc_journal_polls). */
int mkgp2pc_journal_request(uint32_t k, uint32_t* result) {
  int state = MKGP2PC_NETLINK_LATER, waited = 0;
  if (s_outOfStep || k >= s_requests) {
    return state;
  }
  for (uint32_t e = s_first[k]; e != 0; e = s_entryNext[e - 1]) {
    const uint32_t at = s_entryAt[e - 1];
    if (s_log[at] == 'a') {
      state = 0;
      *result = 0;
      continue;
    }
    state = play_entry(at, result, s_log[at] == 'A');
    if (state == MKGP2PC_NETLINK_LATER) {
      waited = 1;
    }
  }
  return waited && state != MKGP2PC_NETLINK_LATER ? MKGP2PC_NETLINK_DONE : state;
}

static uint32_t s_queryAt; /* where the search for the next question starts */
/* Playback, in the retrace tick after the link's own tick (question 'K'):
 * the polls the recorded run made in this tick, which come next in the
 * journal, write into the board's memory now, as they did then (the game
 * sees their answers later, when the trail says). */
void mkgp2pc_journal_polls(void) {
  uint32_t at = s_queryAt;
  while (!s_outOfStep && at < s_logBytes && s_log[at] != 'Q') {
    const uint32_t start = at;
    uint64_t k = 0;
    uint32_t result;
    if (skip_entry(&at, &k) == 0) {
      break;
    }
    if (s_log[start] == 'P') {
      play_entry(start, &result, 1);
    }
  }
  s_queryAt = at;
}

/* ---- questions of the main thread (netlink.c, linkflow.c) ---- */
static uint32_t s_offMain; /* questions from other threads: answered live, not kept */
/* `value` is the live answer; a playback gives the recorded one instead
 * (and the live one is not asked: the callers pass 0). */
uint64_t mkgp2pc_journal_answer(int tag, uint64_t value) {
  if (!mkgp2pc_on_main_thread()) {
    if (s_offMain++ == 0) {
      fprintf(stderr, "link journal: question %c from another thread than the game's; not kept\n", tag);
    }
    return value;
  }
  if (mkgp2pc_journal_playing()) {
    while (!s_outOfStep && s_queryAt < s_logBytes) {
      uint32_t at = s_queryAt;
      uint64_t k = 0;
      const uint8_t kind = s_log[at];
      if (skip_entry(&at, &k) == 0) {
        break;
      }
      if (kind == 'Q') {
        uint32_t v = s_queryAt + 2;
        uint64_t recorded = 0;
        const uint8_t was = s_log[s_queryAt + 1];
        get_varint(s_log, s_logBytes, &v, &recorded);
        s_queryAt = at;
        if (was != (uint8_t)tag) {
          char why[80];
          snprintf(why, sizeof(why), "question %c where the recorded run asked %c", tag, was);
          out_of_step(why);
          return value;
        }
        return recorded;
      }
      s_queryAt = at;
    }
    if (!s_outOfStep && s_queryAt >= s_logBytes) {
      out_of_step("the recorded questions are used up");
    }
    return value;
  }
  uint8_t entry[12];
  Buf b = {entry, 0, sizeof(entry)};
  put(&b, "Q", 1);
  const uint8_t t = (uint8_t)tag;
  put(&b, &t, 1);
  put_varint(&b, value);
  mkgp2pc_trail_link_put(b.p, b.used);
  return value;
}
