/*
 * Cabinet link over the internet: a relay for routers that cannot be passed
 * by hole punching (netmeet.c finds the others; this file carries the
 * datagrams through a TURN server, RFC 8656, when it has to).
 *
 * A router that gives every destination another outside port ("symmetric
 * NAT") makes the address netmeet.c learns from STUN useless to the others.
 * Such a cabinet asks a TURN server for an address of its own there (an
 * "allocation") and names that one in the room instead. The others send to
 * it as to any other cabinet; the server hands their datagrams to this
 * cabinet inside ChannelData frames, and this cabinet sends its own the same
 * way. Only the cabinet behind such a router needs the relay; the others
 * talk to its relayed address directly, which their routers allow because
 * they send there first (the announcements).
 *
 * Everything here runs on the game's thread through netlink.c's socket.
 * The server and its credentials come from netmeet.c (environment or the
 * rendezvous server's answer). The long-term credential mechanism
 * (MD5 key, HMAC-SHA1 MESSAGE-INTEGRITY) is all TURN needs; both are below.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include "netrelay.h"

/* ---- MD5, SHA-1, HMAC-SHA-1, CRC-32 ----------------------------------------------- */

static uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

static void md5(const uint8_t* data, size_t length, uint8_t out[16]) {
  static const uint32_t K[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const int R[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
  uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  size_t total = ((length + 8) / 64 + 1) * 64;
  for (size_t at = 0; at < total; at += 64) {
    uint8_t block[64];
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; i++) {
      size_t k = at + (size_t)i;
      uint64_t bits = (uint64_t)length * 8;
      block[i] = k < length ? data[k] : k == length ? 0x80 : k >= total - 8 ? (uint8_t)(bits >> (8 * (k - (total - 8)))) : 0;
    }
    for (int i = 0; i < 16; i++) {
      w[i] = (uint32_t)block[4 * i] | ((uint32_t)block[4 * i + 1] << 8) | ((uint32_t)block[4 * i + 2] << 16) |
             ((uint32_t)block[4 * i + 3] << 24);
    }
    for (int i = 0; i < 64; i++) {
      uint32_t f, t;
      int g;
      if (i < 16) {
        f = (b & c) | (~b & d);
        g = i;
      } else if (i < 32) {
        f = (d & b) | (~d & c);
        g = (5 * i + 1) & 15;
      } else if (i < 48) {
        f = b ^ c ^ d;
        g = (3 * i + 5) & 15;
      } else {
        f = c ^ (b | ~d);
        g = (7 * i) & 15;
      }
      t = d;
      d = c;
      c = b;
      b = b + rol(a + f + K[i] + w[g], R[(i / 16) * 4 + (i & 3)]);
      a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
  }
  for (int i = 0; i < 16; i++) {
    out[i] = (uint8_t)(h[i / 4] >> (8 * (i & 3)));
  }
}

typedef struct {
  uint32_t h[5];
  uint64_t length;
  uint8_t block[64];
  int used;
} Sha1;

static void sha1_block(Sha1* s) {
  uint32_t w[80], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
  for (int i = 0; i < 16; i++) {
    w[i] = ((uint32_t)s->block[4 * i] << 24) | ((uint32_t)s->block[4 * i + 1] << 16) | ((uint32_t)s->block[4 * i + 2] << 8) |
           (uint32_t)s->block[4 * i + 3];
  }
  for (int i = 16; i < 80; i++) {
    w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  }
  for (int i = 0; i < 80; i++) {
    uint32_t f, k, t;
    if (i < 20) {
      f = (b & c) | (~b & d);
      k = 0x5A827999;
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = 0x6ED9EBA1;
    } else if (i < 60) {
      f = (b & c) | (b & d) | (c & d);
      k = 0x8F1BBCDC;
    } else {
      f = b ^ c ^ d;
      k = 0xCA62C1D6;
    }
    t = rol(a, 5) + f + e + k + w[i];
    e = d;
    d = c;
    c = rol(b, 30);
    b = a;
    a = t;
  }
  s->h[0] += a;
  s->h[1] += b;
  s->h[2] += c;
  s->h[3] += d;
  s->h[4] += e;
}

static void sha1_init(Sha1* s) {
  static const uint32_t start[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  memcpy(s->h, start, sizeof(start));
  s->length = 0;
  s->used = 0;
}

static void sha1_add(Sha1* s, const uint8_t* data, size_t length) {
  for (size_t i = 0; i < length; i++) {
    s->block[s->used++] = data[i];
    if (s->used == 64) {
      sha1_block(s);
      s->used = 0;
    }
  }
  s->length += length;
}

static void sha1_end(Sha1* s, uint8_t out[20]) {
  uint64_t bits = s->length * 8;
  uint8_t one = 0x80, zero = 0, size[8];
  sha1_add(s, &one, 1);
  while (s->used != 56) {
    sha1_add(s, &zero, 1);
  }
  for (int i = 0; i < 8; i++) {
    size[i] = (uint8_t)(bits >> (56 - 8 * i));
  }
  sha1_add(s, size, 8);
  for (int i = 0; i < 20; i++) {
    out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i & 3)));
  }
}

