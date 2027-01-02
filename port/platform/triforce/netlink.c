/*
 * Cabinet link: the network board's socket commands on the host's network.
 *
 * The game talks to the other cabinets through the ac* socket library
 * (src/triforce/acsocket.c), which turns every call into a media board
 * command (src/triforce/amsock.c). mediaboard.c hands those commands to
 * mkgp2pc_netlink_command() below. What the game does on top of them
 * (src/game/PcbConn.cpp, PCBCheck.cpp) is unchanged; the
 * protocol is written up in docs/port/cabinet_link.md.
 *
 * The game's network is fixed: cabinet N (1-4, the "PCB ID" of the test
 * menu) is 192.168.29.(149+N), it listens on TCP port 5000-5008 and connects
 * to the other three. It recognises an incoming connection by its source
 * address. None of that exists on a PC, so:
 *
 *  - Every cabinet has one real UDP port, BASE + 64 + k for cabinet k+1
 *    (BASE 29500, MKGP2PC_LINK_PORT). Several cabinets on one PC do not
 *    collide. Everything between two cabinets travels between those two
 *    ports: the announcements and all of the game's connections.
 *  - Where a cabinet runs is learned from announcements: every second each
 *    cabinet sends a small datagram to the broadcast address and to this PC,
 *    to the ports of the other three, and to BASE + 68, where every copy
 *    listens. MKGP2PC_LINK_PEERS ("2=192.168.1.20,3=example.org:29566")
 *    names hosts by hand instead; those are sent the announcement directly.
 *  - The game's TCP connections are streams inside datagrams (see
 *    "connections" below): bytes arrive complete and in order as the game
 *    expects, but a lost datagram does not hold the stream up the way TCP
 *    does, because every datagram repeats what has not been confirmed yet.
 *    A connection is named by the cabinet that opened it and a number, and
 *    carries the game address of its sender, which the accepting side
 *    reports to the game.
 *  - A cabinet that has not been heard from behaves like an address nobody
 *    answers at: the connect fails after the game's connect timeout.
 *
 * So this is a link between PC builds only; it is not the wire format of the
 * arcade board (and the game's own messages are in host byte order).
 *
 * MKGP2PC_LINK=0 turns all of it off (every socket command fails, as before
 * this file existed). MKGP2PC_TRACE_LINK=1 logs connections and once in five
 * seconds the traffic, 2 also the commands.
 *
 * For the game flow (port/platform/triforce/linkflow.c):
 * mkgp2pc_netlink_set_active() is the same switch at run time,
 * mkgp2pc_netlink_heard_mask() says which cabinet numbers are taken, also
 * while the link is off and before this copy has a number, and
 * mkgp2pc_netlink_address_ok() says whether the number just set was free on
 * this PC.
 *
 * All calls come from the game with the port's "interrupt" lock held or from
 * the retrace tick; nothing here blocks and there are no threads.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET HostSocket;
typedef int socklen_t_;
#define NO_SOCKET INVALID_SOCKET
#define close_host closesocket
static int host_error(void) { return WSAGetLastError(); }
static int would_block(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY; }
static void non_blocking(HostSocket s) {
  u_long on = 1;
  ioctlsocket(s, FIONBIO, &on);
}
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
/* A datagram to a port nobody has open must not make the next receive fail. */
static void no_reset_reports(HostSocket s) {
  BOOL off = FALSE;
  DWORD done = 0;
  WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof(off), NULL, 0, &done, NULL, NULL);
}
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int HostSocket;
typedef socklen_t socklen_t_;
#define NO_SOCKET (-1)
#define close_host close
static int host_error(void) { return errno; }
static int would_block(int e) { return e == EWOULDBLOCK || e == EAGAIN || e == EINPROGRESS || e == EALREADY; }
static void non_blocking(HostSocket s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
static void no_reset_reports(HostSocket s) { (void)s; }
#endif

#include "mkgp2pc/camera.h"
#include "mkgp2pc/control.h"
#include "mkgp2pc/debug.h"
#include "mkgp2pc/triforce.h"
#include "netmeet.h"

/* linkflow.c's link journal (linkjournal.c): a playback of a dump answers
 * the game's questions to the link from it and opens no socket. */
int mkgp2pc_journal_playing(void);
uint64_t mkgp2pc_journal_answer(int tag, uint64_t value);

/* Error numbers as the game's log names them (AcError_LogIfError in src/game/NamCam.cpp
 * knows 9, 23, 24, 50, 55): the BSD ones. */
enum { E_BADF = 9, E_INVAL = 22, E_NFILE = 23, E_WOULDBLOCK = 35, E_NETDOWN = 50, E_NOTCONN = 57, E_TIMEDOUT = 60, E_CONNREFUSED = 61 };

#define MAX_SOCKETS 64
#define MAX_CABINETS 4
#define ANNOUNCE_SIZE 12
#define VERSION_SIZE 32 /* the version datagram after each announcement (version_build) */
#define SETTINGS_SIZE 16 /* the settings datagram after it (settings_build) */
#define CLAIM_SIZE 16   /* "MKGP2PCC", the claimed cabinet's game address, a nonce (mkgp2pc_netlink_claim) */
#define CLAIM_KEEP 1500 /* ms a claim heard counts */

typedef enum { FREE, FRESH, LISTENING, CONNECTING, CONNECTED, CAMERA } Kind;

typedef struct {
  Kind kind;
  int error;
  uint32_t timeout[3]; /* send, receive, connect; milliseconds */
  uint16_t port;       /* game port bound to */
  int chan;            /* CONNECTING, CONNECTED: its connection, or -1 */
  /* connect */
  uint8_t target[4];
  uint16_t targetPort;
  uint64_t since;
  /* the camera's web server (see "the camera" below) */
  int forCamera;       /* made while the link is off: good for the camera only */
  uint32_t camAsked;   /* bytes of the request taken so far */
  uint8_t camTail[4];  /* the last four of them */
  int camAnswering;    /* the request is complete */
  uint32_t camSent;    /* bytes of the answer the game has */
} Sock;

typedef struct {
  int known;
  int fixed; /* 1 from MKGP2PC_LINK_PEERS, 2 from the room (netmeet.c) */
  struct in_addr host;
  uint16_t port;  /* network order */
  uint64_t local; /* when it was last heard on this PC */
} Peer;

static Sock s_sock[MAX_SOCKETS];
static Peer s_peer[MAX_CABINETS];
static int s_fixedPeers;
static uint8_t s_address[4]; /* this cabinet's game address; 0 until the game sets it */
static HostSocket s_announce = NO_SOCKET; /* this cabinet's port: announcements and connections */
static int s_announceIndex = -1;
static HostSocket s_observe = NO_SOCKET; /* hears the announcements without a cabinet number */
static uint64_t s_heard[MAX_CABINETS];   /* when each cabinet was last heard; 0 never */
static uint64_t s_probeAt;               /* the next local_probe */
static unsigned s_probeFailed[MAX_CABINETS]; /* probes in a row that found the port taken */
static HostSocket s_claim = NO_SOCKET;   /* the port of the number this copy is claiming (mkgp2pc_netlink_claim) */
static int s_claimIndex = -1;
static uint32_t s_claimNonce;
static int s_claimBindFails;
static uint64_t s_claimSent;
static uint64_t s_claimHeardAt[MAX_CABINETS];   /* another copy's claim of each number, when last heard */
static uint32_t s_claimHeardNonce[MAX_CABINETS]; /* and the smallest nonce among those heard lately */
static int s_active = 1; /* mkgp2pc_netlink_set_active */
static uint64_t s_announced;
static int s_state; /* 0 not looked at, 1 on, -1 off */
static int s_trace;
static int s_base = 29500;
static uint64_t s_sent, s_received, s_reported;         /* bytes of the game, for the trace */
static uint64_t s_datagrams, s_repeats, s_lost, s_dropped; /* sent, sent again, not sent (MKGP2PC_LINK_LOSS), not understood */
static int s_probe;
static int s_delay, s_jitter, s_loss, s_lossRun; /* measurement options, see wire_send() */
static uint64_t s_wire, s_covers; /* bytes handed to the wire, datagrams of earlier bytes (flush) */
static int s_cover = -1;          /* MKGP2PC_LINK_COVER, see flush() */

static uint64_t now_ms(void) {
#ifdef _WIN32
  return GetTickCount64();
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

/* The same clock for the game's link code in port/patches (PcbConn.cpp,
 * PCBCheck.cpp): the waits that the arcade program counts in frames last at
 * least as long as on the cabinet when this copy runs faster than 60 frames
 * a second (full speed, F10/Tab). */
static unsigned netlink_ms_live(void) { return (unsigned)now_ms(); }

#define TRACE(...) \
  do { \
    if (s_trace) { \
      fprintf(stderr, "link: " __VA_ARGS__); \
      fputc('\n', stderr); \
    } \
  } while (0)

static int configured(void) {
  if (s_state == 0) {
    const char* e = getenv("MKGP2PC_LINK");
    const char* port = getenv("MKGP2PC_LINK_PORT");
    const char* peers = getenv("MKGP2PC_LINK_PEERS");
    s_state = (e != NULL && e[0] == '0') ? -1 : 1;
    s_trace = getenv("MKGP2PC_TRACE_LINK") != NULL ? atoi(getenv("MKGP2PC_TRACE_LINK")) : 0;
    s_delay = getenv("MKGP2PC_LINK_DELAY") != NULL ? atoi(getenv("MKGP2PC_LINK_DELAY")) : 0;
    s_jitter = getenv("MKGP2PC_LINK_JITTER") != NULL ? atoi(getenv("MKGP2PC_LINK_JITTER")) : 0;
    s_loss = getenv("MKGP2PC_LINK_LOSS") != NULL ? atoi(getenv("MKGP2PC_LINK_LOSS")) : 0;
    s_lossRun = getenv("MKGP2PC_LINK_LOSS_RUN") != NULL ? atoi(getenv("MKGP2PC_LINK_LOSS_RUN")) : 1;
    s_probe = getenv("MKGP2PC_LINK_PROBE") != NULL;
    if (port != NULL && atoi(port) > 0 && atoi(port) < 65000) {
      s_base = atoi(port);
    }
#ifdef _WIN32
    if (s_state == 1) {
      WSADATA data;
      if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        s_state = -1;
      }
    }
#endif
    while (s_state == 1 && peers != NULL && *peers != 0) { /* "2=host,3=host:port" */
      char name[128];
      int id = atoi(peers), n = 0;
      const char* p = strchr(peers, '=');
      const char* end = strchr(peers, ',');
      if (p != NULL && (end == NULL || p < end)) {
        int udp = 0;
        for (p++; *p != 0 && *p != ',' && *p != ':' && n < (int)sizeof(name) - 1; p++) {
          name[n++] = *p;
        }
        name[n] = 0;
        if (*p == ':') {
          udp = atoi(p + 1);
        }
        if (id >= 1 && id <= MAX_CABINETS) {
          struct addrinfo hints, *info = NULL;
          memset(&hints, 0, sizeof(hints));
          hints.ai_family = AF_INET;
          hints.ai_socktype = SOCK_DGRAM;
          if (getaddrinfo(name, NULL, &hints, &info) == 0 && info != NULL) {
            s_peer[id - 1].host = ((struct sockaddr_in*)info->ai_addr)->sin_addr;
            s_peer[id - 1].port = htons((uint16_t)(udp > 0 && udp < 65536 ? udp : s_base + 64 + id - 1));
            s_peer[id - 1].known = s_peer[id - 1].fixed = 1;
            s_fixedPeers = 1;
            freeaddrinfo(info);
          } else {
            fprintf(stderr, "link: MKGP2PC_LINK_PEERS: cannot resolve \"%s\"\n", name);
          }
        }
      }
      peers = end != NULL ? end + 1 : "";
    }
    if (s_state == 1) {
      fprintf(stderr, "link: cabinet link on, UDP ports %d-%d%s\n", s_base + 64, s_base + 64 + MAX_CABINETS,
              s_fixedPeers ? ", peers from MKGP2PC_LINK_PEERS" : "");
    }
  }
  return s_state == 1;
}

static int enabled(void) { return configured() && s_active; }
/* For port/gfx/video_aurora.c (hires_wait): a hold of the game longer than
 * the link's patience would cut linked copies off. */
static int netlink_enabled_live(void) { return enabled(); }

/* 192.168.29.150 is cabinet index 0. -1: not a cabinet address. */
static int cabinet_index(const uint8_t* a) {
  if (a[0] == 192 && a[1] == 168 && a[2] == 29 && a[3] >= 150 && a[3] < 150 + MAX_CABINETS) {
    return a[3] - 150;
  }
  return -1;
}

/* ---- the wire, and a worse one for measurements --------------------------------
 *
 * MKGP2PC_LINK_DELAY=<ms>   every datagram leaves that much later (one way)
 * MKGP2PC_LINK_JITTER=<ms>  plus a random 0..ms each, so they may overtake
 * MKGP2PC_LINK_LOSS=<%>     that share of the datagrams is not sent at all
 * MKGP2PC_LINK_LOSS_RUN=<n> and each time, n in a row to that cabinet
 * The waiting ones leave from mkgp2pc_netlink_pump(), which runs on every
 * retrace, with every send, receive and select of the game, and every
 * millisecond while the no-graphics build waits (MKGP2PC_HZ). */
typedef struct Late {
  struct Late* next;
  uint64_t at;
  int peer, length;
  uint8_t data[1];
} Late;
static Late* s_late;

static void wire_out(int peer, const uint8_t* data, int length) {
  struct sockaddr_in to;
  if (s_announce == NO_SOCKET || !s_peer[peer].known) {
    return;
  }
  memset(&to, 0, sizeof(to));
  to.sin_family = AF_INET;
  to.sin_addr = s_peer[peer].host;
  to.sin_port = s_peer[peer].port;
  if (!mkgp2pc_meet_send((uintptr_t)s_announce, data, length, &to)) {
    sendto(s_announce, (const char*)data, length, 0, (struct sockaddr*)&to, sizeof(to));
  }
}

/* The numbers of the loss and delay options: not the C library's rand(),
 * which is the game's own random numbers (Rand15 in src/game/Rand.cpp): a
 * test with loss moved the game's items and the karts, and a playback of
 * such a run (linkjournal.c), which sends nothing, went apart at the entry. */
static int wire_random(void) {
  static uint32_t x = 0x2545f491u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return (int)(x >> 1);
}

static void wire_send(int peer, const uint8_t* data, int length) {
  static int runLeft[MAX_CABINETS];
  Late *e, **p;
  s_datagrams++;
  s_wire += (uint64_t)length;
  if (peer >= 0 && peer < MAX_CABINETS && runLeft[peer] > 0) {
    runLeft[peer]--;
    s_lost++;
    return;
  }
  if (s_loss > 0 && wire_random() % 100 < s_loss) {
    if (peer >= 0 && peer < MAX_CABINETS && s_lossRun > 1) {
      runLeft[peer] = s_lossRun - 1;
    }
    s_lost++;
    return;
  }
  if (s_delay <= 0 && s_jitter <= 0) {
    wire_out(peer, data, length);
    return;
  }
  e = (Late*)malloc(sizeof(Late) + (size_t)length);
  if (e == NULL) {
    return;
  }
  e->at = now_ms() + (uint64_t)(s_delay > 0 ? s_delay : 0) + (s_jitter > 0 ? (uint64_t)(wire_random() % (s_jitter + 1)) : 0);
  e->peer = peer;
  e->length = length;
  memcpy(e->data, data, (size_t)length);
  for (p = &s_late; *p != NULL && (*p)->at <= e->at; p = &(*p)->next) {
  }
  e->next = *p;
  *p = e;
}

static void late_release(uint64_t now, int all) {
  while (s_late != NULL && (all || s_late->at <= now)) {
    Late* e = s_late;
    s_late = e->next;
    if (!all) {
      wire_out(e->peer, e->data, e->length);
    }
    free(e);
  }
}

/* ---- connections -------------------------------------------------------------
 *
 * A connection of the game is a pair of byte streams between two cabinets'
 * UDP ports. Datagram: 32 bytes of header, then up to MSS bytes of one
 * stream. Fields are in host byte order, like the game's own messages.
 *
 *    0  "MKL2"
 *    4  u8  type: 1 open, 2 opened, 3 data, 4 no such connection
 *    5  u8  flags: 1 the stream ends after these bytes, 2 the sender is
 *           missing bytes before some it already has, 4 "echo" is valid,
 *           8 the sender is the side that opened the connection
 *    6  u16 number of the connection, chosen by the side that opened it
 *    8  4 bytes: game address of the sender
 *   12  u16 game port connected to
 *   14  u16 number of stream bytes that follow the header
 *   16  u32 offset of those bytes in the sender's stream
 *   20  u32 how far the sender has the other stream, complete
 *   24  u32 sender's clock, milliseconds
 *   28  u32 the other side's clock as last received, plus the time since
 *
 * There is no waiting for a lost datagram: every datagram with new bytes
 * also repeats the unconfirmed bytes before them, as far as they fit, and
 * the game sends every frame. Only when that is not enough (more than MSS
 * bytes open, or nothing new to send) the oldest unconfirmed piece is sent
 * again, on the receiver's hint (flag 2) or after 1.5 round trips. Every
 * datagram with bytes is confirmed on the next pump.
 *
 * The game opens one connection per direction and writes on the one it
 * opened, about 250 bytes a frame; the buffers here are far larger than
 * anything it sends. */
#define HEADER 32
#define MSS 1200
#define RING (1u << 18)
#define WINDOW 0x8000u /* bytes sent and not confirmed, at most */
#define MAX_CHANS 48
#define MAX_RANGES 16

enum { T_OPEN = 1, T_OPENED, T_DATA, T_NONE };
enum { F_END = 1, F_GAP = 2, F_ECHO = 4, F_OPENER = 8 };

typedef enum { CH_FREE, CH_OPENING, CH_INCOMING, CH_OPEN, CH_DEAD } ChanState;

typedef struct {
  ChanState state;
  int peer;   /* cabinet index of the other side */
  int opener; /* this side opened it */
  int owned;  /* a socket of the game has it */
  uint16_t id;
  uint16_t gamePort;
  uint8_t *tx, *rx;        /* RING bytes each, indexed by stream offset */
  uint32_t una, sent, end; /* out: confirmed, sent at least once, written by the game */
  uint32_t rxRead, rxNext; /* in: read by the game, complete up to */
  struct {
    uint32_t from, to;
  } range[MAX_RANGES]; /* pieces received beyond rxNext */
  int ranges;
  int ended; /* the other side closed; its stream ends at endAt */
  uint32_t endAt;
  int needAck;
  uint64_t heard, progress, nudged, openAt, quiet;
  int backoff;
  int rtt; /* round trip, smoothed, ms; -1 not measured */
  int haveStamp;
  uint32_t stamp;
  uint64_t stampAt;
} Chan;

static Chan s_chan[MAX_CHANS];
static uint16_t s_nextId;

static int32_t ahead(uint32_t a, uint32_t b) { return (int32_t)(a - b); } /* > 0: a is after b */

static Chan* chan_new(int peer, int opener, uint16_t id, uint16_t gamePort, ChanState state, uint64_t now) {
  for (int i = 0; i < MAX_CHANS; i++) {
    Chan* c = &s_chan[i];
    if (c->state == CH_FREE) {
      memset(c, 0, sizeof(*c));
      c->tx = (uint8_t*)malloc(RING);
      c->rx = (uint8_t*)malloc(RING);
      if (c->tx == NULL || c->rx == NULL) {
        free(c->tx);
        free(c->rx);
        return NULL;
      }
      c->state = state;
      c->peer = peer;
      c->opener = opener;
      c->id = id;
      c->gamePort = gamePort;
      c->rtt = -1;
      c->heard = c->progress = c->quiet = now;
      return c;
    }
  }
  return NULL;
}

static void chan_free(Chan* c) {
  free(c->tx);
  free(c->rx);
  c->tx = c->rx = NULL;
  c->state = CH_FREE;
}

static Chan* chan_find(int peer, int opener, uint16_t id) {
  for (int i = 0; i < MAX_CHANS; i++) {
    Chan* c = &s_chan[i];
    if (c->state != CH_FREE && c->peer == peer && c->opener == opener && c->id == id) {
      return c;
    }
  }
  return NULL;
}

static void emit_raw(int peer, int type, int flags, uint16_t id, uint16_t gamePort, uint32_t offset, uint32_t ack,
                     uint32_t stamp, uint32_t echo, const uint8_t* ring, uint32_t length) {
  uint8_t d[HEADER + MSS];
  uint16_t length16 = (uint16_t)length;
  memcpy(d, "MKL2", 4);
  d[4] = (uint8_t)type;
  d[5] = (uint8_t)flags;
  memcpy(d + 6, &id, 2);
  memcpy(d + 8, s_address, 4);
  memcpy(d + 12, &gamePort, 2);
  memcpy(d + 14, &length16, 2);
  memcpy(d + 16, &offset, 4);
  memcpy(d + 20, &ack, 4);
  memcpy(d + 24, &stamp, 4);
  memcpy(d + 28, &echo, 4);
  for (uint32_t i = 0; i < length; i++) {
    d[HEADER + i] = ring[(offset + i) & (RING - 1)];
  }
  wire_send(peer, d, (int)(HEADER + length));
}

static void emit(Chan* c, int type, int flags, uint32_t offset, uint32_t length, uint64_t now) {
  uint32_t echo = 0;
  if (c->opener) {
    flags |= F_OPENER;
  }
  if (c->ranges > 0) {
    flags |= F_GAP;
  }
  if (c->haveStamp) {
    flags |= F_ECHO;
    echo = c->stamp + (uint32_t)(now - c->stampAt);
  }
  emit_raw(c->peer, type, flags, c->id, c->gamePort, offset, c->rxNext, (uint32_t)now, echo, c->tx, length);
  c->needAck = 0;
  c->quiet = now;
}

/* The oldest bytes not confirmed, once more. */
static void repeat(Chan* c, uint64_t now) {
  uint32_t n = c->sent - c->una;
  emit(c, T_DATA, 0, c->una, n > MSS ? MSS : n, now);
  s_repeats++;
}

/* New bytes of the game, each datagram filled up with what went before.
 *
 * Over a long way the bytes not yet confirmed are far more than one
 * datagram holds (300 ms: some 6 KB to a client, about 415 bytes a frame):
 * a frame's bytes then went out in about three datagrams, and three or four
 * lost in a row held that client still for a round trip and more. So each
 * new byte goes out MKGP2PC_LINK_COVER times in all (default 5, 0 or 1 =
 * only the fill-up): after the filled-up datagram, the earlier unconfirmed
 * bytes follow in one or two more, at most 2 * MSS. On a short way the
 * bytes are confirmed before that and nothing more goes out. A receiver
 * takes bytes it has already as before, so older builds understand it
 * (census.md 139). */
static void flush(Chan* c, uint64_t now) {
  if (c->state != CH_OPEN) {
    return;
  }
  while (ahead(c->end, c->sent) > 0 && ahead(c->una + WINDOW, c->sent) > 0) {
    uint32_t from = c->sent;
    uint32_t n = c->end - c->sent;
    uint32_t room = c->una + WINDOW - c->sent;
    if (n > room) {
      n = room;
    }
    if (n > MSS) {
      n = MSS;
    }
    if (c->una == c->sent) {
      c->progress = now;
    }
    c->sent = from + n;
    const uint32_t fresh = n;
    if (n < MSS) {
      uint32_t back = from - c->una;
      if (back > MSS - n) {
        back = MSS - n;
      }
      from -= back;
      n += back;
    }
    emit(c, T_DATA, 0, from, n, now);
    if (s_cover < 0) {
      const char* e = getenv("MKGP2PC_LINK_COVER");
      s_cover = e != NULL ? atoi(e) : 5;
    }
    /* each new byte goes out s_cover times in all, as far as not confirmed */
    uint32_t left = s_cover > 1 ? fresh * (uint32_t)s_cover : 0;
    left = left > n ? left - n : 0;
    if (left > 2 * MSS) {
      left = 2 * MSS;
    }
    while (left > 0 && ahead(from, c->una) > 0) {
      uint32_t m = from - c->una;
      if (m > MSS) {
        m = MSS;
      }
      if (m > left) {
        m = left;
      }
      from -= m;
      left -= m;
      emit(c, T_DATA, 0, from, m, now);
      s_covers++;
    }
  }
}

static void chan_close(Chan* c, uint64_t now) {
  if (c->state == CH_OPEN) {
    uint32_t n = c->end - c->una; /* the end of the stream, with what is still open if it fits */
    if (n > MSS) {
      n = MSS;
    }
    emit(c, T_DATA, F_END, c->end - n, n, now);
    emit(c, T_DATA, F_END, c->end - n, n, now);
  } else if (c->state == CH_OPENING || c->state == CH_INCOMING) {
    emit_raw(c->peer, T_NONE, c->opener ? F_OPENER : 0, c->id, c->gamePort, 0, 0, 0, 0, NULL, 0);
  }
  chan_free(c);
}

static int listening_on(uint16_t gamePort) {
  for (int i = 0; i < MAX_SOCKETS; i++) {
    if (s_sock[i].kind == LISTENING && s_sock[i].port == gamePort) {
      return 1;
    }
  }
  return 0;
}

static void chan_data(Chan* c, uint32_t offset, const uint8_t* data, uint32_t length) {
  uint32_t from = offset, to = offset + length;
  if (ahead(c->rxNext, from) > 0) { /* the front is known already */
    uint32_t skip = c->rxNext - from;
    if (skip >= length) {
      return;
    }
    data += skip;
    from = c->rxNext;
  }
  if (ahead(to, c->rxRead + RING) > 0) { /* more than the game has room for: it comes again */
    to = c->rxRead + RING;
    if (ahead(to, from) <= 0) {
      return;
    }
  }
  for (uint32_t i = 0; i < to - from; i++) {
    c->rx[(from + i) & (RING - 1)] = data[i];
  }
  if (from != c->rxNext) {
    int at = -1;
    for (int r = 0; r < c->ranges; r++) {
      if (ahead(from, c->range[r].to) <= 0 && ahead(c->range[r].from, to) <= 0) {
        at = r;
        break;
      }
    }
    if (at >= 0) {
      if (ahead(c->range[at].from, from) > 0) {
        c->range[at].from = from;
      }
      if (ahead(to, c->range[at].to) > 0) {
        c->range[at].to = to;
      }
    } else if (c->ranges < MAX_RANGES) {
      c->range[c->ranges].from = from;
      c->range[c->ranges].to = to;
      c->ranges++;
    }
    return;
  }
  c->rxNext = to;
  for (int r = 0; r < c->ranges;) {
    if (ahead(c->range[r].from, c->rxNext) <= 0) {
      if (ahead(c->range[r].to, c->rxNext) > 0) {
        c->rxNext = c->range[r].to;
      }
      c->range[r] = c->range[--c->ranges];
      r = 0;
    } else {
      r++;
    }
  }
}

static void chan_input(const uint8_t* d, int size, const struct sockaddr_in* from, uint64_t now) {
  uint16_t id, gamePort, length;
  uint32_t offset, ack, stamp, echo;
  int type, flags, peer;
  Chan* c;
  if (size < HEADER) {
    s_dropped++;
    return;
  }
  type = d[4];
  flags = d[5];
  memcpy(&id, d + 6, 2);
  memcpy(&gamePort, d + 12, 2);
  memcpy(&length, d + 14, 2);
  memcpy(&offset, d + 16, 4);
  memcpy(&ack, d + 20, 4);
  memcpy(&stamp, d + 24, 4);
  memcpy(&echo, d + 28, 4);
  peer = cabinet_index(d + 8);
  if (peer < 0 || peer == s_announceIndex || length > MSS || HEADER + (int)length != size) {
    s_dropped++;
    return;
  }
  if (s_peer[peer].fixed == 1 && s_peer[peer].host.s_addr != from->sin_addr.s_addr) {
    /* That cabinet's address was given (MKGP2PC_LINK_PEERS): another
     * sender only names it (census.md 88). In a room, mkgp2pc_meet_allows
     * has already kept out what does not come from a member. */
    s_dropped++;
    return;
  }
  if (!s_peer[peer].known) { /* it knows this cabinet from its MKGP2PC_LINK_PEERS and no announcement comes through */
    s_peer[peer].known = 1;
    s_peer[peer].host = from->sin_addr;
    s_peer[peer].port = from->sin_port;
  }
  s_heard[peer] = now;
  c = chan_find(peer, !(flags & F_OPENER), id);
  if (type == T_NONE) {
    if (c != NULL) {
      c->state = CH_DEAD;
    }
    return;
  }
  if (type == T_OPEN && c == NULL && listening_on(gamePort)) {
    c = chan_new(peer, 0, id, gamePort, CH_INCOMING, now);
  }
  if (c == NULL) {
    emit_raw(peer, T_NONE, (flags & F_OPENER) ? 0 : F_OPENER, id, gamePort, 0, 0, 0, 0, NULL, 0);
    return;
  }
  if (c->state == CH_DEAD) {
    return;
  }
  c->heard = now;
  c->stamp = stamp;
  c->stampAt = now;
  c->haveStamp = 1;
  if (flags & F_ECHO) {
    int32_t sample = (int32_t)((uint32_t)now - echo);
    if (sample >= 0 && sample < 10000) {
      c->rtt = c->rtt < 0 ? sample : c->rtt + (sample - c->rtt) / 8;
    }
  }
  if (type == T_OPEN) {
    emit(c, T_OPENED, 0, 0, 0, now);
    return;
  }
  if (c->state == CH_OPENING) {
    c->state = CH_OPEN;
  }
  if (type != T_DATA) {
    return;
  }
  if (ahead(ack, c->una) > 0 && ahead(ack, c->sent) <= 0) {
    c->una = ack;
    c->progress = now;
    c->backoff = 0;
  }
  if ((flags & F_GAP) && c->una != c->sent && now - c->nudged >= (uint64_t)(c->rtt > 20 ? c->rtt / 2 : 10)) {
    c->nudged = now;
    repeat(c, now);
  }
  if (length > 0) {
    chan_data(c, offset, d + HEADER, length);
    c->needAck = 1;
  }
  if (flags & F_END) {
    c->ended = 1;
    c->endAt = offset + length;
    c->needAck = 1;
  }
}

static void chan_timers(uint64_t now) {
  for (int i = 0; i < MAX_CHANS; i++) {
    Chan* c = &s_chan[i];
    switch (c->state) {
    case CH_OPENING:
      if (s_peer[c->peer].known && (c->openAt == 0 || now - c->openAt >= 100)) {
        c->openAt = now;
        emit(c, T_OPEN, 0, 0, 0, now);
      }
      break;
    case CH_OPEN:
    case CH_INCOMING:
      if (now - c->heard > 30000) { /* the game gives up long before (180 polls without data) */
        c->state = CH_DEAD;
        break;
      }
      flush(c, now);
      if (c->una != c->sent) {
        uint64_t wait = (uint64_t)((c->rtt < 0 ? 100 : c->rtt) * 3 / 2 + 20) << (c->backoff > 4 ? 4 : c->backoff);
        if (now - c->progress >= (wait > 1000 ? 1000 : wait)) {
          c->progress = now;
          c->backoff++;
          repeat(c, now);
        }
      }
      if (c->needAck || now - c->quiet >= 500) {
        emit(c, T_DATA, 0, c->sent, 0, now);
      }
      break;
    case CH_DEAD:
      if (!c->owned) {
        chan_free(c);
      }
      break;
    default:
      break;
    }
  }
}

static void announce_input(const uint8_t* msg, const struct sockaddr_in* from, uint64_t now);

/* Everything that has arrived at one of the two ports. */
static void version_input(const uint8_t* v, uint64_t now);
static void settings_input(const uint8_t* v);

static void claim_input(const uint8_t* d, uint64_t now);
static void goodbye_input(const uint8_t* msg);
void mkgp2pc_netlink_claim_end(void);

static void wire_input(HostSocket source, uint64_t now) {
  uint8_t d[HEADER + MSS + 64]; /* room for a relay's framing */
  struct sockaddr_in from;
  for (int errors = 0; source != NO_SOCKET && errors < 16;) {
    socklen_t_ size = sizeof(from);
    int n = (int)recvfrom(source, (char*)d, sizeof(d), 0, (struct sockaddr*)&from, &size);
    if (n < 0) {
      if (would_block(host_error())) {
        break;
      }
      errors++; /* Windows reports here that an earlier datagram found no port open */
      continue;
    }
    if (source == s_announce && mkgp2pc_meet_datagram(d, &n, &from)) {
      continue; /* the STUN server's answer, or the relay's */
    }
    if (!mkgp2pc_meet_allows(from.sin_addr.s_addr)) {
      s_dropped++; /* with a room, only its members and this LAN are heard */
      continue;
    }
    mkgp2pc_meet_heard(from.sin_addr.s_addr, now);
    if (n == ANNOUNCE_SIZE && memcmp(d, "MKGP2PC1", 8) == 0) {
      announce_input(d, &from, now);
    } else if (n == ANNOUNCE_SIZE && memcmp(d, "MKGP2PC0", 8) == 0) {
      goodbye_input(d);
    } else if (n == VERSION_SIZE && memcmp(d, "MKGP2PCV", 8) == 0) {
      version_input(d, now);
    } else if (n == SETTINGS_SIZE && memcmp(d, "MKGP2PCS", 8) == 0) {
      settings_input(d);
    } else if (n == CLAIM_SIZE && memcmp(d, "MKGP2PCC", 8) == 0) {
      claim_input(d, now);
    } else if (n >= 4 && memcmp(d, "MKL2", 4) == 0 && source == s_announce && s_active) {
      chan_input(d, n, &from, now);
    } else {
      s_dropped++;
    }
  }
}

static void netlink_pump_live(void) {
  uint64_t now;
  if (s_state != 1 || !s_active || s_announce == NO_SOCKET) {
    return;
  }
  now = now_ms();
  late_release(now, 0);
  wire_input(s_announce, now);
  chan_timers(now);
}

/* ---- announcements --------------------------------------------------------- */

#define OBSERVE_PORT (s_base + 64 + MAX_CABINETS)

static int bound_to(HostSocket s, int port) {
  struct sockaddr_in a;
  socklen_t_ size = sizeof(a);
  return getsockname(s, (struct sockaddr*)&a, &size) == 0 && ntohs(a.sin_port) == port;
}

/* Every copy listens here as well, several on one PC side by side: the
 * announcements sent to the broadcast address arrive at all of them. That
 * is how a copy without a cabinet number hears the other PCs. */
static void observe_open(void) {
  struct sockaddr_in a;
  int on = 1;
  if (s_observe != NO_SOCKET) {
    return;
  }
  s_observe = socket(AF_INET, SOCK_DGRAM, 0);
  if (s_observe == NO_SOCKET) {
    return;
  }
  setsockopt(s_observe, SOL_SOCKET, SO_REUSEADDR, (const char*)&on, sizeof(on));
#ifdef SO_REUSEPORT
  setsockopt(s_observe, SOL_SOCKET, SO_REUSEPORT, (const char*)&on, sizeof(on));
#endif
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons((uint16_t)OBSERVE_PORT);
  if (bind(s_observe, (struct sockaddr*)&a, sizeof(a)) != 0) {
    close_host(s_observe);
    s_observe = NO_SOCKET;
    return;
  }
  non_blocking(s_observe);
}

/* Cabinets on this PC, for a copy that has no number and so no announcement
 * port of its own: a number is taken when its port cannot be bound twice in
 * a row. Once is not enough: another copy without a number may be probing
 * the port this instant, and two copies started together probe in step.
 * They took each other for all four cabinets, and the coin led to a game
 * alone ("four cabinets are already there"). So the pauses differ as well.
 * A taken number not noticed yet does no harm: announce_open cannot have it
 * and the next one is tried. */
static void local_probe(uint64_t now) {
#ifdef _WIN32
  static uint32_t pause;
  if (pause == 0) pause = (uint32_t)GetCurrentProcessId();
#else
  static uint32_t pause;
  if (pause == 0) pause = (uint32_t)getpid();
#endif
  pause = pause * 1103515245u + 12345u;
  s_probeAt = now + 600 + (pause >> 16) % 700;
  for (int k = 0; k < MAX_CABINETS; k++) {
    struct sockaddr_in a;
    HostSocket s;
    if (k == s_claimIndex && s_claim != NO_SOCKET) {
      s_probeFailed[k] = 0; /* this copy holds it */
      continue;
    }
    s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == NO_SOCKET) {
      return;
    }
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)(s_base + 64 + k));
    s_probeFailed[k] = bind(s, (struct sockaddr*)&a, sizeof(a)) != 0 ? s_probeFailed[k] + 1 : 0;
    if (s_probeFailed[k] >= 2) {
      s_heard[k] = now;
    }
    close_host(s);
  }
}

