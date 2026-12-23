/* The game's std::deque<DriveStep> (8-byte elements), for the callers that
 * reach its member functions by address name.
 *
 * In the original the waypoint queue of the drive behaviour is one MSL C++
 * std::deque instantiation (0x801E2BD0..0x801E4524, see
 * src/game/clEnemyHitPosture.cpp). Units written as C, and C++ units that model
 * the queue as an opaque member, call those member functions as fn_801Exxxx.
 * On the host the instantiation comes from port/compat/include/deque under
 * its Itanium names, so nothing defines the address names; as stubs they
 * left the queue uninitialised, and the tracker's destructor then freed
 * whatever stale pointer sat in the block map field.
 *
 * Same object layout and same algorithms as port/compat/include/deque. */
#include <stddef.h>

typedef struct DriveStep {
  int waypoint;
  int duration;
} DriveStep;

typedef struct DriveQueue {
  unsigned bufsize;
  unsigned mapCapacity;
  unsigned mapSize;
  unsigned mapStart; /* stays 0: the block map is a plain array here */
  DriveStep** map;
  unsigned start;
  unsigned size;
} DriveQueue;

void* mkgp2pc_new(unsigned n) __asm__("mkgp2pc_game_new");
void mkgp2pc_delete(void* p) __asm__("mkgp2pc_game_delete");

static void add_block(DriveQueue* q, unsigned where) {
  if (q->mapSize == q->mapCapacity) {
    unsigned cap = q->mapCapacity ? q->mapCapacity * 2 : 4;
    DriveStep** m = (DriveStep**)mkgp2pc_new(cap * sizeof(DriveStep*));
    for (unsigned i = 0; i < q->mapSize; i++) m[i] = q->map[i];
    mkgp2pc_delete(q->map);
    q->map = m;
    q->mapCapacity = cap;
  }
  for (unsigned i = q->mapSize; i > where; i--) q->map[i] = q->map[i - 1];
  q->map[where] = (DriveStep*)mkgp2pc_new(q->bufsize * sizeof(DriveStep));
  q->mapSize++;
}
static DriveStep* at(DriveQueue* q, unsigned i) { return q->map[i / q->bufsize] + i % q->bufsize; }

/* clear(); the block map itself stays allocated (the destructor's caller
 * frees it: PathStorage in src/game/DriveBehavior_dtor.cpp) */
void DriveStepDeque_clear(DriveQueue* q) {
  for (unsigned i = 0; i < q->mapSize; i++) mkgp2pc_delete(q->map[i]);
  q->mapSize = 0;
  q->start = 0;
  q->size = 0;
}
/* the element part of ~deque() */
void DriveStepDeque_tear_down(DriveQueue* q) { DriveStepDeque_clear(q); }

/* pop_front() */
void DriveStepDeque_pop_front(DriveQueue* q) {
  if (q->size == 0) return;
  q->start++;
  q->size--;
  if (q->start >= q->bufsize && q->mapSize > 1) { /* give the first block back */
    mkgp2pc_delete(q->map[0]);
    for (unsigned i = 1; i < q->mapSize; i++) q->map[i - 1] = q->map[i];
    q->mapSize--;
    q->start -= q->bufsize;
  }
}

/* push_front(value) */
void DriveStepDeque_push_front(DriveQueue* q, const DriveStep* value) {
  if (q->start == 0) {
    add_block(q, 0);
    q->start = q->bufsize;
  }
  q->start--;
  *at(q, q->start) = *value;
  q->size++;
}

/* deque(n): n value-initialised elements */
DriveQueue* DriveStepDeque_ctor(DriveQueue* q, unsigned n) {
  q->bufsize = 512 / sizeof(DriveStep);
  q->mapCapacity = q->mapSize = q->mapStart = 0;
  q->map = NULL;
  q->start = q->size = 0;
  while (n--) {
    if (q->start + q->size == q->mapSize * q->bufsize) add_block(q, q->mapSize);
    DriveStep* e = at(q, q->start + q->size);
    e->waypoint = 0;
    e->duration = 0;
    q->size++;
  }
  return q;
}

/* the block map's operator[] (Metrowerks::cdeque<const void*>) */
typedef struct DriveRing {
  unsigned capacity, count, head;
  DriveStep** data;
} DriveRing;
DriveStep** PtrCDeque_at(DriveRing* ring, unsigned i) {
  unsigned at = ring->head + i;
  if (ring->capacity != 0 && at >= ring->capacity) at -= ring->capacity;
  return &ring->data[at];
}

/* The game's vector of 4-byte elements (MSL std::__vector_pod<unsigned long>,
 * 0x80146000 at() and 0x8007C644 insert(pos, n, value)), for the units that
 * reach those two members by their C names (include/game/types/PtrVec.h,
 * resultscene_shared.h, ChoicePanelInline.h, clObjCollChecker.cpp).
 *
 * Until the sync of 2026-12-24 one host unit still instantiated the real
 * std::vector<unsigned long> and the renames table gave its members these
 * names; since then every unit that holds such a vector either names its own
 * element type (vector<TextManager *>::at, a different host function) or
 * calls the C name, so nothing defined them and the stubs returned 0: a null
 * element pointer for every label and sprite of the result popups.
 * Layout as port/compat/include/vector: capacity, size, data. */
typedef struct PtrVecRaw {
  unsigned capacity;
  unsigned size;
  void** data;
} PtrVecRaw;

void** PtrVec_At(PtrVecRaw* v, unsigned i) {
  if (i >= v->size) __builtin_trap(); /* MSL throws std::out_of_range */
  return v->data + i;
}

void PtrVec_InsertFill(PtrVecRaw* v, void** pos, unsigned n, void* const* val) {
  unsigned at = (unsigned)(pos - v->data);
  void* value = *val; /* may live in this vector */
  if (n == 0) return;
  if (v->size + n > v->capacity) {
    unsigned cap = v->capacity * 2 > v->size + n ? v->capacity * 2 : v->size + n;
    void** d = (void**)mkgp2pc_new(cap * sizeof(void*));
    for (unsigned i = 0; i < v->size; i++) d[i] = v->data[i];
    if (v->data) mkgp2pc_delete(v->data);
    v->data = d;
    v->capacity = cap;
  }
  for (unsigned i = v->size; i > at; i--) v->data[i - 1 + n] = v->data[i - 1];
  for (unsigned i = 0; i < n; i++) v->data[at + i] = value;
  v->size += n;
}