static void hmac_sha1(const uint8_t* key, size_t keyLength, const uint8_t* data, size_t length, uint8_t out[20]) {
  uint8_t pad[64], inner[20];
  Sha1 s;
  memset(pad, 0, sizeof(pad));
  memcpy(pad, key, keyLength < 64 ? keyLength : 64); /* the TURN key is 16 bytes */
  for (int i = 0; i < 64; i++) {
    pad[i] ^= 0x36;
  }
  sha1_init(&s);
  sha1_add(&s, pad, 64);
  sha1_add(&s, data, length);
  sha1_end(&s, inner);
  for (int i = 0; i < 64; i++) {
    pad[i] ^= 0x36 ^ 0x5c;
  }
  sha1_init(&s);
  sha1_add(&s, pad, 64);
  sha1_add(&s, inner, 20);
  sha1_end(&s, out);
}

static uint32_t crc32(const uint8_t* data, size_t length) {
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < length; i++) {
    c ^= data[i];
    for (int k = 0; k < 8; k++) {
      c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
  }
  return ~c;
}

/* ---- state ------------------------------------------------------------------------ */

#define COOKIE_0 0x21
#define COOKIE_1 0x12
#define COOKIE_2 0xA4
#define COOKIE_3 0x42
#define LIFETIME_S 600
#define PEERS 8          /* addresses this cabinet sends to through the relay */
#define BIND_EVERY_MS 120000u /* a permission lasts 5 minutes, a channel 10 */

enum { IDLE, ALLOCATING, ALLOCATED, FAILED };

static struct sockaddr_in s_server;
static int s_serverKnown;
static char s_user[160], s_pass[160];
static uint8_t s_key[16];
static char s_realm[128];
static uint8_t s_nonce[128];
static int s_nonceLength;

static int s_state;
static int s_tries;
static uint64_t s_sent;      /* the outstanding request's last transmission */
static uint64_t s_since;     /* allocated at, or failed at */
static uint64_t s_refreshed;
static int s_refreshing;
static uint8_t s_txid[12];
static uint32_t s_relayHost; /* network order */
static uint16_t s_relayPort;
static uint32_t s_mappedHost;
static uint16_t s_mappedPort;
static uint64_t s_bytesOut, s_bytesIn;
static uint64_t s_now;       /* of the last tick */
static int s_deleting;       /* a Refresh with lifetime 0 is out: an allocation from before is in the way */
static uint64_t s_holdUntil; /* no new Allocate before this: the server is still letting the old one go */
static int s_mismatches;     /* 437 answers in a row */

static struct {
  int used, bound, asking;
  uint32_t host;
  uint16_t port;
  uint16_t channel;
  uint64_t asked, boundAt, refusedAt;
  uint8_t txid[12];
} s_peers[PEERS];

extern uint32_t mkgp2pc_meet_random(void);

static void new_txid(uint8_t* txid, int slot) {
  uint32_t a = mkgp2pc_meet_random(), b = mkgp2pc_meet_random();
  memcpy(txid, "MKT", 3);
  txid[3] = (uint8_t)slot;
  memcpy(txid + 4, &a, 4);
  memcpy(txid + 8, &b, 4);
}

/* ---- messages --------------------------------------------------------------------- */

typedef struct {
  uint8_t d[1400];
  int n;
} Msg;

static void msg_start(Msg* m, int type, const uint8_t* txid) {
  memset(m->d, 0, 20);
  m->d[0] = (uint8_t)(type >> 8);
  m->d[1] = (uint8_t)type;
  m->d[4] = COOKIE_0;
  m->d[5] = COOKIE_1;
  m->d[6] = COOKIE_2;
  m->d[7] = COOKIE_3;
  memcpy(m->d + 8, txid, 12);
  m->n = 20;
}