/* ---- claiming a cabinet number (network versus on demand, linkflow.c) ------
 *
 * The link sleeps at the title, so a copy coming to the network entry
 * screen hears only the cabinets already in a game. Two players who press
 * start in the same instant on two PCs found the same number free, both
 * took cabinet 1, did not listen to each other's announcements (their own
 * number) and each played alone; on one PC the port probes of copies
 * without a number could make a number look taken for an instant. So a
 * number is claimed first, for half a second:
 *  - on this PC by binding its port, which only one copy can hold (a bind
 *    that fails is tried again on later frames: another copy's probe holds
 *    a port only for a moment);
 *  - towards the other PCs by a claim datagram every 100 ms to the port
 *    everybody listens on: whoever hears a claim of its number with a
 *    smaller nonce gives the number up and claims the next free one; a
 *    copy that has the number already announces itself at once.
 * Builds without this drop the claim datagram as not understood; their
 * announcement, which they send at once when they take a number, makes a
 * claiming copy give the number up just the same. */
static void claim_input(const uint8_t* d, uint64_t now) {
  int index = cabinet_index(d + 8);
  uint32_t nonce;
  memcpy(&nonce, d + 12, 4);
  if (index < 0) {
    return;
  }
  if (index == s_claimIndex && nonce == s_claimNonce) {
    return; /* this copy's own, back through the broadcast */
  }
  if (index == s_announceIndex && s_announce != NO_SOCKET) {
    s_announced = 0; /* the number is ours: say so now, not in up to a second */
    return;
  }
  if (s_claimHeardAt[index] == 0 || now - s_claimHeardAt[index] > CLAIM_KEEP || nonce < s_claimHeardNonce[index]) {
    s_claimHeardNonce[index] = nonce;
  }
  s_claimHeardAt[index] = now;
}

static void claim_send(uint64_t now) {
  uint8_t msg[CLAIM_SIZE];
  int on = 1;
  struct sockaddr_in to;
  memcpy(msg, "MKGP2PCC", 8);
  msg[8] = 192;
  msg[9] = 168;
  msg[10] = 29;
  msg[11] = (uint8_t)(150 + s_claimIndex);
  memcpy(msg + 12, &s_claimNonce, 4);
  s_claimSent = now;
  setsockopt(s_claim, SOL_SOCKET, SO_BROADCAST, (const char*)&on, sizeof(on));
  memset(&to, 0, sizeof(to));
  to.sin_family = AF_INET;
  to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  to.sin_port = htons((uint16_t)OBSERVE_PORT);
  sendto(s_claim, (const char*)msg, sizeof(msg), 0, (struct sockaddr*)&to, sizeof(to));
  for (int k = 0; k < MAX_CABINETS; k++) { /* a cabinet named by hand, which a broadcast may not reach */
    if (s_peer[k].fixed) {
      to.sin_addr = s_peer[k].host;
      to.sin_port = s_peer[k].port;
      sendto(s_claim, (const char*)msg, sizeof(msg), 0, (struct sockaddr*)&to, sizeof(to));
    }
  }
}

/* Bit k: another copy claimed cabinet k+1 lately with a smaller nonce than
 * `nonce`, or announced it (heard in the last 3 s). */
static unsigned claimed_mask_live(uint32_t nonce) {
  unsigned mask = 0;
  uint64_t now = now_ms();
  if (!configured()) {
    return 0;
  }
  for (int k = 0; k < MAX_CABINETS; k++) {
    if (s_claimHeardAt[k] != 0 && now - s_claimHeardAt[k] <= CLAIM_KEEP && s_claimHeardNonce[k] < nonce) {
      mask |= 1u << k;
    }
    if (k != s_announceIndex && s_heard[k] != 0 && now - s_heard[k] < 3000) {
      mask |= 1u << k; /* local_probe leaves the number claimed alone: this is another copy's announcement */
    }
  }
  return mask;
}

/* One frame of claiming cabinet index+1 with `nonce`. 0: nothing against
 * it so far; 1: another copy has it or claims it first; -1: its port stays
 * taken on this PC. */
static int claim_live(int index, uint32_t nonce) {
  uint64_t now;
  if (!configured() || s_state != 1 || index < 0 || index >= MAX_CABINETS) {
    return -1;
  }
  now = now_ms();
  if (index != s_claimIndex || nonce != s_claimNonce) {
    mkgp2pc_netlink_claim_end();
    s_claimIndex = index;
    s_claimNonce = nonce;
    s_claimBindFails = 0;
  }
  if (s_claim == NO_SOCKET) {
    struct sockaddr_in a;
    s_claim = socket(AF_INET, SOCK_DGRAM, 0);
    if (s_claim == NO_SOCKET) {
      return -1;
    }
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)(s_base + 64 + index));
    if (bind(s_claim, (struct sockaddr*)&a, sizeof(a)) != 0) {
      close_host(s_claim);
      s_claim = NO_SOCKET;
      return ++s_claimBindFails >= 6 ? -1 : 0;
    }
    non_blocking(s_claim);
    no_reset_reports(s_claim);
    s_claimSent = 0;
  }
  observe_open();
  wire_input(s_observe, now);
  wire_input(s_claim, now);
  if (s_claimSent == 0 || now - s_claimSent >= 100) {
    claim_send(now);
  }
  return (claimed_mask_live(nonce) >> index) & 1;
}

/* A number for a claim, different in every copy and every time: the
 * process, the clock to the microsecond and a counter, mixed. */