static void msg_length(Msg* m, int length) {
  m->d[2] = (uint8_t)(length >> 8);
  m->d[3] = (uint8_t)length;
}

static void msg_add(Msg* m, int type, const void* value, int size) {
  if (m->n + 4 + ((size + 3) & ~3) > (int)sizeof(m->d)) {
    return;
  }
  m->d[m->n] = (uint8_t)(type >> 8);
  m->d[m->n + 1] = (uint8_t)type;
  m->d[m->n + 2] = (uint8_t)(size >> 8);
  m->d[m->n + 3] = (uint8_t)size;
  memcpy(m->d + m->n + 4, value, (size_t)size);
  memset(m->d + m->n + 4 + size, 0, (size_t)(((size + 3) & ~3) - size));
  m->n += 4 + ((size + 3) & ~3);
  msg_length(m, m->n - 20);
}

static void msg_add32(Msg* m, int type, uint32_t value) {
  uint8_t v[4] = {(uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value};
  msg_add(m, type, v, 4);
}

static void msg_add_peer(Msg* m, uint32_t host, uint16_t port) { /* XOR-PEER-ADDRESS */
  uint8_t v[8];
  v[0] = 0;
  v[1] = 1;
  memcpy(v + 2, &port, 2);
  memcpy(v + 4, &host, 4);
  v[2] ^= COOKIE_0;
  v[3] ^= COOKIE_1;
  v[4] ^= COOKIE_0;
  v[5] ^= COOKIE_1;
  v[6] ^= COOKIE_2;
  v[7] ^= COOKIE_3;
  msg_add(m, 0x0012, v, 8);
}

/* USERNAME, REALM, NONCE, MESSAGE-INTEGRITY and FINGERPRINT, once a 401 has
 * named the realm and the nonce. */
static void msg_sign(Msg* m) {
  uint8_t mac[20];
  uint32_t crc;
  if (s_nonceLength > 0) {
    msg_add(m, 0x0006, s_user, (int)strlen(s_user));
    msg_add(m, 0x0014, s_realm, (int)strlen(s_realm));
    msg_add(m, 0x0015, s_nonce, s_nonceLength);
    msg_length(m, m->n - 20 + 24);
    hmac_sha1(s_key, 16, m->d, (size_t)m->n, mac);
    msg_add(m, 0x0008, mac, 20);
  }
  msg_length(m, m->n - 20 + 8);
  crc = crc32(m->d, (size_t)m->n) ^ 0x5354554Eu;
  msg_add32(m, 0x8028, crc);
}

static void send_raw(uintptr_t socket_, const uint8_t* d, int n) {
#ifdef _WIN32
  sendto((SOCKET)socket_, (const char*)d, n, 0, (const struct sockaddr*)&s_server, sizeof(s_server));
#else
  sendto((int)socket_, d, (size_t)n, 0, (const struct sockaddr*)&s_server, sizeof(s_server));
#endif
}

static void send_allocate(uintptr_t socket_, uint64_t now) {
  Msg m;
  if (s_refreshing) {
    msg_start(&m, 0x0004, s_txid); /* Refresh */
    msg_add32(&m, 0x000D, s_deleting ? 0 : LIFETIME_S);
  } else {
    msg_start(&m, 0x0003, s_txid); /* Allocate */
    msg_add32(&m, 0x0019, 17u << 24); /* REQUESTED-TRANSPORT: UDP */
    msg_add32(&m, 0x000D, LIFETIME_S);
  }
  msg_sign(&m);
  send_raw(socket_, m.d, m.n);
  s_sent = now;
}

static void send_bind(uintptr_t socket_, int k, uint64_t now) {
  Msg m;
  if (!s_peers[k].asking) {
    new_txid(s_peers[k].txid, 1 + k);
    s_peers[k].asking = 1;
  }
  msg_start(&m, 0x0009, s_peers[k].txid); /* ChannelBind */
  msg_add32(&m, 0x000C, (uint32_t)s_peers[k].channel << 16);
  msg_add_peer(&m, s_peers[k].host, s_peers[k].port);
  msg_sign(&m);
  send_raw(socket_, m.d, m.n);
  s_peers[k].asked = now;
}

/* ---- the interface ---------------------------------------------------------------- */

void mkgp2pc_relay_offer(const struct sockaddr_in* server, const char* user, const char* pass) {
  int same = s_serverKnown && memcmp(&s_server.sin_addr, &server->sin_addr, 4) == 0 && s_server.sin_port == server->sin_port &&
             strcmp(user, s_user) == 0 && strcmp(pass, s_pass) == 0;
  if (same) {
    return;
  }
  s_server = *server;
  s_serverKnown = 1;
  snprintf(s_user, sizeof(s_user), "%s", user);
  snprintf(s_pass, sizeof(s_pass), "%s", pass);
  s_nonceLength = 0;
  s_realm[0] = 0;
  if (s_state == FAILED) {
    s_state = IDLE; /* new credentials: try again */
  }
}

int mkgp2pc_relay_address(uint32_t* host, uint16_t* port) {
  if (s_state != ALLOCATED) {
    return 0;
  }
  *host = s_relayHost;
  *port = s_relayPort;
  return 1;
}

int mkgp2pc_relay_failed(void) { return s_state == FAILED; }

void mkgp2pc_relay_reset(void) {
  s_state = IDLE;
  memset(s_peers, 0, sizeof(s_peers));
}

void mkgp2pc_relay_tick(uintptr_t socket_, int wanted, uint64_t now) {
  s_now = now;
  if (!wanted || !s_serverKnown || s_user[0] == 0) {
    return;
  }
  switch (s_state) {
  case IDLE:
    if (now < s_holdUntil) {
      break;
    }
    s_state = ALLOCATING;
    s_tries = 0;
    s_refreshing = 0;
    s_deleting = 0;
    new_txid(s_txid, 0);
    fprintf(stderr, "link: relay: asking %s:%u for an address\n", inet_ntoa(s_server.sin_addr), (unsigned)ntohs(s_server.sin_port));
    send_allocate(socket_, now);
    break;
  case ALLOCATING:
    if (now - s_sent >= 1000) {
      if (++s_tries >= 8) {
        fprintf(stderr, "link: relay: no answer from the relay server\n");
        s_state = FAILED;
        s_since = now;
      } else {
        send_allocate(socket_, now);
      }
    }
    break;
  case ALLOCATED:
    if (!s_refreshing && now - s_refreshed >= LIFETIME_S * 1000u / 2) {
      s_refreshing = 1;
      s_tries = 0;
      new_txid(s_txid, 0);
      send_allocate(socket_, now);
    } else if (s_refreshing && now - s_sent >= 1000) {
      if (++s_tries >= 10) {
        s_refreshing = 0;
        s_refreshed = now; /* try again later; the allocation may still be there */
      } else {
        send_allocate(socket_, now);
      }
    }
    for (int k = 0; k < PEERS; k++) {
      if (!s_peers[k].used || (s_peers[k].refusedAt != 0 && now - s_peers[k].refusedAt < 30000)) {
        continue;
      }
      if (s_peers[k].asking ? now - s_peers[k].asked >= 1000 : !s_peers[k].bound || now - s_peers[k].boundAt >= BIND_EVERY_MS) {
        send_bind(socket_, k, now);
      }
    }
    break;
  case FAILED:
    if (now - s_since >= 30000) { /* the server may be back, or have new credentials */
      s_state = IDLE;
    }
    break;
  }
}

int mkgp2pc_relay_send(uintptr_t socket_, const uint8_t* d, int n, const struct sockaddr_in* to) {
  uint8_t frame[4 + 1500];
  int k, free_ = -1;
  if (s_state != ALLOCATED || n > 1500) {
    return 0;
  }
  for (k = 0; k < PEERS; k++) {
    if (s_peers[k].used && s_peers[k].host == to->sin_addr.s_addr && s_peers[k].port == to->sin_port) {
      break;
    }
    if (!s_peers[k].used && free_ < 0) {
      free_ = k;
    }
  }
  if (k == PEERS) {
    if (free_ < 0) { /* the oldest one goes */
      free_ = 0;
      for (int i = 1; i < PEERS; i++) {
        if (s_peers[i].asked < s_peers[free_].asked) {
          free_ = i;
        }
      }
    }
    k = free_;
    memset(&s_peers[k], 0, sizeof(s_peers[k]));
    s_peers[k].used = 1;
    s_peers[k].host = to->sin_addr.s_addr;
    s_peers[k].port = to->sin_port;
    s_peers[k].channel = (uint16_t)(0x4000 + k);
    send_bind(socket_, k, s_now);
  }
  if (!s_peers[k].bound) {
    return 1; /* dropped until the server knows the channel; the link repeats itself */
  }
  frame[0] = (uint8_t)(s_peers[k].channel >> 8);
  frame[1] = (uint8_t)s_peers[k].channel;
  frame[2] = (uint8_t)(n >> 8);
  frame[3] = (uint8_t)n;
  memcpy(frame + 4, d, (size_t)n);
  send_raw(socket_, frame, 4 + n);
  s_bytesOut += (uint64_t)n + 4;
  return 1;
}

static int error_code(const uint8_t* v, int size) { return size >= 4 ? (v[2] & 7) * 100 + v[3] : 0; }

static void read_address(const uint8_t* v, uint32_t* host, uint16_t* port) {
  uint8_t raw[6];
  memcpy(raw, v + 2, 6);
  raw[0] ^= COOKIE_0;
  raw[1] ^= COOKIE_1;
  raw[2] ^= COOKIE_0;
  raw[3] ^= COOKIE_1;
  raw[4] ^= COOKIE_2;
  raw[5] ^= COOKIE_3;
  memcpy(port, raw, 2);
  memcpy(host, raw + 2, 4);
}

static void control_input(const uint8_t* d, int n, uint64_t now) {
  int type = (d[0] << 8) | d[1], length = (d[2] << 8) | d[3], code = 0, slot = d[11];
  uint32_t relayHost = 0, mappedHost = 0;
  uint16_t relayPort = 0, mappedPort = 0;
  int lifetime = 0, gotNonce = 0;
  if (20 + length > n || memcmp(d + 8, "MKT", 3) != 0) {
    return;
  }
  for (int at = 20; at + 4 <= 20 + length;) {
    int a = (d[at] << 8) | d[at + 1], size = (d[at + 2] << 8) | d[at + 3];
    const uint8_t* v = d + at + 4;
    if (at + 4 + size > 20 + length) {
      break;
    }
    if (a == 0x0009) {
      code = error_code(v, size);
    } else if (a == 0x0014 && size < (int)sizeof(s_realm)) {
      memcpy(s_realm, v, (size_t)size);
      s_realm[size] = 0;
    } else if (a == 0x0015 && size <= (int)sizeof(s_nonce)) {
      memcpy(s_nonce, v, (size_t)size);
      s_nonceLength = size;
      gotNonce = 1;
    } else if (a == 0x0016 && size >= 8 && v[1] == 1) {
      read_address(v, &relayHost, &relayPort);
    } else if (a == 0x0020 && size >= 8 && v[1] == 1) {
      read_address(v, &mappedHost, &mappedPort);
    } else if (a == 0x000D && size == 4) {
      lifetime = (v[0] << 24) | (v[1] << 16) | (v[2] << 8) | v[3];
    }
    at += 4 + ((size + 3) & ~3);
  }
  if (gotNonce && s_realm[0] != 0) {
    char joined[512];
    snprintf(joined, sizeof(joined), "%s:%s:%s", s_user, s_realm, s_pass);
    md5((const uint8_t*)joined, strlen(joined), s_key);
  }
  if (slot == 0 && memcmp(d + 8, s_txid, 12) == 0) {
    if (type == 0x0103) { /* Allocate success */
      s_state = ALLOCATED;
      s_mismatches = 0;
      s_refreshing = 0;
      s_since = s_refreshed = now;
      s_relayHost = relayHost;
      s_relayPort = relayPort;
      s_mappedHost = mappedHost;
      s_mappedPort = mappedPort;
      fprintf(stderr, "link: relay: this cabinet is reached through the relay at %s:%u (for %d s)\n",
              inet_ntoa(*(struct in_addr*)&relayHost), (unsigned)ntohs(relayPort), lifetime);
    } else if (type == 0x0104 && s_deleting) { /* the old allocation is gone: a new one */
      /* A server may keep the address pair taken a little longer (coturn
       * answers 437 again for a while, and every Refresh with lifetime 0
       * starts that again): wait before the next Allocate, longer each
       * time, instead of asking every frame. */
      s_state = IDLE;
      s_holdUntil = now + (2000u << (s_mismatches < 4 ? s_mismatches : 4));
      s_mismatches++;
      fprintf(stderr, "link: relay: an earlier allocation of this cabinet was in the way; asking again in %u s\n",
              (unsigned)((s_holdUntil - now) / 1000));
    } else if (type == 0x0104) { /* Refresh success */
      s_refreshing = 0;
      s_refreshed = now;
    } else if (type == 0x0113 || type == 0x0114) {
      if ((code == 401 || code == 438) && gotNonce && s_tries < 6) {
        s_tries++;
        new_txid(s_txid, 0);
        s_sent = 0; /* again at once, now signed */
      } else if (type == 0x0113 && code == 437 && !s_deleting) { /* this port has one already, from an earlier try */
        s_refreshing = 1;
        s_deleting = 1;
        new_txid(s_txid, 0);
        s_sent = 0;
      } else if (type == 0x0114) {
        fprintf(stderr, "link: relay: the relay forgot this cabinet (error %d); asking again\n", code);
        mkgp2pc_relay_reset();
      } else {
        fprintf(stderr, "link: relay: refused (error %d%s%s)\n", code, code == 401 ? ", the credentials" : "",
                code == 486 ? ", too many allocations" : "");
        s_state = FAILED;
        s_since = now;
      }
    }
    return;
  }
  if (slot >= 1 && slot <= PEERS) {
    int k = slot - 1;
    if (!s_peers[k].used || memcmp(d + 8, s_peers[k].txid, 12) != 0) {
      return;
    }
    s_peers[k].asking = 0;
    if (type == 0x0109) {
      if (!s_peers[k].bound) {
        fprintf(stderr, "link: relay: datagrams to %s:%u go through the relay\n", inet_ntoa(*(struct in_addr*)&s_peers[k].host),
                (unsigned)ntohs(s_peers[k].port));
      }
      s_peers[k].bound = 1;
      s_peers[k].boundAt = now;
      s_peers[k].refusedAt = 0;
    } else if (type == 0x0119) {
      if ((code == 401 || code == 438) && gotNonce) {
        s_peers[k].asked = 0; /* again, signed with the new nonce */
      } else {
        fprintf(stderr, "link: relay: channel to %s:%u refused (error %d)\n", inet_ntoa(*(struct in_addr*)&s_peers[k].host),
                (unsigned)ntohs(s_peers[k].port), code);
        s_peers[k].bound = 0;
        s_peers[k].refusedAt = now; /* again in 30 s */
      }
    }
  }
}

int mkgp2pc_relay_input(uint8_t* d, int* n, struct sockaddr_in* from, uint64_t now) {
  if (!s_serverKnown || from->sin_addr.s_addr != s_server.sin_addr.s_addr || from->sin_port != s_server.sin_port || *n < 4) {
    return 0;
  }
  if ((d[0] & 0xC0) == 0x40) { /* ChannelData */
    int channel = (d[0] << 8) | d[1], length = (d[2] << 8) | d[3], k = channel - 0x4000;
    if (k < 0 || k >= PEERS || !s_peers[k].used || 4 + length > *n) {
      return 1;
    }
    memmove(d, d + 4, (size_t)length);
    *n = length;
    from->sin_addr.s_addr = s_peers[k].host;
    from->sin_port = s_peers[k].port;
    s_bytesIn += (uint64_t)length + 4;
    return 2;
  }
  if (*n >= 20 && d[4] == COOKIE_0 && d[5] == COOKIE_1 && d[6] == COOKIE_2 && d[7] == COOKIE_3) {
    int type = (d[0] << 8) | d[1], length = (d[2] << 8) | d[3];
    if (type == 0x0017) { /* Data indication: a peer without a channel yet */
      uint32_t host = 0;
      uint16_t port = 0;
      const uint8_t* data = NULL;
      int size = 0;
      for (int at = 20; at + 4 <= 20 + length && 20 + length <= *n;) {
        int a = (d[at] << 8) | d[at + 1], s = (d[at + 2] << 8) | d[at + 3];
        if (at + 4 + s > 20 + length) {
          break;
        }
        if (a == 0x0012 && s >= 8) {
          read_address(d + at + 4, &host, &port);
        } else if (a == 0x0013) {
          data = d + at + 4;
          size = s;
        }
        at += 4 + ((s + 3) & ~3);
      }
      if (data == NULL || host == 0) {
        return 1;
      }
      memmove(d, data, (size_t)size);
      *n = size;
      from->sin_addr.s_addr = host;
      from->sin_port = port;
      return 2;
    }
    control_input(d, *n, now);
  }
  return 1;
}

void mkgp2pc_relay_traffic(uint64_t* out, uint64_t* in) {
  *out = s_bytesOut;
  *in = s_bytesIn;
}