static unsigned nonce_live(void) {
  static uint64_t count;
  uint64_t x;
#ifdef _WIN32
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  x = (uint64_t)c.QuadPart ^ ((uint64_t)GetCurrentProcessId() << 32);
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  x = (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec ^ ((uint64_t)getpid() << 32);
#endif
  x += ++count * 0x9E3779B97F4A7C15ull; /* splitmix64 */
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  x ^= x >> 31;
  return (uint32_t)x;
}

/* The claim is given up (or was not needed): its port is let go. */
static void claim_end_live(void) {
  if (s_claim != NO_SOCKET) {
    close_host(s_claim);
    s_claim = NO_SOCKET;
  }
  s_claimIndex = -1;
}

static void announce_open(void) {
  int index = cabinet_index(s_address);
  struct sockaddr_in a;
  int on = 1;
  if (index == s_announceIndex && (index < 0 || s_announce != NO_SOCKET)) {
    return;
  }
  if (s_announce != NO_SOCKET) {
    close_host(s_announce);
    s_announce = NO_SOCKET;
  }
  s_announceIndex = index;
  if (index < 0) {
    return;
  }
  if (s_claim != NO_SOCKET && s_claimIndex == index) {
    s_announce = s_claim; /* claimed (mkgp2pc_netlink_claim): the port is this copy's already */
    s_claim = NO_SOCKET;
    s_claimIndex = -1;
  } else {
    mkgp2pc_netlink_claim_end();
    s_announce = socket(AF_INET, SOCK_DGRAM, 0);
  }
  if (s_announce == NO_SOCKET) {
    return;
  }
  setsockopt(s_announce, SOL_SOCKET, SO_BROADCAST, (const char*)&on, sizeof(on));
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons((uint16_t)(s_base + 64 + index));
  if (!bound_to(s_announce, s_base + 64 + index) && bind(s_announce, (struct sockaddr*)&a, sizeof(a)) != 0) {
    uint64_t start = now_ms(); /* a copy without a number may be looking at the port this instant (local_probe) */
    while (now_ms() - start < 3 && bind(s_announce, (struct sockaddr*)&a, sizeof(a)) != 0) {
    }
  }
  if (!bound_to(s_announce, s_base + 64 + index)) {
    fprintf(stderr, "link: UDP port %d is in use: is another copy running as cabinet %d? (MKGP2PC_PCB_ID)\n",
            s_base + 64 + index, index + 1);
    close_host(s_announce);
    s_announce = NO_SOCKET;
    return;
  }
  non_blocking(s_announce);
  no_reset_reports(s_announce);
  on = 1 << 20; /* a frame's worth from three cabinets waits here between two pumps */
  setsockopt(s_announce, SOL_SOCKET, SO_RCVBUF, (const char*)&on, sizeof(on));
  s_announced = 0;
}

static void announce_input(const uint8_t* msg, const struct sockaddr_in* from, uint64_t now) {
  int index = cabinet_index(msg + 8);
  int local;
  if (index < 0 || index == s_announceIndex) {
    return;
  }
  s_heard[index] = now;
  if (s_peer[index].fixed == 2 && s_peer[index].host.s_addr == from->sin_addr.s_addr && s_peer[index].port != from->sin_port) {
    /* The room named another port than the one this cabinet's datagrams
     * come from: its router numbers the way to here differently. Answers
     * only pass to where they came from. */
    fprintf(stderr, "link: cabinet %d sends from port %d\n", index + 1, ntohs(from->sin_port));
    s_peer[index].port = from->sin_port;
  }
  if (s_peer[index].fixed || !s_active) {
    return;
  }
  /* A cabinet on this PC is heard twice, through the broadcast and
   * directly: the direct address wins while it keeps coming. */
  local = from->sin_addr.s_addr == htonl(INADDR_LOOPBACK);
  if (local) {
    s_peer[index].local = now;
  } else if (s_peer[index].known && now - s_peer[index].local < 5000) {
    return;
  }
  if (!s_peer[index].known || s_peer[index].host.s_addr != from->sin_addr.s_addr) {
    char text[32];
    snprintf(text, sizeof(text), "%s", inet_ntoa(from->sin_addr));
    fprintf(stderr, "link: cabinet %d is at %s\n", index + 1, text);
  }
  s_peer[index].known = 1;
  s_peer[index].host = from->sin_addr;
  s_peer[index].port = from->sin_port; /* every announcement leaves from the cabinet's own port */
}

/* The version datagram: "MKGP2PCV", the sender's game address, its build
 * (the commit it was built from, link_census.py writes it) and a hash of
 * its disc image's file table. Sent after every announcement. Two copies of
 * different builds, or with different disc images, can link and then go
 * apart without a word: the game's own messages are the same, what the
 * port does around them may not be. Builds before this one send no such
 * datagram (and drop it). A difference is logged and shown in the network
 * entry screen (linkflow.c); the link is made all the same (census.md 80). */
extern const char mkgp2pc_build_id[];
void* DVDGetFSTLocation(void);
static uint8_t s_versionOther[MAX_CABINETS]; /* VERSION_* differences of each cabinet, as last heard */
static uint64_t s_versionAt[MAX_CABINETS];   /* when its version datagram came last; 0 never */
enum { VERSION_BUILD = 1, VERSION_DISC = 2 };

static uint32_t disc_hash(void) {
  static uint32_t hash;
  const uint8_t* fst;
  if (hash == 0 && (fst = (const uint8_t*)DVDGetFSTLocation()) != NULL) {
    uint32_t entries = (uint32_t)fst[8] << 24 | (uint32_t)fst[9] << 16 | (uint32_t)fst[10] << 8 | fst[11];
    hash = 2166136261u; /* FNV-1a over the entries: every file's place and size */
    for (uint32_t i = 0; i < entries * 12 && i < (1u << 20); i++) {
      hash = (hash ^ fst[i]) * 16777619u;
    }
    hash |= 1;
  }
  return hash;
}

static void version_build(uint8_t* v) {
  uint32_t disc = disc_hash();
  memset(v, 0, VERSION_SIZE);
  memcpy(v, "MKGP2PCV", 8);
  memcpy(v + 8, s_address, 4);
  strncpy((char*)v + 12, mkgp2pc_build_id, 16);
  memcpy(v + 28, &disc, 4);
}

static void version_input(const uint8_t* v, uint64_t now) {
  uint8_t mine[VERSION_SIZE];
  int index = cabinet_index(v + 8), other = 0;
  uint32_t disc, ours;
  char build[17];
  if (index < 0 || index == s_announceIndex) {
    return;
  }
  version_build(mine);
  memcpy(build, v + 12, 16);
  build[16] = 0;
  if (strcmp(build, "unknown") != 0 && strcmp(mkgp2pc_build_id, "unknown") != 0 && memcmp(v + 12, mine + 12, 16) != 0) {
    other |= VERSION_BUILD;
  }
  memcpy(&disc, v + 28, 4);
  memcpy(&ours, mine + 28, 4);
  if (disc != 0 && ours != 0 && disc != ours) {
    other |= VERSION_DISC;
  }
  if (other != s_versionOther[index] || s_versionAt[index] == 0) {
    if (other & VERSION_BUILD) {
      fprintf(stderr, "link: cabinet %d runs another build (%s; this one %s)\n", index + 1, build, mkgp2pc_build_id);
    }
    if (other & VERSION_DISC) {
      fprintf(stderr, "link: cabinet %d has another disc image (file table %08x; this one %08x)\n", index + 1,
              (unsigned)disc, (unsigned)ours);
    }
  }
  s_versionOther[index] = (uint8_t)other;
  s_versionAt[index] = now;
}

/* The settings datagram: "MKGP2PCS", the sender's game address and the
 * switches of the port that change what its cabinet does in a linked play
 * (SETTING_*). Sent after every version datagram. What all cabinets of a
 * play must agree on is decided from these (mkgp2pc_link_leave); builds
 * before this one send none, and drop it. */
enum { SETTING_KNOWN = 0x80000000u, SETTING_STAY = 1, SETTING_HITS = 2, SETTING_NOSTOP = 4 };
static uint32_t s_settingsOf[MAX_CABINETS]; /* SETTING_* each cabinet said last; 0 never */
int mkgp2pc_link_stay_on(void);
static int hits_owner(void);

static uint32_t settings_mine(void) {
  const char* nostop = getenv("MKGP2PC_LINK_NOSTOP");
  return SETTING_KNOWN | (mkgp2pc_link_stay_on() ? SETTING_STAY : 0) | (hits_owner() ? SETTING_HITS : 0) |
         (nostop != NULL && nostop[0] == '1' ? SETTING_NOSTOP : 0);
}

static void settings_build(uint8_t* v) {
  uint32_t flags = settings_mine();
  memset(v, 0, SETTINGS_SIZE);
  memcpy(v, "MKGP2PCS", 8);
  memcpy(v + 8, s_address, 4);
  memcpy(v + 12, &flags, 4);
}

static void settings_input(const uint8_t* v) {
  int index = cabinet_index(v + 8);
  uint32_t flags;
  if (index < 0 || index == s_announceIndex) {
    return;
  }
  memcpy(&flags, v + 12, 4);
  flags |= SETTING_KNOWN;
  if (flags != s_settingsOf[index]) {
    if ((flags ^ settings_mine()) & ~SETTING_KNOWN) {
      fprintf(stderr, "link: cabinet %d has other switches:%s%s%s (this one:%s%s%s)\n", index + 1,
              flags & SETTING_STAY ? " MKGP2PC_LINK_STAY" : "", flags & SETTING_HITS ? " MKGP2PC_LINK_HITS=owner" : "",
              flags & SETTING_NOSTOP ? " MKGP2PC_LINK_NOSTOP" : "", mkgp2pc_link_stay_on() ? " MKGP2PC_LINK_STAY" : "",
              hits_owner() ? " MKGP2PC_LINK_HITS=owner" : "",
              settings_mine() & SETTING_NOSTOP ? " MKGP2PC_LINK_NOSTOP" : "");
    }
    s_settingsOf[index] = flags;
  }
}

/* For the network entry screen: VERSION_BUILD when a cabinet heard now
 * runs another build, or one so old that it says nothing about it (heard
 * for 5 s without a version datagram); VERSION_DISC for another disc
 * image. */
static int mismatch_live(void) {
  int other = 0;
  uint64_t now = now_ms();
  if (!configured()) {
    return 0;
  }
  for (int k = 0; k < MAX_CABINETS; k++) {
    static uint64_t firstHeard[MAX_CABINETS];
    static uint8_t saidOld[MAX_CABINETS];
    int heard = k != s_announceIndex && s_heard[k] != 0 && now - s_heard[k] < 3000;
    if (!heard) {
      firstHeard[k] = 0;
      saidOld[k] = 0;
      continue;
    }
    if (firstHeard[k] == 0) {
      firstHeard[k] = now;
    }
    if (s_versionAt[k] != 0 && now - s_versionAt[k] < 5000) {
      other |= s_versionOther[k];
    } else if (now - firstHeard[k] > 5000) {
      other |= VERSION_BUILD;
      if (!saidOld[k]) {
        saidOld[k] = 1;
        fprintf(stderr, "link: cabinet %d says nothing of its build: an older one\n", k + 1);
      }
    }
  }
  return other;
}

/* An announcement, or the version datagram after it, to every place one
 * goes: the broadcast address and this PC, at each cabinet's port, and the
 * cabinets named by hand or by the room. */
static void announce_send(const uint8_t* msg, int size) {
  static const uint32_t targets[2] = {INADDR_BROADCAST, INADDR_LOOPBACK};
  for (int t = 0; t < 2; t++) {
    for (int k = 0; k <= MAX_CABINETS; k++) { /* the last one is the port everybody listens on */
      struct sockaddr_in to;
      if (k == s_announceIndex || (k == MAX_CABINETS && t == 1)) {
        continue;
      }
      memset(&to, 0, sizeof(to));
      to.sin_family = AF_INET;
      to.sin_addr.s_addr = htonl(targets[t]);
      to.sin_port = htons((uint16_t)(s_base + 64 + k));
      sendto(s_announce, (const char*)msg, size, 0, (struct sockaddr*)&to, sizeof(to));
    }
  }
  for (int k = 0; k < MAX_CABINETS; k++) { /* the ones named by hand may be out of reach of a broadcast */
    if (s_peer[k].fixed && k != s_announceIndex) {
      struct sockaddr_in to;
      memset(&to, 0, sizeof(to));
      to.sin_family = AF_INET;
      to.sin_addr = s_peer[k].host;
      to.sin_port = s_peer[k].port;
      if (!mkgp2pc_meet_send((uintptr_t)s_announce, msg, size, &to)) {
        sendto(s_announce, (const char*)msg, size, 0, (struct sockaddr*)&to, sizeof(to));
      }
    }
  }
}

/* "MKGP2PC0" and the game address: this copy gives its cabinet number up (its
 * link goes to sleep at the title). The others heard the number in the last
 * 3 s and would count it as taken that long. When the numbers change hands
 * between two games, the copy that comes back first with another number then
 * stood for two, and with four copies the last one to come found all four
 * taken and played alone (docs/port/soak.md "Numbers that change hands").
 * Sent twice; a build that does not know it drops it. */
static void goodbye_send(void) {
  uint8_t msg[ANNOUNCE_SIZE];
  if (s_announceIndex < 0) {
    return;
  }
  memcpy(msg, "MKGP2PC0", 8);
  memcpy(msg + 8, s_address, 4);
  announce_send(msg, sizeof(msg));
  announce_send(msg, sizeof(msg));
}

static void goodbye_input(const uint8_t* msg) {
  int index = cabinet_index(msg + 8);
  if (index >= 0 && (index != s_announceIndex || s_announce == NO_SOCKET) && s_heard[index] != 0) {
    s_heard[index] = 0;
    s_settingsOf[index] = 0; /* the next one there says its own */
    TRACE("cabinet %d gave its number up", index + 1);
  }
}

static void announce_tick(uint64_t now) {
  uint8_t msg[ANNOUNCE_SIZE];
  observe_open();
  wire_input(s_observe, now);
  mkgp2pc_meet_tick((uintptr_t)s_announce, s_announce != NO_SOCKET ? s_announceIndex : -1, now);
  wire_input(s_claim, now); /* copies on this PC announce to the port claimed as well */
  if (s_announce == NO_SOCKET) {
    if (now >= s_probeAt) {
      local_probe(now);
    }
    return;
  }
  wire_input(s_announce, now);
  if (s_announced == 0 || now - s_announced >= 1000) {
    uint8_t version[VERSION_SIZE];
    s_announced = now;
    memcpy(msg, "MKGP2PC1", 8);
    memcpy(msg + 8, s_address, 4);
    announce_send(msg, sizeof(msg));
    version_build(version);
    announce_send(version, sizeof(version));
    settings_build(version);
    announce_send(version, SETTINGS_SIZE);
  }
}

/* ---- sockets --------------------------------------------------------------- */

static Sock* sock(uint32_t s) {
  if (s >= MAX_SOCKETS || s_sock[s].kind == FREE) {
    return NULL;
  }
  return &s_sock[s];
}

/* Numbers are handed out in turn, not lowest first: a number that was closed
 * (or lost when the link was switched off) is not given to the next socket
 * while some object of the game may still hold it and use it once more. */
static int new_sock(Kind kind) {
  static int last;
  for (int n = 1; n < MAX_SOCKETS; n++) { /* 0 stays free: the game uses slot 0 for calls without a socket */
    int i = (last + n - 1) % (MAX_SOCKETS - 1) + 1;
    if (s_sock[i].kind == FREE) {
      Sock* k = &s_sock[i];
      last = i;
      memset(k, 0, sizeof(*k));
      k->kind = kind;
      k->chan = -1;
      k->timeout[0] = k->timeout[1] = k->timeout[2] = 6000;
      return i;
    }
  }
  return -1;
}

static void release(Sock* k) {
  uint64_t now = now_ms();
  if (k->chan >= 0) {
    chan_close(&s_chan[k->chan], now);
  }
  if (k->kind == LISTENING) {
    k->kind = FREE;
    if (!listening_on(k->port)) { /* callers nobody will answer any more */
      for (int i = 0; i < MAX_CHANS; i++) {
        if (s_chan[i].state == CH_INCOMING && s_chan[i].gamePort == k->port) {
          chan_close(&s_chan[i], now);
        }
      }
    }
  }
  k->kind = FREE;
}

/* Game socket address: u8 length, u8 family, u16 port, 4 address bytes. The
 * game stores the port as a number, so it is in host order here. */
static void read_address(uint32_t at, uint8_t* address, uint16_t* port) {
  uint8_t raw[8];
  mkgp2pc_mediaboard_load(at, raw, sizeof(raw));
  memcpy(port, raw + 2, 2);
  memcpy(address, raw + 4, 4);
}

static int32_t fail(Sock* k, int error) {
  if (k != NULL) {
    k->error = error;
  }
  return -1;
}

/* ---- the camera ----------------------------------------------------------------
 *
 * The cabinet's camera is a web server at 192.168.29.(103 + cabinet), port
 * 80. The game connects, sends "GET /img.jpg HTTP/1.0" and an empty line,
 * reads until the camera closes, and starts over for the next picture
 * (NamCam_PollImage in src/game/NamCam.cpp). With a picture source set
 * (MKGP2PC_CAMERA, port/platform/camera/camera.c) a connection to such an
 * address is answered here, without any host socket: the connect succeeds at
 * once, the request is counted until its empty line, and the answer becomes
 * readable when the source has a picture.
 *
 * The camera must also work while the cabinet link is off, when every
 * other socket command fails as it always did. Which socket() call is the
 * camera's cannot be seen from the command, so the game's own state is
 * looked at: its camera code makes its socket in step 1 of its connection
 * state. A socket made that way is good for the camera only. */
static int camera_address(const uint8_t* a, uint16_t port) {
  return port == 80 && a[0] == 192 && a[1] == 168 && a[2] == 29 && a[3] >= 104 && a[3] < 104 + MAX_CABINETS;
}

extern uint8_t* g_namCam; /* the game's camera work area: 0x80000 bytes of picture, then the connection */

static int camera_about_to_connect(void) {
  return g_namCam != NULL && g_namCam[0x80010] == 1;
}

static int camera_sockets(void) {
  for (int i = 0; i < MAX_SOCKETS; i++) {
    if (s_sock[i].kind != FREE && (s_sock[i].forCamera || s_sock[i].kind == CAMERA)) {
      return 1;
    }
  }
  return 0;
}

static int camera_readable(Sock* k) {
  const uint8_t* data;
  uint32_t size;
  return k->camAnswering && mkgp2pc_camera_reply(&data, &size);
}

static int32_t camera_send(Sock* k, uint32_t at, uint32_t length) {
  uint8_t data[64];
  if (length > sizeof(data)) {
    length = sizeof(data);
  }
  mkgp2pc_mediaboard_load(at, data, length);
  for (uint32_t i = 0; i < length && !k->camAnswering; i++) {
    memmove(k->camTail, k->camTail + 1, 3);
    k->camTail[3] = data[i];
    k->camAsked++;
    if (memcmp(k->camTail, "\r\n\r\n", 4) == 0) {
      k->camAnswering = 1;
      k->camSent = 0;
      mkgp2pc_camera_request();
    }
  }
  return (int32_t)length;
}

static int32_t camera_recv(Sock* k, uint32_t at, uint32_t length) {
  const uint8_t* data;
  uint32_t size;
  if (!k->camAnswering || !mkgp2pc_camera_reply(&data, &size)) {
    return fail(k, E_WOULDBLOCK);
  }
  if (length > size - k->camSent) {
    length = size - k->camSent; /* 0 at the end: the camera has closed */
  }
  mkgp2pc_mediaboard_store(at, data + k->camSent, length);
  k->camSent += length;
  return (int32_t)length;
}

static int32_t do_bind(Sock* k, uint32_t at) {
  uint8_t address[4];
  uint16_t port;
  read_address(at, address, &port);
  if (k->kind != FRESH) {
    return fail(k, E_INVAL);
  }
  k->port = port;
  TRACE("bind game port %u", port);
  return 0;
}

static void do_connect(Sock* k, uint64_t now) {
  int index = cabinet_index(k->target);
  if (camera_address(k->target, k->targetPort) && mkgp2pc_camera_enabled()) {
    k->kind = CAMERA;
    k->chan = -1;
    k->camAsked = k->camSent = 0;
    k->camAnswering = 0;
    memset(k->camTail, 0, sizeof(k->camTail));
    return;
  }
  k->kind = CONNECTING;
  k->since = now;
  k->chan = -1;
  /* Any other address (the camera without a picture source) is one nobody answers at. */
  if (index >= 0 && index != s_announceIndex && s_announce != NO_SOCKET) {
    Chan* c;
    if (s_nextId == 0) {
      s_nextId = (uint16_t)(((uint32_t)now * 2654435761u) >> 16);
    }
    c = chan_new(index, 1, s_nextId++, k->targetPort, CH_OPENING, now);
    if (c != NULL) {
      c->owned = 1;
      k->chan = (int)(c - s_chan);
    }
  }
}

/* 1 connected, 0 not yet, -1 failed (k->error set) */
static int connect_poll(Sock* k, uint64_t now) {
  Chan* c = k->chan >= 0 ? &s_chan[k->chan] : NULL;
  if (c != NULL && c->state == CH_OPEN) {
    k->kind = CONNECTED;
    return 1;
  }
  if (c != NULL && c->state == CH_DEAD) {
    chan_free(c);
    k->chan = -1;
    k->error = E_CONNREFUSED;
    return -1;
  }
  if (now - k->since >= k->timeout[2]) {
    if (c != NULL) {
      chan_close(c, now);
      k->chan = -1;
    }
    k->error = E_TIMEDOUT;
    return -1;
  }
  return 0;
}

/* A connection waiting to be accepted on this listener: its index, or -1. */
static int accept_poll(Sock* k) {
  for (int i = 0; i < MAX_CHANS; i++) {
    if (s_chan[i].state == CH_INCOMING && s_chan[i].gamePort == k->port) {
      return i;
    }
  }
  return -1;
}

static int32_t accept_finish(Sock* k, int chan, uint32_t addressAt, uint32_t lengthAt) {
  Chan* c = &s_chan[chan];
  int s = new_sock(CONNECTED);
  if (s < 0) {
    chan_close(c, now_ms());
    return fail(k, E_NFILE);
  }
  s_sock[s].chan = chan;
  c->state = CH_OPEN;
  c->owned = 1;
  if (addressAt != 0) {
    uint8_t raw[16];
    uint8_t length[4] = {0, 0, 0, 16}; /* the game reads the length byte-swapped (acsocket.c) */
    memset(raw, 0, sizeof(raw));
    raw[0] = 16;
    raw[1] = 2;
    memcpy(raw + 2, &k->port, 2);
    raw[4] = 192, raw[5] = 168, raw[6] = 29, raw[7] = (uint8_t)(150 + c->peer);
    mkgp2pc_mediaboard_store(addressAt, raw, sizeof(raw));
    if (lengthAt != 0) {
      mkgp2pc_mediaboard_store(lengthAt, length, sizeof(length));
    }
  }
  TRACE("accept on %d: socket %d from cabinet %d", (int)(k - s_sock), s, c->peer + 1);
  return s;
}

/* The game's descriptor sets: 8 words, each stored byte-swapped
 * (src/game/PcbConn.cpp). */
static uint32_t swap32(uint32_t v) { return (v << 24) | ((v << 8) & 0xFF0000) | ((v >> 8) & 0xFF00) | (v >> 24); }

static int chan_readable(const Chan* c) {
  return c->rxNext != c->rxRead || c->state == CH_DEAD || (c->ended && c->rxRead == c->endAt);
}

static int chan_writable(const Chan* c) { return c->state == CH_DEAD || c->end - c->una < RING / 2; }

static int select_set(uint32_t at, uint32_t count, int forWrite) {
  uint32_t set[8];
  int n = 0;
  if (at == 0) {
    return 0;
  }
  mkgp2pc_mediaboard_load(at, (uint8_t*)set, sizeof(set));
  for (uint32_t s = 0; s < 256; s++) {
    uint32_t bit = swap32(1u << (s & 31));
    if (set[s >> 5] & bit) {
      Sock* k = s < count ? sock(s) : NULL;
      int on = 0;
      if (k != NULL && k->kind == CONNECTED) {
        on = forWrite ? chan_writable(&s_chan[k->chan]) : chan_readable(&s_chan[k->chan]);
      } else if (k != NULL && k->kind == CAMERA) {
        on = forWrite || camera_readable(k);
      } else if (k != NULL && k->kind == LISTENING && !forWrite) {
        on = accept_poll(k) >= 0;
      }
      if (on) {
        n++;
      } else {
        set[s >> 5] &= ~bit;
      }
    }
  }
  mkgp2pc_mediaboard_store(at, (const uint8_t*)set, sizeof(set));
  return n;
}

static int32_t do_send(Sock* k, uint32_t at, uint32_t length) {
  static uint8_t data[0x80000];
  Chan* c;
  uint32_t room;
  if (k->kind == CAMERA) {
    return camera_send(k, at, length);
  }
  if (k->kind != CONNECTED || s_chan[k->chan].state != CH_OPEN) {
    return fail(k, E_NOTCONN);
  }
  if (length > sizeof(data)) {
    return fail(k, E_INVAL);
  }
  c = &s_chan[k->chan];
  room = RING - (c->end - c->una);
  if (room == 0 && length > 0) {
    return fail(k, E_WOULDBLOCK); /* the other side has stopped confirming */
  }
  if (length > room) {
    length = room;
  }
  mkgp2pc_mediaboard_load(at, data, length);
  for (uint32_t i = 0; i < length; i++) {
    c->tx[(c->end + i) & (RING - 1)] = data[i];
  }
  c->end += length;
  s_sent += length;
  flush(c, now_ms());
  return (int32_t)length;
}

static int32_t do_recv(Sock* k, uint32_t at, uint32_t length) {
  static uint8_t data[0x80000];
  Chan* c;
  uint32_t have;
  if (k->kind == CAMERA) {
    return camera_recv(k, at, length);
  }
  if (k->kind != CONNECTED) {
    return fail(k, E_NOTCONN);
  }
  c = &s_chan[k->chan];
  have = c->rxNext - c->rxRead;
  if (have == 0) {
    if (c->state == CH_DEAD || (c->ended && c->rxRead == c->endAt)) {
      return 0; /* closed by the other side */
    }
    return fail(k, E_WOULDBLOCK);
  }
  if (length > sizeof(data)) {
    length = sizeof(data);
  }
  if (length > have) {
    length = have;
  }
  for (uint32_t i = 0; i < length; i++) {
    data[i] = c->rx[(c->rxRead + i) & (RING - 1)];
  }
  c->rxRead += length;
  s_received += length;
  mkgp2pc_mediaboard_store(at, data, length);
  return (int32_t)length;
}

/* ---- commands --------------------------------------------------------------- */

/* Commands by the value amsock.c stores in the packet. */
enum {
  CMD_ACCEPT = 0x104,
  CMD_BIND = 0x204,
  CMD_CLOSE = 0x304,
  CMD_CONNECT = 0x404,
  CMD_INET_ADDR = 0x604,
  CMD_LISTEN = 0x804,
  CMD_RECV = 0x904,
  CMD_SEND = 0xA04,
  CMD_SOCKET = 0xB04,
  CMD_SELECT = 0xC04,
  CMD_SET_TIMEOUTS = 0x1004,
  CMD_GET_LAST_ERROR = 0x1104,
  CMD_MODIFY_MY_IP = 0x1504,
};

static int parse_ip(uint32_t at, uint32_t length, uint8_t* out) {
  char text[0x41];
  unsigned a, b, c, d;
  if (length > 0x40) {
    length = 0x40;
  }
  mkgp2pc_mediaboard_load(at, (uint8_t*)text, length);
  text[length] = 0;
  if (sscanf(text, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) {
    return 0;
  }
  out[0] = (uint8_t)a, out[1] = (uint8_t)b, out[2] = (uint8_t)c, out[3] = (uint8_t)d;
  return 1;
}

int mkgp2pc_netlink_command(uint16_t command, const uint32_t* arg, uint32_t* result) {
  Sock* k;
  int32_t r = -1;
  uint64_t now;
  int linked;
  switch (command) {
  case CMD_ACCEPT: case CMD_BIND: case CMD_CLOSE: case CMD_CONNECT: case CMD_INET_ADDR: case CMD_LISTEN:
  case CMD_RECV: case CMD_SEND: case CMD_SOCKET: case CMD_SELECT: case CMD_SET_TIMEOUTS:
  case CMD_GET_LAST_ERROR: case CMD_MODIFY_MY_IP:
    break;
  default:
    return MKGP2PC_NETLINK_UNKNOWN;
  }
  k = sock(arg[0]);
  linked = enabled();
  if (!linked) {
    /* Only the camera's connection gets through (see "the camera"). */
    if (!mkgp2pc_camera_enabled()) {
      return MKGP2PC_NETLINK_UNKNOWN;
    }
    if (command == CMD_INET_ADDR) {
      /* the camera's address is worked out when its code starts */
    } else if (command == CMD_SOCKET) {
      if (!camera_about_to_connect()) {
        return MKGP2PC_NETLINK_UNKNOWN;
      }
    } else if (command == CMD_SELECT) {
      if (!camera_sockets()) {
        return MKGP2PC_NETLINK_UNKNOWN;
      }
    } else if (command == CMD_MODIFY_MY_IP || k == NULL || !(k->forCamera || k->kind == CAMERA)) {
      return MKGP2PC_NETLINK_UNKNOWN;
    }
  }
  now = now_ms();
  if (linked && (command == CMD_SELECT || command == CMD_SEND || command == CMD_RECV)) {
    mkgp2pc_netlink_pump(); /* what has arrived since the retrace */
  }
  if (s_trace > 1 && command != CMD_SELECT && command != CMD_SEND && command != CMD_RECV) {
    TRACE("%8llu command %04x %x %x %x %x", (unsigned long long)now, command, arg[0], arg[1], arg[2], arg[3]);
  }
  switch (command) {
  case CMD_MODIFY_MY_IP:
    if (!parse_ip(arg[0], arg[1], s_address)) {
      break;
    }
    fprintf(stderr, "link: this is %u.%u.%u.%u (cabinet %d)\n", s_address[0], s_address[1], s_address[2], s_address[3],
            cabinet_index(s_address) + 1);
    announce_open();
    r = 0;
    break;
  case CMD_INET_ADDR: {
    uint8_t a[4];
    if (!parse_ip(arg[0], arg[1], a)) {
      memset(a, 0xFF, 4);
    }
    memcpy(result, a, 4); /* address bytes as they are: the game does not swap this answer */
    return MKGP2PC_NETLINK_DONE;
  }
  case CMD_SOCKET:
    r = new_sock(FRESH);
    if (r >= 0 && !linked) {
      s_sock[r].forCamera = 1;
    }
    break;
  case CMD_SET_TIMEOUTS:
    if (k != NULL) {
      k->timeout[0] = arg[1], k->timeout[1] = arg[2], k->timeout[2] = arg[3];
      r = 0;
    }
    break;
  case CMD_GET_LAST_ERROR:
    r = k != NULL ? k->error : E_BADF;
    break;
  case CMD_CLOSE:
    if (k != NULL) {
      TRACE("close %u", arg[0]);
      release(k);
      r = 0;
    }
    break;
  case CMD_BIND:
    if (k != NULL && k->forCamera) {
      fail(k, E_NETDOWN); /* the link is off */
      break;
    }
    r = k != NULL ? do_bind(k, arg[1]) : -1;
    break;
  case CMD_LISTEN:
    if (k != NULL && k->kind == FRESH && !k->forCamera) {
      k->kind = LISTENING;
      r = 0;
    } else {
      fail(k, E_INVAL);
    }
    break;
  case CMD_SELECT: {
    /* The time limit (arg[4]) is not waited for: the game passes zero. */
    r = select_set(arg[1], arg[0], 0) + select_set(arg[2], arg[0], 1);
    if (arg[3] != 0) {
      uint8_t none[0x20] = {0};
      mkgp2pc_mediaboard_store(arg[3], none, sizeof(none));
    }
    break;
  }
  case CMD_SEND:
    r = k != NULL ? do_send(k, arg[1], arg[2]) : -1;
    break;
  case CMD_RECV:
    r = k != NULL ? do_recv(k, arg[1], arg[2]) : -1;
    break;
  case CMD_CONNECT:
    if (k == NULL || k->kind != FRESH) {
      fail(k, E_INVAL);
      break;
    }
    read_address(arg[1], k->target, &k->targetPort);
    if (k->forCamera && !camera_address(k->target, k->targetPort)) {
      fail(k, E_NETDOWN); /* the link is off */
      break;
    }
    do_connect(k, now);
    TRACE("connect %u to %u.%u.%u.%u:%u", arg[0], k->target[0], k->target[1], k->target[2], k->target[3], k->targetPort);
    return MKGP2PC_NETLINK_LATER;
  case CMD_ACCEPT:
    if (k == NULL || k->kind != LISTENING) {
      fail(k, E_INVAL);
      break;
    }
    k->since = now;
    return MKGP2PC_NETLINK_LATER;
  }
  *result = swap32((uint32_t)r);
  return MKGP2PC_NETLINK_DONE;
}

/* A command that answered MKGP2PC_NETLINK_LATER: has it finished? */
int mkgp2pc_netlink_poll(uint16_t command, const uint32_t* arg, uint32_t* result) {
  Sock* k = sock(arg[0]);
  uint64_t now = now_ms();
  int32_t r = -1;
  if (k == NULL) {
    *result = swap32((uint32_t)-1);
    return MKGP2PC_NETLINK_DONE;
  }
  if (command == CMD_CONNECT) {
    int state = k->kind == CAMERA ? 1 : k->kind == CONNECTING ? connect_poll(k, now) : -1;
    if (state == 0) {
      return MKGP2PC_NETLINK_LATER;
    }
    r = state > 0 ? 0 : -1;
    TRACE("connect %u: %s", arg[0], state > 0 ? "connected" : k->error == E_TIMEDOUT ? "nobody there" : "refused");
    if (state < 0) {
      k->kind = FRESH; /* the game closes it */
      k->chan = -1;
    }
  } else {
    int g = k->kind == LISTENING ? accept_poll(k) : -1;
    if (g >= 0) {
      r = accept_finish(k, g, arg[1], arg[2]);
    } else if (k->kind == LISTENING && now - k->since < k->timeout[1]) {
      return MKGP2PC_NETLINK_LATER;
    } else {
      k->error = E_TIMEDOUT;
    }
  }
  *result = swap32((uint32_t)r);
  return MKGP2PC_NETLINK_DONE;
}

/* ---- pace of a linked race ----------------------------------------------------
 *
 * Every client tells the host with each input how many of the host's frames
 * it holds unplayed ("queued"). The arcade program's host waits a retrace,
 * up to four per frame, whenever any client reports two or more
 * (src/game/clGameBattle.cpp). Between cabinets on one cable that count
 * only grows when a client is slower than the host. Over a longer way it
 * also jumps every time datagrams arrive bunched (jitter, a loss made up by
 * the next datagram), and the host's waiting then slows the race for
 * everybody while the count it reacts to is gone again.
 *
 * So the host asks here (port/patches/src/game/clGameBattle.cpp.patch).
 * A count only tells that the client is behind when it has stayed up without
 * a break: at 2 or more for two seconds, 3 for two thirds of a second, 4 for
 * a quarter, 6 for four frames. Then the host waits one retrace and the
 * counting starts again. What a client holds in between is its reserve
 * against late frames: it grows by itself when the client runs dry (the
 * client then waits for two frames, as on the cabinet) and shrinks through
 * this rule when it is more than the connection needs.
 *
 * Frames that come in a bunch (the count jumps by 3 or more, to 6 or more)
 * make the host wait at most once in 30 frames until the count is down to
 * 5. Over a long way a few datagrams lost in a row hold a client still for a
 * round trip; then 20 frames and more come at once, and the host waited a
 * retrace for each of them in a row: the race of everybody went at 0.75 for
 * a second and more, two or three times a race (300 ms, 5 % lost, four
 * cabinets; census.md 138). Now those frames are worked off at 0.97 over a
 * few seconds. A count that climbs step by step to 6 is a slower client
 * (a PC that makes 50, 40 or 30 frames a second): then the host waits at
 * every ask while it is 6 or more, up to four retraces a frame as the
 * arcade program allows. Before, after each wait the count had to stay up
 * for four frames again, so at most one wait in five: a client at 40 fell
 * further behind all race and the race did not end (census.md 144).
 *
 * MKGP2PC_LINK_PACE=0: the arcade program's rule. While this copy runs at
 * full speed another one holds (below). */
static uint64_t s_holds;
int mkgp2pc_link_host_rule(void);

int mkgp2pc_link_backlog(int kart, int queued) {
  static const int level[4] = {2, 3, 4, 6}, frames[4] = {120, 40, 15, 4};
  static int run[MAX_CABINETS][4];
  static int last[MAX_CABINETS], bunch[MAX_CABINETS]; /* the count before; the one a bunch came at */
  static unsigned heldAt[MAX_CABINETS], asked[MAX_CABINETS]; /* the last wait, counted in calls */
  static int pace = -1;
  int behind = 0;
  if (pace < 0) {
    const char* e = getenv("MKGP2PC_LINK_PACE");
    pace = e == NULL || e[0] != '0';
  }
  if (mkgp2pc_link_host_rule() && kart >= 0 && kart < MAX_CABINETS) { /* full speed, below */
    if (queued >= 3) {
      s_holds++;
      return queued;
    }
    return 0;
  }
  if (!pace || kart < 0 || kart >= MAX_CABINETS) {
    if (queued >= 2) {
      s_holds++;
    }
    return queued;
  }
  const unsigned frame = ++asked[kart]; /* once a retrace, the host's waits included */
  if (queued >= 6 && queued >= last[kart] + 3) {
    bunch[kart] = queued; /* many frames at once: they came late, the client is not slow */
  } else if (bunch[kart] > 0 && (queued <= 5 || queued > bunch[kart] + 4)) {
    bunch[kart] = 0; /* worked off, or it grows on: a slower client after all */
  }
  last[kart] = queued;
  for (int t = 0; t < 4; t++) {
    if (queued < level[t]) {
      run[kart][t] = 0;
    } else if (++run[kart][t] >= frames[t]) {
      behind = 1;
    }
  }
  if (!behind) {
    return 0;
  }
  if (bunch[kart] > 0) {
    memset(run[kart], 0, sizeof(run[kart]));
    if (frame - heldAt[kart] < 30) {
      return 0; /* a bunch: spread the waits (above) */
    }
  } else if (queued >= 6) {
    run[kart][0] = run[kart][1] = run[kart][2] = 0; /* far behind: wait at every ask */
  } else {
    memset(run[kart], 0, sizeof(run[kart]));
  }
  heldAt[kart] = frame;
  s_holds++;
  return queued;
}

/* ---- full speed (F10/Tab) in a linked race -----------------------------------------
 *
 * The arcade program counts on cabinets that all make 60 frames a second.
 * A copy at full speed makes as many as the machine can, and two things
 * then went wrong (docs/port/cabinet_link.md "Full speed in a linked game"):
 *
 * - A host at full speed waited for a client that is behind with a retrace
 *   each time, and a retrace takes no time at full speed; the rule above
 *   also lets a client hold several frames for a while. The host ran at
 *   twice to six times the client's pace. The client, which drives its own
 *   kart once per frame of its own (the own kart, below), moved it at half
 *   the race's pace or less and never reached the goal; the host's frames
 *   piled up in it. At full speed the host now waits whenever a client
 *   holds three or more of its frames (two would let a client at 60 run dry
 *   now and then: 0.92 to 0.97 of the race's pace, against 1.00), and a wait
 *   lasts at least 8 ms, half a cabinet's retrace; up to four a frame, as
 *   the arcade program has it. So the race goes at the pace of its slowest
 *   cabinet.
 * - A client at full speed plays the newest frame of the host again when no
 *   newer one has come (the arcade program's rule against a late frame), once
 *   per retrace of its own. Every such step moved its own kart once more: it
 *   went round the course in 7 s. At full speed a client now waits for the
 *   next frame of the host instead, one frame later than it would.
 *
 * With the frame limit on nothing changes. Full speed itself is not capped:
 * when every cabinet runs at full speed the race goes as fast as the
 * slowest of them. */
/* Kept in the link journal: a playback of a dump runs as fast as it can,
 * but the game must take the recorded run's turns. */
int mkgp2pc_link_host_rule(void) { return (int)mkgp2pc_journal_answer('F', mkgp2pc_journal_playing() ? 0 : (uint64_t)(mkgp2pc_full_speed != 0)); }

/* The host's wait, after the retrace the game waited for itself from `from`
 * (mkgp2pc_netlink_ms; port/platform does not call into the graphics build). */
void mkgp2pc_link_host_wait(unsigned from) {
  while (mkgp2pc_full_speed && !mkgp2pc_journal_playing() && (unsigned)now_ms() - from < 8) {
#ifdef _WIN32
    SwitchToThread(); /* Sleep(1) can take 15.6 ms there */
#else
    struct timespec ms = {0, 1000000};
    nanosleep(&ms, NULL);
#endif
  }
}

/* The client, before its step: 1 to wait for the host's frames. `pending`
 * counts them from the one this step plays, the newest included.
 *
 * With only the newest there (pending 1) the arcade program plays it
 * again, and so did a client that drives its own kart (below) at the usual
 * speed too: each such step moved its own kart once more while the race
 * stood. It stood on every client at each of the host's waits, and on a
 * client at 60 frames a second with a host that makes fewer all the time:
 * with the host at 40, the clients' karts went round the course in two
 * thirds of the race's time and the host's kart did not reach the goal
 * before the race ended; with a client at 50, the host waited ten times a
 * second and the other clients' karts gained as much (census.md 144). Such a
 * client now waits for the next frame of the host, as at full speed. It
 * sees the host's frames one frame later; its own kart still answers at
 * once. MKGP2PC_LINK_REPLAY=1: as before. */
static int s_driving; /* client: this cabinet's kart is driven here (the own kart, below) */
static int waits_for_next(void) {
  static int replay = -1;
  if (replay < 0) {
    const char* e = getenv("MKGP2PC_LINK_REPLAY");
    replay = e != NULL && e[0] == '1';
  }
  return s_driving && !replay && !mkgp2pc_link_host_rule();
}
int mkgp2pc_link_client_wait(int pending) { return pending == 0 || ((mkgp2pc_link_host_rule() || waits_for_next()) && pending < 2); }

/* The client's count of the host's frames for the host's rule (pace, above):
 * a client that waits for the next frame holds one frame more than one that
 * plays the newest again, and counting that one made the host wait for it
 * (300 ms, 60 ms jitter: the race at 0.97). The full speed rule counts from
 * 3 as before. PCBCheck.cpp.patch, PCBComm_BuildBroadcastSlot. */
int mkgp2pc_link_queued(int count) {
  return count > 0 && waits_for_next() ? count - 1 : count;
}

/* ---- the own kart ---------------------------------------------------------------
 *
 * In the arcade program only the host moves karts on its own account: a
 * client's pedals and wheel go to the host, the host steps that kart, and
 * the client sees the result when the frame comes back, which is two ways
 * and the client's reserve of frames later (measured: 80 ms on one machine,
 * 230 ms at 50 ms one way). The host's own player waits one frame.
 *
 * Here every cabinet steps its own kart with the input of the very frame,
 * as the host does, and the kart's position goes the other way: with every
 * input sample a client reports where its kart is, and the host puts its
 * copy of that kart there before stepping it with that sample, exactly as
 * the clients have always done with the positions in the host's frame. The
 * host goes on sending every kart's position to everybody, so the other
 * clients need not know. Buttons (items) still take the long way: the host
 * says which item a kart holds, and using one before the host knows would
 * give it back for a moment.
 *
 * The 18 bytes of the input sample between the buttons and "queued" are
 * unused on the way to the host (src/game/PCBCheck.cpp, PCBComm_BuildBroadcastSlot) and
 * are copied by the host as they come:
 *   +0x10  3 floats: the kart's position after its last step
 *   +0x1C  float: the value the host sends at +0x1C of a kart's entry
 *   +0x20  u8: 0x5A "this cabinet can drive its kart", 0xA5 "and does"
 *   +0x21  u8: counts the samples, so that the host places a kart once
 * The host answers in the kart's entry of its frame, byte +0x23 (unused,
 * passed through from the sample): 0xA5 "positions are taken". A client
 * drives its kart only while it sees that, so a host or a client without
 * this (MKGP2PC_LINK_OWNKART=0, an older build) leaves the race as it was.
 *
 * The part of the course (2026-12-22). Courses that carry the karts from
 * one part to another (the rainbow road's two jumps) keep, per kart, which
 * part it is on: a number that the kart's own step turns over each time it
 * finds the kart inside a jump's zone (ProcessWarp__11clCarObjectFv,
 * ToggleLapSegment__10KartDriverFi), and from whose changes the ranking takes the
 * kart's path node behind the jump (UpdateAll__11PathManagerFv). That only works
 * for a cabinet that steps the kart through the zone exactly once. The host
 * no longer does for a kart that is put where its client says: the place
 * after the jump can arrive without the host's copy ever having been in the
 * zone (number not turned: the ranking stays at the node before the jump
 * for the rest of the race, the kart's laps are never counted and its
 * cabinet gets no goal), or the copy runs into the zone a frame before the
 * client's kart and is put back in front of it (turned twice). So the
 * client says the number itself, and the host sets its copy's number from
 * that after every step instead of trusting its own count:
 *   +0x23  u8: 0xB0 + the number (0 or 1); anything else: not said (an
 *          older build), the host's own count stands as before
 * (first of the five unused bytes after "queued", `tail` in
 * PCBCheck.cpp; the host overwrites it with its answer, above).
 *
 * Called from port/patches/src/game/clGameBattle.cpp.patch. */
extern int g_syncTarget;
extern unsigned char g_pcbBroadcastSlot[];

enum { KART_CAN = 0x5A, KART_DOES = 0xA5, KART_PART = 0xB0 };
enum { START_TURN = 50, START_SETTLE = 1000, START_MOST = 500 }; /* ms */
static int s_ownKart = -1;
static uint8_t s_sample;         /* client: number of the last sample */
static int s_placedSample[MAX_CABINETS]; /* host: last sample placed, -1 none */
static int s_part[MAX_CABINETS];         /* host: the part of the course the client's kart is on, -1 not said */
static uint64_t s_placed;
static double s_offSum, s_offMax; /* host: how far its copy was from the reported place, before placing */
static double s_way;              /* host: how far the reported places moved */
static float s_placedAt[MAX_CABINETS][3];

/* MKGP2PC_LINK_PROBE: from a change of this cabinet's pedals or wheel to the
 * step of its kart that uses it. */
static float s_probeLocal[3];
static uint64_t s_probeChanged, s_probeSum;
static int s_probeWaiting, s_probeCount, s_probeWorst;
/* The same for a button being pressed (an item): buttons always go through
 * the host's frame, also for a kart driven here. */
static uint32_t s_probeButtons, s_probePressed;
static uint64_t s_probePressedAt, s_probeButtonSum;
static int s_probeButtonCount, s_probeButtonWorst;

static void probe_used(const void* used, uint64_t now) {
  if (s_probeWaiting && memcmp(s_probeLocal, used, sizeof(s_probeLocal)) == 0) {
    int ms = (int)(now - s_probeChanged);
    s_probeWaiting = 0;
    s_probeSum += (uint64_t)ms;
    s_probeCount++;
    if (ms > s_probeWorst) {
      s_probeWorst = ms;
    }
  }
}

/* The start (see mkgp2pc_link_start_due). */
static int s_trip[MAX_CABINETS]; /* host: ms from the start signal leaving to that client's first move arriving; -1 unknown */
static int s_startArmed;         /* the signal has been seen and s_startAt set */
static uint64_t s_startAt, s_startFirst;
static int s_startMoved[MAX_CABINETS];
static float s_startPlace[MAX_CABINETS][3];

/* Round trip to a cabinet in ms, as the connections with it measure it; -1 unknown. */
static int round_trip(int peer) {
  int best = -1;
  for (int i = 0; i < MAX_CHANS; i++) {
    const Chan* c = &s_chan[i];
    if (c->state == CH_OPEN && c->peer == peer && c->rtt >= 0 && (best < 0 || c->rtt < best)) {
      best = c->rtt;
    }
  }
  return best;
}

/* Host, trace: when each kart first leaves its place after the start signal. */
static void start_watch(int kart, const float* at) {
  if (!s_trace || !s_startArmed || s_startMoved[kart]) {
    return;
  }
  if (s_startMoved[kart] == 0 && s_startPlace[kart][0] == 0 && s_startPlace[kart][1] == 0 && s_startPlace[kart][2] == 0) {
    memcpy(s_startPlace[kart], at, sizeof(s_startPlace[kart]));
    return;
  }
  if (fabs((double)(at[0] - s_startPlace[kart][0])) + fabs((double)(at[2] - s_startPlace[kart][2])) > 0.5) {
    s_startMoved[kart] = 1;
    TRACE("start: kart %d moves %llu ms after the host let its countdown go", kart + 1,
          (unsigned long long)(now_ms() - s_startAt));
  }
}

static int own_kart(void) {
  if (s_ownKart < 0) {
    const char* e = getenv("MKGP2PC_LINK_OWNKART");
    s_ownKart = e == NULL || e[0] != '0';
    for (int k = 0; k < MAX_CABINETS; k++) {
      s_placedSample[k] = -1;
      s_part[k] = -1;
      s_trip[k] = -1;
    }
  }
  return s_ownKart;
}

static void hits_in(int kart, const uint8_t* b);
static void hits_out(uint8_t* b);
int mkgp2pc_link_gone(int cabinet);

/* For kart `kart` in this frame, before its step. 0: as the arcade program
 * does. 1: this cabinet's kart, driven here: it stays where it is, and the
 * pedals and wheel in `slot` have been replaced by this cabinet's newest.
 * 2: host, the kart of a cabinet that drives it: put it at slot + 0x10. */
int mkgp2pc_link_kart(int kart, int own, int host, char* slot, const float* matrix) {
  uint8_t* b = (uint8_t*)slot;
  if (!own_kart() || slot == NULL || kart < 0 || kart >= MAX_CABINETS) {
    return 0;
  }
  if (mkgp2pc_link_gone(kart)) { /* its cabinet left: the host drives it ("a cabinet that leaves") */
    if (host) {
      b[0x20] = b[0x23] = 0;
      memset(b + 0x26, 0, 2);
    }
    return 0;
  }
  if (host) {
    float at[3];
    double off;
    uint8_t said = b[0x23]; /* a new sample: what the client put there; an old one: this host's answer */
    if (own) {
      start_watch(kart, matrix + 12);
      hits_out(b);
      return 0;
    }
    hits_in(kart, b);
    if (b[0x20] != KART_CAN && b[0x20] != KART_DOES) {
      b[0x23] = 0;
      s_placedSample[kart] = -1;
      s_part[kart] = -1;
      s_trip[kart] = -1;
      return 0;
    }
    b[0x23] = KART_DOES;
    if (b[0x20] != KART_DOES) {
      s_placedSample[kart] = -1;
      s_part[kart] = -1;
      s_trip[kart] = -1;
      return 0;
    }
    if (!s_startArmed) { /* until the start: how long this client has to hold its countdown */
      int trip = (int)(uint32_t)mkgp2pc_journal_answer('R', mkgp2pc_journal_playing() ? 0 : (uint32_t)round_trip(kart)), longest = 0;
      uint16_t hold;
      s_trip[kart] = trip < 0 ? -1 : trip + START_TURN;
      for (int k = 0; k < MAX_CABINETS; k++) {
        if (s_trip[k] > longest) {
          longest = s_trip[k];
        }
      }
      hold = (uint16_t)(s_trip[kart] < 0 ? 0 : longest - s_trip[kart]);
      memcpy(b + 0x26, &hold, 2);
    }
    if (s_placedSample[kart] == b[0x21]) {
      return 1; /* no new sample: the copy runs on by itself */
    }
    s_placedSample[kart] = b[0x21];
    s_part[kart] = (said & 0xFE) == KART_PART ? said & 1 : -1;
    memcpy(at, b + 0x10, sizeof(at));
    start_watch(kart, at);
    off = sqrt((double)(at[0] - matrix[12]) * (at[0] - matrix[12]) + (double)(at[1] - matrix[13]) * (at[1] - matrix[13]) +
               (double)(at[2] - matrix[14]) * (at[2] - matrix[14]));
    s_placed++;
    s_way += sqrt((double)(at[0] - s_placedAt[kart][0]) * (at[0] - s_placedAt[kart][0]) +
                  (double)(at[1] - s_placedAt[kart][1]) * (at[1] - s_placedAt[kart][1]) +
                  (double)(at[2] - s_placedAt[kart][2]) * (at[2] - s_placedAt[kart][2]));
    memcpy(s_placedAt[kart], at, sizeof(at));
    s_offSum += off;
    if (off > s_offMax) {
      s_offMax = off;
    }
    return 2;
  }
  if (!own) {
    hits_in(kart, b);
    return 0;
  }
  s_driving = b[0x23] == KART_DOES;
  if (!s_driving) {
    return 0;
  }
  memcpy(slot, g_pcbBroadcastSlot + 0x2C, 12);
  if (s_probe) {
    probe_used(slot, now_ms());
  }
  return 1;
}

/* Client, after the step of its own kart: where it is now and on which part
 * of the course (0 or 1), for the host. */
void mkgp2pc_link_kart_done(const float* matrix, float value, int part) {
  uint8_t* pad = g_pcbBroadcastSlot + 0x2C + 0x10;
  if (!own_kart()) {
    return;
  }
  memcpy(pad, matrix + 12, 12);
  memcpy(pad + 12, &value, 4);
  pad[0x10] = s_driving ? KART_DOES : KART_CAN;
  pad[0x11] = ++s_sample;
  pad[0x13] = (uint8_t)(KART_PART | (part & 1));
  hits_out(pad - 0x10);
}

/* Host, after the step of kart `kart`: the part of the course its client
 * last said the kart is on, for the host's copy; -1: leave the copy's own
 * (the host's kart, a kart the host drives, a client that does not say). */
int mkgp2pc_link_kart_part(int kart, int host) {
  if (!host || !own_kart() || kart < 0 || kart >= MAX_CABINETS || s_placedSample[kart] < 0) {
    return -1;
  }
  return s_part[kart];
}

/* ---- Hits decided by the kart's cabinet (MKGP2PC_LINK_HITS=owner) -----------
 *
 * On by default since 2027-01-02 (the user's choice); MKGP2PC_LINK_HITS=arcade
 * (or any value but "owner") turns it off, and it acts only when every
 * cabinet of the race has it (hits_all). With every
 * cabinet driving its own kart, each cabinet still finds an item's hit on its
 * own copy of every kart, and the copies of a kart driven elsewhere are a
 * little behind: the cabinets disagree on which items hit which kart
 * (docs/port/cabinet_link.md "Items seen apart"). Here only the cabinet that
 * drives a kart lets items hit it (clCarObject::ApplyIncomingItem, car.cpp's
 * patch, after the game's own refusals: cooldown, damage, guard, shield,
 * which every cabinet still judges itself); it counts the hits its kart took and says the newest in the two
 * bytes at +0x26 of its input sample (the host in its own entry; unused in a
 * race: before the start they carry the countdown hold, see "The start"),
 * and the host passes them on in the kart's entry of its frame:
 *   bit 15     set: this cabinet decides its kart's hits (the hold is < 0x8000)
 *   bits 12-14 how many hits, counting on
 *   bits 9-11  how many items the kart used, counting on (see below)
 *   bits 0-8   the last hit's item id
 * Every other cabinet starts the same item on its copy of the kart for each
 * new hit (mkgp2pc_car_replay_hit, car.cpp's patch); two hits between two
 * samples both take the later one's item. Items that reach a kart driven
 * elsewhere do nothing here. Kinds of the control port's `tally` measure how
 * that looks from here: touched (an item would have hit the kart here and was
 * left to its cabinet; again within HIT_WINDOW: the same touch), replayed (a hit its cabinet said), and of these missed
 * (touched here, no hit said within a second) and unseen (a hit said with no
 * touch here within a second).
 *
 * Item uses (2027-01-02). The game uses a held item when the item button is
 * down and the kart is not hopping (ItemSelect::Update). A client's pedals,
 * and so its hops, act on its kart at once while the button goes the long
 * way through the host's frame, so the host's copy of the kart can be in the
 * air in the frame in which the button acts on it, and the use goes through
 * on one screen and not on the other ("Items used apart" in
 * docs/port/cabinet_link.md). Here the kart's own cabinet takes its button
 * at once, as its pedals (the cabinet's newest sample, not the frame's), and
 * counts the uses that went through (ItemSelect.cpp's patch); every other
 * cabinet leaves the frame's button out for that kart and uses its held item
 * once for each use said, hop or not (the game's other refusals, in
 * clCarObject::UseItem, still stand: a use refused here is tried again in the
 * next steps, for up to USE_WINDOW steps of that kart, three seconds, then
 * dropped; steps, not the wall clock, so that a playback of the journal
 * comes out the same). Whether the kart holds an item still comes from the
 * host (the roulette; see mkgp2pc_link_roulette_ok). Kinds of `tally`:
 * use_waits and use_ms, how long the own kart's item button was down before
 * the item went (ms, summed), with or without the switch.
 *
 * Every cabinet of the race must have the switch (hits_all): with one
 * without it, all do as without the switch, and the log says so once. */
enum { HIT_MARK = 0x8000, HIT_ID = 0x01FF, HIT_WINDOW = 1000, HIT_PENDING = 8, USE_WINDOW = 180 };
extern void* g_carObjects[];
extern int g_vsMyPcb; /* this cabinet's kart */
int mkgp2pc_car_replay_hit(void* car, int id);
static int s_hitsOwner = -1;
static int s_hitCount, s_hitReplaying;
static int s_useCount;                      /* own kart: items used */
static int s_useLast[MAX_CABINETS] = {-1, -1, -1, -1}; /* last use count said by that kart's cabinet */
static int s_usePending[MAX_CABINETS];      /* uses said and not made here yet */
static int s_usePendingSteps[MAX_CABINETS]; /* steps of that kart since then */
static int s_usePendReady[MAX_CABINETS];    /* of these, steps in which the kart held an item here */
static int s_usePendWhy[MAX_CABINETS][8], s_usePendItem[MAX_CABINETS];   /* ... and what mkgp2pc_car_use_refusal found then */
int mkgp2pc_car_use_refusal(int kart);
static unsigned s_peerKarts, s_peerMarked; /* karts driven elsewhere in this race, and those whose cabinet has the switch */
static unsigned s_peerTold; /* karts whose cabinet was said to be without the switch */
static int s_peerUnmarked[MAX_CABINETS];
static int s_useWaitEmpty, s_useWaitSteps; /* own kart: used its item, the host's copy not seen empty since */
static int s_useDown;                       /* own kart: the item button was down at the last look */
static uint64_t s_useDownAt;
static uint16_t s_hitWord;
static int s_hitLast[MAX_CABINETS] = {-1, -1, -1, -1}; /* last count said by that kart's cabinet, -1: none this race */
static uint64_t s_hitTouch[MAX_CABINETS]; /* the last touch of that kart here */
static uint64_t s_hitPend[MAX_CABINETS][2][HIT_PENDING]; /* [kart][0 touched, 1 replayed]: times not matched yet, 0 free */

static int hits_owner(void) {
  if (s_hitsOwner < 0) {
    const char* e = getenv("MKGP2PC_LINK_HITS");
    s_hitsOwner = e == NULL || e[0] == 0 || strcmp(e, "owner") == 0; /* on unless set to something else */
  }
  return s_hitsOwner && own_kart();
}

/* The switch acts only when every other cabinet in the race has it too (its
 * kart's word carries HIT_MARK from the first frame of the race); with one
 * that has not (switched off, or an older build), this cabinet does as
 * without it, and says so once in the log. */
static int hits_all(void) {
  return hits_owner() && s_peerKarts != 0 && (s_peerMarked & s_peerKarts) == s_peerKarts;
}

/* A touch (0) or a replayed hit (1) of kart `kart`: matched with one of the
 * other kind within HIT_WINDOW, or kept; kept ones older than that count as
 * missed or unseen. */
static void hits_match(int kart, int what, uint64_t now) {
  uint64_t* other = s_hitPend[kart][!what];
  uint64_t* mine = s_hitPend[kart][what];
  for (int i = 0; i < HIT_PENDING; i++) {
    if (other[i] != 0 && now - other[i] <= HIT_WINDOW) {
      other[i] = 0;
      return;
    }
  }
  for (int i = 0; i < HIT_PENDING; i++) {
    if (mine[i] == 0) {
      mine[i] = now;
      return;
    }
  }
}

static void hits_expire(uint64_t now, int all) {
  for (int k = 0; k < MAX_CABINETS; k++) {
    for (int what = 0; what < 2; what++) {
      for (int i = 0; i < HIT_PENDING; i++) {
        uint64_t t = s_hitPend[k][what][i];
        if (t != 0 && (all || now - t > HIT_WINDOW)) {
          s_hitPend[k][what][i] = 0;
          mkgp2pc_race_tally(k, what == 0 ? MKGP2PC_TALLY_MISSED : MKGP2PC_TALLY_UNSEEN);
        }
      }
    }
  }
}

static void credit_reset(int k);
static void box_reset(int k);
static void box_said(int cabinet, const uint8_t* sample);
static void box_in(int kart);
static int s_boxCount;      /* (Item boxes) */
static int s_creditCount;   /* (Who threw it) */
static uint16_t s_creditRing;

static void hits_reset(void) {
  hits_expire(0, 1);
  s_creditCount = 0;
  s_creditRing = 0;
  s_boxCount = 0;
  s_hitCount = 0;
  s_hitWord = 0;
  s_useCount = 0;
  s_useDown = 0;
  s_useDownAt = 0;
  for (int k = 0; k < MAX_CABINETS; k++) {
    s_hitLast[k] = -1;
    s_useLast[k] = -1;
    s_usePending[k] = 0;
    s_usePendingSteps[k] = 0;
    s_usePendReady[k] = 0;
    memset(s_usePendWhy[k], 0, sizeof(s_usePendWhy[k]));
    s_hitTouch[k] = 0;
    credit_reset(k);
    box_reset(k);
  }
  s_useWaitEmpty = s_useWaitSteps = 0;
  s_peerKarts = s_peerMarked = 0;
  s_peerTold = 0;
  memset(s_peerUnmarked, 0, sizeof s_peerUnmarked);
}

/* ---- a cabinet that leaves the race ----------------------------------------------
 *
 * MKGP2PC_LINK_STAY=1 (a trial, off by default): when a client leaves a
 * linked play (closed, crashed, its network gone), the others go on without
 * it instead of all showing the link error screen. Without the switch, as
 * on the cabinets, every other one sets the link error
 * (PCBCheck_ProcessLinks). When the host leaves, the others still do: the
 * host runs the CPU karts, the laps, the roulettes and the race's steps, and
 * no other cabinet has them (docs/port/cabinet_link.md, "When a cabinet
 * leaves").
 *
 * Each remaining cabinet decides by itself, with the same rule, when its own
 * link to the one that left is cut. In the entry (the cabinets of the play
 * are not settled yet) it leaves the entry, as a cabinet that never pressed
 * would. After that its kart stays in the play: the host drives it with the
 * game's own driver of the karts past the goal (clGameBattle.cpp.patch), the
 * others see it through the host's frames as before, and nobody waits for
 * it any more (the race's steps, the pace, the hits). Its player's card is
 * not written (that copy is gone); on the others' cards it counts as
 * having lost (mkgp2pc_link_card_place). Cleared when the link starts
 * again (the title). */
static unsigned s_gone; /* bit k: cabinet k+1 left this play */

int mkgp2pc_link_stay_on(void) {
  static int on = -1;
  if (on < 0) {
    const char* e = getenv("MKGP2PC_LINK_STAY");
    on = e != NULL && e[0] == '1';
  }
  return on;
}

int mkgp2pc_link_gone(int cabinet) { return cabinet >= 0 && cabinet < MAX_CABINETS && (s_gone >> cabinet & 1); }

void mkgp2pc_link_gone_reset(void) { s_gone = 0; }

/* What is kept per kart for a kart that its cabinet drives, forgotten: from
 * now on it is driven on the host like a kart of the arcade program, and its
 * hits are judged on every screen as without MKGP2PC_LINK_HITS=owner. */
static void gone_forget(int k) {
  s_placedSample[k] = -1;
  s_part[k] = -1;
  s_trip[k] = -1;
  s_hitLast[k] = -1;
  s_useLast[k] = -1;
  s_usePending[k] = 0;
  s_usePendingSteps[k] = 0;
  credit_reset(k);
  box_reset(k);
  s_peerKarts &= ~(1u << k);
  s_peerMarked &= ~(1u << k);
}

/* PCBCheck_ProcessLinks: the link to cabinet `cabinet` (0..3), which plays
 * with this one, is cut. role: this cabinet's (2..5: a play whose first
 * cabinet, the host, is role - 2); entry: the play is still being entered.
 * 0: the link error, as the arcade program has it. 1: the cabinet leaves
 * the entry (the game closes its link as for a cabinet of no play). 2: it
 * left the play; its link is closed and its place kept. */
int mkgp2pc_link_leave(int cabinet, int role, int entry, unsigned members) {
  if (!mkgp2pc_link_stay_on() || cabinet < 0 || cabinet >= MAX_CABINETS) {
    return 0;
  }
  /* every cabinet of the play must have the switch, or all of them show
   * the link error (those without it do): the same rule on every one of
   * them, from what each said of its switches (settings_input) */
  for (int k = 0; k < MAX_CABINETS; k++) {
    if ((members >> k & 1) && k != g_vsMyPcb && k != s_announceIndex && !(s_settingsOf[k] & SETTING_STAY)) {
      fprintf(stderr, "link: cabinet %d left; cabinet %d %s MKGP2PC_LINK_STAY: the link error, as without it\n",
              cabinet + 1, k + 1, s_settingsOf[k] ? "does not have" : "said nothing of");
      return 0;
    }
  }
  if (entry) {
    fprintf(stderr, "link: cabinet %d left the entry (MKGP2PC_LINK_STAY): the others go on without it\n", cabinet + 1);
    return 1;
  }
  if (role < 2 || cabinet == role - 2) {
    fprintf(stderr, "link: the host, cabinet %d, left (MKGP2PC_LINK_STAY): the link error, as without the switch\n",
            cabinet + 1);
    return 0;
  }
  if (!(s_gone & (1u << cabinet))) {
    s_gone |= 1u << cabinet;
    gone_forget(cabinet);
    fprintf(stderr, "link: cabinet %d left the play (MKGP2PC_LINK_STAY): the others go on, its kart drives itself\n",
            cabinet + 1);
  }
  return 2;
}

/* The place that counts on this cabinet's card after a race where
 * cabinets left: `place` is its kart's (0 first), `goneAhead` how many karts
 * of cabinets that left finished ahead of it. The rule of the trial: the
 * one who left has lost, so those karts do not count. Another rule (they
 * count, or a race someone left does not count at all) is one change here. */
int mkgp2pc_link_card_place(int place, int goneAhead) {
  int counted = place - goneAhead;
  if (goneAhead > 0) {
    fprintf(stderr, "link: on the card place %d counts as %d (%d karts of cabinets that left were ahead)\n", place + 1,
            counted + 1, goneAhead);
  }
  return counted < 0 ? 0 : counted;
}

/* car.cpp: whether an item may hit kart `slot` on this cabinet. */
int mkgp2pc_link_hit_here(int slot) {
  uint64_t now;
  if (!hits_all() || s_hitReplaying || slot < 0 || slot >= MAX_CABINETS || slot == g_vsMyPcb || s_hitLast[slot] < 0) {
    return 1;
  }
  now = now_ms();
  if (now - s_hitTouch[slot] > HIT_WINDOW) { /* the same item reaches the kart again in the next frames */
    mkgp2pc_race_tally(slot, MKGP2PC_TALLY_TOUCHED);
    hits_match(slot, 0, now);
  }
  s_hitTouch[slot] = now;
  return 0;
}

/* car.cpp: kart `slot` took an item hit (block: the drift's shield took it). */
void mkgp2pc_link_hit_taken(int slot, int id, int block) {
  if (!hits_owner() || s_hitReplaying || slot != g_vsMyPcb || !s_startArmed) {
    return;
  }
  (void)block;
  s_hitCount++;
  s_hitWord = (uint16_t)((s_hitWord & ~(0x7000 | HIT_ID)) | HIT_MARK | ((s_hitCount & 7) << 12) | (id & HIT_ID));
}

/* ---- Who threw it (MKGP2PC_LINK_HITS=owner, 2027-01-02) ----------------------
 *
 * Where an item reaches a kart it can hit (ItemObject::CheckCollision and
 * ApplyEffectToTarget, Item.cpp) the game credits the kart that threw it: the
 * thrower's joy pose, its "hit a rival" voice and the hit in clRankLog, which
 * four of versus' titles count (nine hits with thrown items, six with kart
 * gear, six with the hammer, ten throws without a hit). Each screen did that
 * where the item reached its own copy of the kart, so with the hits decided
 * by the kart's cabinet a thrower was credited on a screen where the kart
 * then drove on, and not where the kart spun without the item near it there
 * (the thrower's own title counted its own screen's touches).
 *
 * Now only the cabinet that drives the hit kart credits the thrower, as the
 * game does, and says so; the others leave it out for that kart and credit
 * what it said. It goes in the broadcast every cabinet sends every other
 * cabinet each frame (PCBCheck.cpp, PcbBroadcast), in the four bytes of its
 * info the game leaves 0 and never reads (PcbLinkInfo::pad_08):
 *   byte 0   CREDIT_MARK: said (from the race's first frame; an older build
 *            sends 0 and its kart's credits stay as the game does them);
 *            CREDIT_MARK_CPU from the host: and the CPU karts' credits
 *   byte 1   how many credits, counting on
 *   bytes 2-3 the newest two, six bits each (newest in bits 0-5): the
 *            thrower's kart (bits 0-1), car.inc's code (bits 2-4: the
 *            category clRankLog tells apart and whether the item is voiced)
 *            and bit 5: the hit kart was a CPU kart, not the sender's
 * The CPU karts are the host's: their hits, too, were found on every screen
 * where the item reached each screen's copy (a client's items leave from its
 * kart's place, ahead of the host's copy), so the host credits those and the
 * clients take its word for them. Each broadcast is seen once
 * (mkgp2pc_link_peer_broadcast, as it is taken), so two are plenty; more
 * between two would be counted as lost in the log.
 * The credit comes one way after the hit on the other screens, where the
 * kart spins at the same time (its hit comes the same way). */
enum { CREDIT_MARK = 0xC5, CREDIT_MARK_CPU = 0xC6, CREDIT_KEEP = 2, CREDIT_QUEUE = 8, CREDIT_BITS = 6, CREDIT_CPU = 0x20 };
extern unsigned char g_isCommHost;
int mkgp2pc_car_credit_code(int thrower, int category, int kind);
void mkgp2pc_car_credit(int thrower, int victim, int code);
static int s_creditLast[MAX_CABINETS] = {-1, -1, -1, -1};   /* count last said by that cabinet */
static unsigned s_creditMarked;                             /* cabinets that say their kart's credits */
static int s_creditCpuFrom = -1;                            /* the cabinet that says the CPU karts' (the host) */
static uint8_t s_creditQueue[MAX_CABINETS][CREDIT_QUEUE];   /* said, not credited here yet */
static int s_creditQueued[MAX_CABINETS];

static void credit_reset(int k) {
  if (s_creditCpuFrom == k) {
    s_creditCpuFrom = -1;
  }
  s_creditLast[k] = -1;
  s_creditMarked &= ~(1u << k);
  s_creditQueued[k] = 0;
}

/* Item.cpp: an item of kart `thrower` reached kart `victim`, which it can
 * hit; 1: credit it as the game does, 0: leave it to the victim's cabinet. */
int mkgp2pc_link_credit(int victim, int thrower, int category, int kind) {
  int cpu = victim < 0 || victim >= MAX_CABINETS;
  if (!hits_all() || !s_startArmed || thrower < 0 || thrower >= MAX_CABINETS) {
    return 1;
  }
  if (victim == g_vsMyPcb || (cpu && g_isCommHost)) {
    int said = (thrower & 3) | (mkgp2pc_car_credit_code(thrower, category, kind) << 2) | (cpu ? CREDIT_CPU : 0);
    s_creditCount++;
    s_creditRing = (uint16_t)(((s_creditRing << CREDIT_BITS) | said) & ((1u << (CREDIT_BITS * CREDIT_KEEP)) - 1));
    return 1;
  }
  if (cpu) {
    return s_creditCpuFrom < 0;
  }
  return s_hitLast[victim] < 0 || !(s_creditMarked & (1u << victim));
}

/* This cabinet's broadcast, from the start on (hits_out). */
static void credit_out(void) {
  uint8_t* p = g_pcbBroadcastSlot + 0x08;
  p[0] = g_isCommHost ? CREDIT_MARK_CPU : CREDIT_MARK;
  p[1] = (uint8_t)s_creditCount;
  p[2] = (uint8_t)(s_creditRing & 0xFF);
  p[3] = (uint8_t)(s_creditRing >> 8);
}

/* PCBCheck.cpp: the broadcast of cabinet `cabinet` was taken. */
void mkgp2pc_link_peer_broadcast(int cabinet, const void* packet) {
  const uint8_t* p = (const uint8_t*)packet + 0x08;
  int n, ring;
  if (!hits_owner() || !s_startArmed || cabinet < 0 || cabinet >= MAX_CABINETS || cabinet == g_vsMyPcb) {
    return;
  }
  box_said(cabinet, (const uint8_t*)packet + 0x2C);
  if (p[0] != CREDIT_MARK && p[0] != CREDIT_MARK_CPU) {
    return;
  }
  s_creditMarked |= 1u << cabinet;
  if (p[0] == CREDIT_MARK_CPU) {
    s_creditCpuFrom = cabinet;
  }
  if (s_creditLast[cabinet] < 0) {
    s_creditLast[cabinet] = p[1];
    return;
  }
  n = (p[1] - s_creditLast[cabinet]) & 0xFF;
  s_creditLast[cabinet] = p[1];
  ring = p[2] | (p[3] << 8);
  if (n > CREDIT_KEEP) {
    fprintf(stderr, "link: %d hit credits said by cabinet %d came in one broadcast; %d lost\n", n, cabinet + 1, n - CREDIT_KEEP);
    n = CREDIT_KEEP;
  }
  while (n-- > 0 && s_creditQueued[cabinet] < CREDIT_QUEUE) {
    s_creditQueue[cabinet][s_creditQueued[cabinet]++] = (uint8_t)((ring >> (CREDIT_BITS * n)) & 63); /* oldest first */
  }
}

/* hits_in: the credits said for kart `kart`, before its step. */
static void credit_in(int kart) {
  for (int i = 0; i < s_creditQueued[kart]; i++) {
    if (hits_all()) {
      uint8_t c = s_creditQueue[kart][i];
      mkgp2pc_car_credit(c & 3, c & CREDIT_CPU ? -1 : kart, (c >> 2) & 7);
    }
  }
  s_creditQueued[kart] = 0;
}

/* ---- Item boxes (MKGP2PC_LINK_HITS=owner, 2027-01-02) -------------------------
 *
 * In versus only the host starts a roulette (ItemSelect::StartRouletteSpin:
 * a client takes the host's slot from its frame). A box starts one where a
 * kart free for a roulette breaks it (clCarObject::Respond), so a client's
 * kart got an item only when the host's copy of it broke a box while free
 * there. With the kart's cabinet deciding its item uses, the client's kart is
 * free first: it uses its item at once, the host's copy a way later. A box
 * broken right after a use then broke on the client's screen and gave
 * nothing (measured: 3 and 4 of 17 and 18 boxes on two clients' screens in a
 * race of four on a bad link), and now and then the host's copy took a box
 * the kart passed beside on its own screen.
 *
 * So a client counts the boxes its own kart broke while free for a roulette
 * and says the count in its broadcast's input sample (bytes +0x24, +0x25,
 * unused in the sample: the host writes the roulette's result there in its
 * frame); the host starts that kart's roulette for each one, in the first
 * step its copy is free (it may still be using the item), within USE_WINDOW
 * steps, and no longer for its copy's own boxes. The host's own kart, and a
 * client of an older build (0 in those bytes), stay as the game does. */
enum { BOX_MARK = 0xB5 };
int mkgp2pc_car_box_roulette(int kart);
static int s_boxLast[MAX_CABINETS] = {-1, -1, -1, -1}; /* host: count last said by that client */
static unsigned s_boxMarked;                        /* host: clients that say their boxes */
static int s_boxPending[MAX_CABINETS], s_boxPendingSteps[MAX_CABINETS];
static int s_boxReplaying;

static void box_reset(int k) {
  s_boxLast[k] = -1;
  s_boxMarked &= ~(1u << k);
  s_boxPending[k] = s_boxPendingSteps[k] = 0;
}

/* ItemSelect.cpp: a box asks for kart `kart`'s roulette, the kart free for
 * one here; 0: not from this box. */
int mkgp2pc_link_box(int kart) {
  if (!hits_all() || !s_startArmed || s_boxReplaying || kart < 0 || kart >= MAX_CABINETS) {
    return 1;
  }
  if (kart == g_vsMyPcb) {
    s_boxCount++; /* a client's own kart (the host starts its own roulette itself) */
    return 1;
  }
  return !g_isCommHost || !(s_boxMarked & (1u << kart));
}

/* Host, in the broadcast of cabinet `cabinet` (mkgp2pc_link_peer_broadcast). */
static void box_said(int cabinet, const uint8_t* sample) {
  int n;
  if (!g_isCommHost || sample[0x25] != BOX_MARK) {
    return;
  }
  s_boxMarked |= 1u << cabinet;
  if (s_boxLast[cabinet] < 0) {
    s_boxLast[cabinet] = sample[0x24];
    return;
  }
  n = (sample[0x24] - s_boxLast[cabinet]) & 0xFF;
  s_boxLast[cabinet] = sample[0x24];
  if (n > 0 && s_boxPending[cabinet] == 0) {
    s_boxPendingSteps[cabinet] = 0;
  }
  s_boxPending[cabinet] += n;
}

/* Host, hits_in: the boxes said for kart `kart`, before its step. */
static void box_in(int kart) {
  if (!g_isCommHost || s_boxPending[kart] <= 0) {
    return;
  }
  if (!hits_all()) {
    s_boxPending[kart] = 0;
    return;
  }
  s_boxReplaying = 1;
  while (s_boxPending[kart] > 0 && mkgp2pc_car_box_roulette(kart)) {
    s_boxPending[kart]--;
    s_boxPendingSteps[kart] = 0;
  }
  s_boxReplaying = 0;
  if (s_boxPending[kart] > 0 && ++s_boxPendingSteps[kart] > USE_WINDOW) {
    fprintf(stderr, "link: a box said by cabinet %d started no roulette here in %d steps (the kart not free for one)\n",
            kart + 1, s_boxPendingSteps[kart]);
    s_boxPending[kart] = 0;
  }
}

/* ItemSelect.cpp: whether kart `kart`, holding an item, uses it in this step.
 * frame: the game's own test (the frame's item button, not hopping);
 * local: the same with this cabinet's newest button; button: that button is
 * down at all. */
int mkgp2pc_link_item_use(int kart, int frame, int local, int button, int ready) {
  if (kart == g_vsMyPcb && kart >= 0 && kart < MAX_CABINETS) {
    if (button && !s_useDown) {
      s_useDownAt = now_ms();
    }
    s_useDown = button;
    if (hits_all() && s_startArmed) {
      return local;
    }
    return frame;
  }
  if (!hits_all() || kart < 0 || kart >= MAX_CABINETS || s_useLast[kart] < 0) {
    return frame;
  }
  if (s_usePending[kart] > 0 && s_usePendingSteps[kart] > USE_WINDOW) {
    int* why = s_usePendWhy[kart];
    fprintf(stderr, "link: a use of kart %d said by its cabinet was not made here in %d steps (%d of them holding item %d: "
                    "in an auto-run zone %d, items sealed %d, damaged %d, the driver taking none %d, in a hop's pose %d, "
                    "nothing in its hands %d, no item sound slot %d, none of these %d)\n",
            kart + 1, s_usePendingSteps[kart], s_usePendReady[kart], s_usePendItem[kart], why[1], why[2], why[3], why[4],
            why[5], why[6], why[7], why[0]);
    s_usePending[kart] = 0; /* refused here for three seconds (the kart damaged here, or without the item) */
    s_usePendReady[kart] = 0;
    memset(why, 0, sizeof(s_usePendWhy[kart]));
    mkgp2pc_race_tally(kart, MKGP2PC_TALLY_USE_DROPPED);
  }
  if (ready && s_usePending[kart] > 0) {
    int r = mkgp2pc_car_use_refusal(kart);
    s_usePendReady[kart]++;
    s_usePendWhy[kart][r & 7]++;
    s_usePendItem[kart] = r >> 8;
  }
  return ready && s_usePending[kart] > 0; /* the kart holds an item here; taken off when the use goes through (mkgp2pc_link_item_used) */
}

/* clGameBattle.cpp: whether a client may start kart `kart`'s roulette from
 * the host's slot (`hostSlot`, the host's slot + 1) in this frame. The host
 * publishes a kart's slot while its copy of the kart holds an item, and 0
 * once the item is used up there. A client's own kart that used its item
 * here first would otherwise start a roulette from the slot of the item the
 * host's copy still holds, and get an item the host never gave it (the other
 * screens then have no item to use when it is used: "uses said but not
 * made"). So after a use of the own kart, its roulette waits until the
 * host's frame has shown the kart empty (0), or USE_WINDOW steps. */
int mkgp2pc_link_roulette_ok(int kart, int hostSlot) {
  if (!hits_all() || kart != g_vsMyPcb || !s_startArmed || !s_useWaitEmpty) {
    return 1;
  }
  if (hostSlot == 0 || ++s_useWaitSteps > USE_WINDOW) {
    s_useWaitEmpty = 0;
    return 1;
  }
  return 0;
}

/* ItemSelect.cpp: this cabinet's newest buttons (its input sample). */
unsigned mkgp2pc_link_local_buttons(void) {
  uint32_t v;
  memcpy(&v, g_pcbBroadcastSlot + 0x2C + 0x0C, 4);
  return v;
}

/* ItemSelect.cpp: kart `kart` used an item. */
void mkgp2pc_link_item_used(int kart) {
  if (kart != g_vsMyPcb) {
    if (kart >= 0 && kart < MAX_CABINETS && s_usePending[kart] > 0) {
      s_usePending[kart]--;
      s_usePendingSteps[kart] = 0;
      s_usePendReady[kart] = 0;
      memset(s_usePendWhy[kart], 0, sizeof(s_usePendWhy[kart]));
    }
    return;
  }
  if (s_useDownAt != 0) {
    mkgp2pc_race_tally(kart, MKGP2PC_TALLY_USE_WAITS);
    mkgp2pc_race_tally_add(kart, MKGP2PC_TALLY_USE_MS, (int)(now_ms() - s_useDownAt));
    s_useDownAt = 0;
  }
  if (hits_owner() && s_startArmed) {
    s_useCount++;
    s_hitWord = (uint16_t)((s_hitWord & ~0x0E00) | HIT_MARK | ((s_useCount & 7) << 9));
    if (hits_all()) {
      s_useWaitEmpty = 1;
      s_useWaitSteps = 0;
    }
  }
}

/* This cabinet's own entry (host) or input sample (client), from the start on. */
static void hits_out(uint8_t* b) {
  uint16_t w = s_hitWord != 0 ? s_hitWord : (uint16_t)HIT_MARK;
  if (!hits_owner() || !s_startArmed) {
    return;
  }
  memcpy(b + 0x26, &w, 2);
  if (b != g_pcbBroadcastSlot + 0x2C) {
    memcpy(g_pcbBroadcastSlot + 0x2C + 0x26, &w, 2);
  } else {
    b[0x24] = (uint8_t)s_boxCount; /* a client's sample ("Item boxes") */
    b[0x25] = BOX_MARK;
  }
  credit_out();
}

/* Another cabinet's kart, before its step: the hits its cabinet said. */
static void hits_in(int kart, const uint8_t* b) {
  uint16_t w;
  int count, n;
  uint64_t now;
  if (!hits_owner() || !s_startArmed || kart == g_vsMyPcb) {
    return;
  }
  now = now_ms();
  hits_expire(now, 0);
  memcpy(&w, b + 0x26, 2);
  s_peerKarts |= 1u << kart;
  if (!(w & HIT_MARK)) {
    /* (the first frames of the race can come before that cabinet's start) */
    if (!(s_peerTold & (1u << kart)) && ++s_peerUnmarked[kart] == 120) {
      s_peerTold |= 1u << kart;
      fprintf(stderr, "link: MKGP2PC_LINK_HITS=owner: cabinet %d is without it (switched off or an older build); "
                      "hits and item uses are judged on every screen as without the switch in this race\n", kart + 1);
    }
    return;
  }
  s_peerMarked |= 1u << kart;
  credit_in(kart);
  box_in(kart);
  if (s_usePending[kart] > 0) {
    s_usePendingSteps[kart]++;
  }
  count = (w >> 9) & 7;
  if (s_useLast[kart] < 0) {
    s_useLast[kart] = count;
  } else {
    int more = (count - s_useLast[kart]) & 7;
    if (more > 0 && s_usePending[kart] == 0) {
      s_usePendingSteps[kart] = 0;
    }
    if (hits_all()) {
      s_usePending[kart] += more;
    }
    s_useLast[kart] = count;
  }
  count = (w >> 12) & 7;
  if (s_hitLast[kart] < 0) {
    s_hitLast[kart] = count;
    return;
  }
  n = hits_all() ? (count - s_hitLast[kart]) & 7 : 0;
  s_hitLast[kart] = count;
  while (n-- > 0) {
    mkgp2pc_race_tally(kart, MKGP2PC_TALLY_REPLAYED);
    hits_match(kart, 1, now);
    if (g_carObjects[kart] != NULL) {
      s_hitReplaying = 1;
      mkgp2pc_car_replay_hit(g_carObjects[kart], w & HIT_ID);
      s_hitReplaying = 0;
    }
  }
}

/* ---- the start ------------------------------------------------------------------
 *
 * The host releases the countdown on all cabinets with one signal. It sees
 * it at once; a client sees it one way later, and where that client's kart
 * is reaches the host another way later. So on the host, where order and
 * finish are judged, its own kart would leave a round trip before a
 * client's, and a near client's before a far one's.
 *
 * Every cabinet therefore holds the countdown a little longer after the
 * signal: all of them by START_SETTLE, in which the cabinets find out who
 * drives its own kart, then the host by the longest trip of all clients
 * (round trip as the connections measure it, plus START_TURN for the frames
 * in which the signal and a sample wait their turn; measured, see
 * docs/port/cabinet_link.md), a client by what its own trip is shorter.
 * The host tells each client its time, in ms, in the two unused bytes at
 * +0x26 of the kart's entry in its frame. On the host all karts then leave
 * together. A client sees its own kart leave a round trip before the
 * host's: every screen shows its own kart now and the others earlier.
 *
 * Only for clients that drive their own karts; a cabinet that does not
 * (MKGP2PC_LINK_OWNKART=0) holds nothing. MKGP2PC_LINK_START=0: nobody
 * holds anything. Called every frame from the signal on, from
 * port/patches/src/game/clGameBattle.cpp.patch; 1: release now. */
int mkgp2pc_link_start_due(int host, const char* ownSlot) {
  static int even = -1;
  uint64_t now;
  if (even < 0) {
    const char* e = getenv("MKGP2PC_LINK_START");
    even = e == NULL || e[0] != '0';
  }
  if (!own_kart()) {
    return 1;
  }
  now = mkgp2pc_journal_answer('N', mkgp2pc_journal_playing() ? 0 : now_ms());
  if (s_startFirst == 0) {
    s_startFirst = now;
  }
  if (even && now - s_startFirst < START_SETTLE) {
    return 0; /* the cabinets are still telling each other who drives, and measuring */
  }
  if (!s_startArmed) {
    int hold = 0;
    if (host) {
      for (int k = 0; k < MAX_CABINETS; k++) {
        if (s_trip[k] > hold) {
          hold = s_trip[k];
        }
      }
    } else if (s_driving && ownSlot != NULL) {
      uint16_t told;
      memcpy(&told, ownSlot + 0x26, 2);
      hold = told;
    }
    if (!even) {
      hold = 0;
    }
    if (hold > START_MOST) {
      hold = START_MOST;
    }
    s_startArmed = 1;
    s_startAt = now + (uint64_t)hold;
    memset(s_startMoved, 0, sizeof(s_startMoved));
    memset(s_startPlace, 0, sizeof(s_startPlace));
    TRACE("start: countdown held %d ms more", hold);
  }
  return now >= s_startAt;
}

/* Every retrace: outside a race nothing is reported, so that the place a
 * kart had at the end of one race is not taken for its place in the next. */
static void own_kart_tick(void) {
  static int scene = -1;
  if (s_trace && g_syncTarget != scene) {
    scene = g_syncTarget;
    TRACE("scene 0x%X", scene);
  }
  if (own_kart() && (g_syncTarget < 0x2B || g_syncTarget > 0x2D)) {
    memset(g_pcbBroadcastSlot + 0x2C + 0x10, 0, 0x12);
    g_pcbBroadcastSlot[0x2C + 0x23] = 0;
    memset(g_pcbBroadcastSlot + 0x2C + 0x26, 0, 2);
    memset(g_pcbBroadcastSlot + 0x08, 0, 4); /* (Who threw it) */
    memset(g_pcbBroadcastSlot + 0x2C + 0x24, 0, 2); /* (Item boxes) */
    hits_reset();
    s_driving = 0;
    s_startArmed = 0;
    s_startFirst = 0;
    for (int k = 0; k < MAX_CABINETS; k++) {
      s_placedSample[k] = -1;
      s_part[k] = -1;
      s_trip[k] = -1;
    }
  }
}

/* ---- MKGP2PC_LINK_PROBE=1: what a race over the link feels like -------------
 *
 * Once a second, from the game's own variables (src/game/clGameBattle.cpp,
 * PCBCheck.cpp): how fast the race runs (seconds of race clock per second),
 * how many retraces passed, and how long this cabinet's pedals and wheel take
 * to reach the step of its kart (through the host's frame and back, unless
 * the kart is driven here), and in how many retraces the race clock stood still. The
 * delay is measured whenever the local input changes. */
extern float g_raceTimeRemaining;
extern unsigned char g_isCommHost;
extern int g_vsMyPcb; /* this cabinet's kart */
void* RingBuffer_GetKartSlot__Fi(int kart);

static void probe_tick(uint64_t now) {
  static uint64_t second;
  static float clockThen;
  static int retraces, still;
  static float clockLast;
  float* mine = (float*)(g_pcbBroadcastSlot + 0x2C);
  retraces++;
  if (g_raceTimeRemaining == clockLast) {
    still++; /* a retrace in which the race did not move: the host waited, or this client had no frame */
  }
  clockLast = g_raceTimeRemaining;
  if (g_syncTarget == 0x2C && g_vsMyPcb >= 0 && g_vsMyPcb < 4) {
    float* back = (float*)RingBuffer_GetKartSlot__Fi(g_vsMyPcb);
    if (memcmp(s_probeLocal, mine, sizeof(s_probeLocal)) != 0) {
      memcpy(s_probeLocal, mine, sizeof(s_probeLocal));
      s_probeChanged = now;
      s_probeWaiting = 1;
    }
    if (back != NULL && !s_driving) { /* a kart driven here says so itself (mkgp2pc_link_kart) */
      probe_used(back, now);
    }
    uint32_t buttons, held;
    memcpy(&buttons, mine + 3, sizeof(buttons));
    if (buttons & ~s_probeButtons) {
      s_probePressed = buttons & ~s_probeButtons;
      s_probePressedAt = now;
    }
    s_probeButtons = buttons;
    if (back != NULL && s_probePressed) {
      memcpy(&held, back + 3, sizeof(held));
      if ((held & s_probePressed) == s_probePressed) {
        int ms = (int)(now - s_probePressedAt);
        s_probePressed = 0;
        s_probeButtonSum += (uint64_t)ms;
        s_probeButtonCount++;
        if (ms > s_probeButtonWorst) {
          s_probeButtonWorst = ms;
        }
      }
    }
  }
  if (now - second >= 1000) {
    if (second != 0 && g_syncTarget == 0x2C) {
      fprintf(stderr,
              "probe: %s race clock %.2f s/s, %d retraces, input comes back after %d ms (worst %d, %d changes), "
              "%d retraces without a step\n",
              g_isCommHost ? "host" : s_driving ? "client (drives its kart)" : "client",
              (double)(clockThen - g_raceTimeRemaining) * 1000.0 / (double)(now - second), retraces,
              s_probeCount ? (int)(s_probeSum / (uint64_t)s_probeCount) : -1, s_probeWorst, s_probeCount, still);
      if (s_probeButtonCount) {
        fprintf(stderr, "probe: a button press comes back after %d ms (worst %d, %d presses)\n",
                (int)(s_probeButtonSum / (uint64_t)s_probeButtonCount), s_probeButtonWorst, s_probeButtonCount);
      }
    }
    second = now;
    clockThen = g_raceTimeRemaining;
    retraces = still = s_probeCount = s_probeWorst = 0;
    s_probeSum = 0;
    s_probeButtonCount = s_probeButtonWorst = 0;
    s_probeButtonSum = 0;
  }
}

/* The link's part of the retrace tick, up to the own kart: 1 when the own
 * kart's tick is to run (the journal keeps this, and the own kart's tick
 * runs in a playback too, after it). */
static uint64_t s_tickNow;
static int netlink_tick_live(void) {
  if (!configured()) {
    return 0;
  }
  s_tickNow = now_ms();
  announce_tick(s_tickNow);
  if (!s_active) {
    return 0;
  }
  mkgp2pc_netlink_pump();
  return 1;
}
/* The rest, after the own kart, when not playing back. */
static void netlink_tick_after(void) {
  const uint64_t now = s_tickNow;
  {
    if (s_probe) {
      probe_tick(now);
    }
    if (s_trace && now - s_reported >= 5000) {
      int open = 0, rtt = -1;
      for (int i = 0; i < MAX_CHANS; i++) {
        if (s_chan[i].state == CH_OPEN) {
          open++;
          if (s_chan[i].rtt > rtt) {
            rtt = s_chan[i].rtt;
          }
        }
      }
      s_reported = now;
      if (s_placed > 0) {
        TRACE("host: %llu positions taken from clients, %.1f apart on average; its copies were off by %.3f on "
              "average, %.3f at most",
              (unsigned long long)s_placed, s_way / (double)s_placed, s_offSum / (double)s_placed, s_offMax);
        s_placed = 0;
        s_offSum = s_offMax = s_way = 0;
      } else if (s_driving) {
        TRACE("client: this cabinet's kart is driven here");
      }
      TRACE("%llu bytes sent, %llu received; %llu datagrams (%llu bytes, %llu cover), %llu repeats, %llu withheld, %llu not understood; "
            "%d connections, round trip up to %d ms; the host waited %llu times",
            (unsigned long long)s_sent, (unsigned long long)s_received, (unsigned long long)s_datagrams,
            (unsigned long long)s_wire, (unsigned long long)s_covers, (unsigned long long)s_repeats, (unsigned long long)s_lost, (unsigned long long)s_dropped, open, rtt,
            (unsigned long long)s_holds);
    }
  }
}

/* Called from GameBoot_Init (port/patches/src/game/Backup.cpp.patch)
 * with the cabinet number of the settings just loaded. A backup memory
 * that starts empty (first run, or the second copy on one PC with a file of
 * its own: baseboard.c) makes the copy cabinet 1;
 * MKGP2PC_PCB_ID=1..4 says otherwise. The test menu changes it for the rest
 * of the run as on the cabinet. */
static void boot_cabinet_live(signed char* id) {
  const char* e = getenv("MKGP2PC_PCB_ID");
  if (e != NULL && atoi(e) >= 1 && atoi(e) <= MAX_CABINETS) {
    *id = (signed char)atoi(e);
  }
  if (configured() && mkgp2pc_meet_on()) { /* two players of a room must not have one number */
    int given = mkgp2pc_meet_boot_id(e != NULL ? *id : 0);
    if (given >= 1 && given <= MAX_CABINETS) {
      *id = (signed char)given;
      fprintf(stderr, "link: room: this is cabinet %d\n", given);
    }
  }
}

/* From netmeet.c: the room says where cabinet `index` is. It is sent the
 * announcements like one named in MKGP2PC_LINK_PEERS, which is also what
 * opens this side's router for its datagrams. */
static void room_peer_live(int index, uint32_t host, uint16_t port) {
  if (index < 0 || index >= MAX_CABINETS || s_peer[index].fixed == 1) {
    return;
  }
  s_peer[index].known = 1;
  s_peer[index].fixed = 2;
  s_peer[index].host.s_addr = host;
  s_peer[index].port = port;
  s_peer[index].local = 0;
}

/* The game's receiving side (PcbConn.cpp, PCBCheck.cpp patches) found a
 * message no copy of this game sends: why 0 a length that breaks the
 * stream (the connection is cut), 1 another length than its kind has, 2 a
 * display block outside the display context, 3 a number out of range (left
 * out). Logged a few times per cabinet and kind (census.md 88). */
void mkgp2pc_netlink_bad_message(int cabinet, int type, int length, int why) {
  static const char* const what[] = {"a length that breaks the stream: connection cut",
                                     "another length than such a message has: left out",
                                     "a display block outside the display context: left out",
                                     "a number out of range: left out"};
  static unsigned count[MAX_CABINETS + 1][4];
  unsigned* n;
  if (cabinet < 0 || cabinet > MAX_CABINETS || why < 0 || why > 3) {
    return;
  }
  n = &count[cabinet][why];
  if (++*n <= 3 || (*n & (*n - 1)) == 0) {
    fprintf(stderr, "link: cabinet %d sent a message of type %d, %d bytes, with %s (%u times)\n", cabinet, type, length,
            what[why], *n);
  }
}

/* ---- for the game flow (linkflow.c) ------------------------------------------ */

/* The link at run time. Off: every link socket is closed, this copy stops
 * announcing itself and every socket command fails, as with MKGP2PC_LINK=0
 * (which stays off whatever is asked here). On: commands work again; the
 * game sets its address anew (MODIFY_MY_IP) and opens its sockets. */
static void set_active_live(int on) {
  on = on != 0;
  if (on == s_active) {
    return;
  }
  s_active = on;
  if (!on && s_state == 1) {
    for (int i = 0; i < MAX_SOCKETS; i++) {
      if (s_sock[i].kind != FREE) {
        release(&s_sock[i]);
      }
    }
    for (int i = 0; i < MAX_CHANS; i++) {
      if (s_chan[i].state != CH_FREE) {
        chan_close(&s_chan[i], now_ms());
      }
    }
    late_release(0, 1);
    if (s_announce != NO_SOCKET) {
      goodbye_send();
      close_host(s_announce);
      s_announce = NO_SOCKET;
    }
    s_announceIndex = -1;
    mkgp2pc_netlink_claim_end();
    memset(s_address, 0, sizeof(s_address));
    for (int k = 0; k < MAX_CABINETS; k++) {
      if (!s_peer[k].fixed) {
        memset(&s_peer[k], 0, sizeof(s_peer[k]));
      }
    }
  }
  TRACE("link %s", on ? "on" : "off");
}

/* Does the game's socket number name a socket here? After the link was
 * switched off none of the numbers the game's link objects still hold does
 * (only the camera's sockets stay). */
static int socket_open_live(int s) { return s >= 0 && s < MAX_SOCKETS && s_sock[s].kind != FREE; }

/* Bit k: cabinet k+1 was heard in the last 3 s, on this PC or on the network.
 * This copy's own number is not in it (unless mkgp2pc_netlink_address_ok()
 * says it belongs to somebody else). Also answers while the link is off
 * and before the game has set an address; the first answer after a start may
 * come up to a second too early to be complete. */
static unsigned heard_mask_live(void) {
  unsigned mask = 0;
  uint64_t now;
  if (!configured()) {
    return 0;
  }
  now = now_ms();
  if (s_announce == NO_SOCKET && now >= s_probeAt) {
    local_probe(now);
  }
  for (int k = 0; k < MAX_CABINETS; k++) {
    if ((k != s_announceIndex || s_announce == NO_SOCKET) && s_heard[k] != 0 && now - s_heard[k] < 3000) {
      mask |= 1u << k;
    }
  }
  return mask;
}

/* After the game has set its address: 0 when that cabinet number's port
 * could not be taken, because another copy on this PC has the number. */
static int address_ok_live(void) {
  return s_state != 1 || !s_active || s_announceIndex < 0 || s_announce != NO_SOCKET;
}

/* ---- the entry points the game reaches, with the link journal ----------------------
 *
 * Each answer the game gets from the link is kept in the journal
 * (linkjournal.c); in a playback of a dump the journal answers and nothing
 * here touches the network. The own kart's bookkeeping (own_kart_tick) still
 * runs there when the recorded run ran it: it works on the game's memory. */
#define JOURNAL(tag, live) mkgp2pc_journal_answer(tag, mkgp2pc_journal_playing() ? 0 : (uint64_t)(live))
unsigned mkgp2pc_netlink_ms(void) { return (unsigned)JOURNAL('M', netlink_ms_live()); }
int mkgp2pc_netlink_enabled(void) { return (int)JOURNAL('E', netlink_enabled_live()); }
unsigned mkgp2pc_netlink_claimed_mask(uint32_t nonce) { return (unsigned)JOURNAL('C', claimed_mask_live(nonce)); }
int mkgp2pc_netlink_claim(int index, uint32_t nonce) { return (int)(uint32_t)JOURNAL('L', (uint32_t)claim_live(index, nonce)); }
unsigned mkgp2pc_netlink_nonce(void) { return (unsigned)JOURNAL('O', nonce_live()); }
int mkgp2pc_netlink_mismatch(void) { return (int)(uint32_t)JOURNAL('X', (uint32_t)mismatch_live()); }
int mkgp2pc_netlink_socket_open(int s) { return (int)JOURNAL('S', socket_open_live(s)); }
unsigned mkgp2pc_netlink_heard_mask(void) { return (unsigned)JOURNAL('H', heard_mask_live()); }
int mkgp2pc_netlink_address_ok(void) { return (int)JOURNAL('D', address_ok_live()); }
void mkgp2pc_boot_cabinet(signed char* id) {
  if (!mkgp2pc_journal_playing()) {
    boot_cabinet_live(id);
  }
  *id = (signed char)(uint8_t)mkgp2pc_journal_answer('B', (uint8_t)*id);
}
void mkgp2pc_netlink_tick(void) {
  if (JOURNAL('K', netlink_tick_live())) {
    own_kart_tick();
    if (!mkgp2pc_journal_playing()) {
      netlink_tick_after();
    }
  }
}
void mkgp2pc_netlink_pump(void) {
  if (!mkgp2pc_journal_playing()) {
    netlink_pump_live();
  }
}
void mkgp2pc_netlink_claim_end(void) {
  if (!mkgp2pc_journal_playing()) {
    claim_end_live();
  }
}
void mkgp2pc_netlink_set_active(int on) {
  if (!mkgp2pc_journal_playing()) {
    set_active_live(on);
  }
}
void mkgp2pc_netlink_room_peer(int index, uint32_t host, uint16_t port) {
  if (!mkgp2pc_journal_playing()) {
    room_peer_live(index, host, port);
  }
}

/* For the control port's `slots`: the game's sockets and the connections
 * (channels over the link) in use. */
void mkgp2pc_netlink_in_use(int* sockets, int* channels) {
  *sockets = *channels = 0;
  for (int i = 0; i < MAX_SOCKETS; i++) {
    *sockets += s_sock[i].kind != FREE;
  }
  for (int i = 0; i < MAX_CHANS; i++) {
    *channels += s_chan[i].state != CH_FREE;
  }
}
