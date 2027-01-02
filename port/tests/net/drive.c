/* The cabinet link (netlink.c, netmeet.c, netrelay.c) without the game:
 * port/tools/net_check.py builds this and starts two of it.
 *
 *   drive SECONDS
 *
 * Boots like the game does (the number of MKGP2PC_PCB_ID, or the one the
 * room's server gives), gives the network board its address and then, 60
 * times a second, does what the game does with a link: cabinet 1 listens,
 * the other one connects, both send a message of changing length and read
 * all there is. Every byte follows from its place in the stream, so a lost,
 * doubled or changed one shows. A link that ends is made again. Printed for
 * every second: "at S sent N got N"; at the end the counts and the longest
 * time without anything received while linked. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#include <mkgp2pc/triforce.h>

void mkgp2pc_boot_cabinet(signed char* id);

/* of the game and of the parts not linked here */
const char mkgp2pc_build_id[] = "net_check";
static uint8_t s_board[0x20000]; /* the network board's memory */
void mkgp2pc_mediaboard_load(uint32_t at, uint8_t* out, uint32_t n) { memcpy(out, s_board + at, n); }
void mkgp2pc_mediaboard_store(uint32_t at, const uint8_t* in, uint32_t n) { memcpy(s_board + at, in, n); }
int mkgp2pc_camera_enabled(void) { return 0; }
void mkgp2pc_camera_request(void) {}
const uint8_t* mkgp2pc_camera_reply(uint32_t* n) { return *n = 0, NULL; }
void* DVDGetFSTLocation(void) { return NULL; }
void* RingBuffer_GetKartSlot__Fi(int kart) { return (void)kart, NULL; }
int mkgp2pc_journal_playing(void) { return 0; } /* linkjournal.c: nothing is kept here */
uint64_t mkgp2pc_journal_answer(int tag, uint64_t value) { return (void)tag, value; }
volatile int mkgp2pc_full_speed; /* port/platform/debug/control.c */
void mkgp2pc_race_tally(int slot, int what) { (void)slot, (void)what; } /* port/platform/debug/debug.c */
void mkgp2pc_race_tally_add(int slot, int what, int n) { (void)slot, (void)what, (void)n; }
int mkgp2pc_car_replay_hit(void* car, int id) { return (void)car, (void)id, 0; } /* car.cpp's patch */
int mkgp2pc_car_credit_code(int thrower, int category, int kind) { return (void)thrower, (void)category, (void)kind, 0; }
void mkgp2pc_car_credit(int thrower, int victim, int code) { (void)thrower, (void)victim, (void)code; }
int mkgp2pc_car_box_roulette(int kart) { return (void)kart, 1; }
int mkgp2pc_car_use_refusal(int kart) { return (void)kart, 0; }
void* g_carObjects[4];
unsigned char g_namCam[0x400], g_isCommHost[8], g_pcbBroadcastSlot[0x400], g_raceTimeRemaining[8], g_syncTarget[8], g_vsMyPcb[8];

static uint64_t now_ms(void) {
#ifdef _WIN32
  return GetTickCount64();
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}
static void frame_wait(void) {
#ifdef _WIN32
  Sleep(15);
#else
  struct timespec ts = {0, 16000000};
  nanosleep(&ts, NULL);
#endif
}

enum { ACCEPT = 0x104, BIND = 0x204, CLOSE = 0x304, CONNECT = 0x404, LISTEN = 0x804, RECV = 0x904, SEND = 0xA04, MAKE = 0xB04,
       TIMEOUTS = 0x1004, LAST_ERROR = 0x1104, MY_IP = 0x1504 };
enum { TEXT = 0x100, WHERE = 0x200, DATA = 0x1000, DATA_SIZE = 0x8000, GAME_PORT = 5000, WOULD_BLOCK = 35 };

static uint32_t s_arg[8];
static int s_answer; /* of the last command */
static int32_t answer(uint32_t v) { return (int32_t)(v << 24 | (v << 8 & 0xFF0000) | (v >> 8 & 0xFF00) | v >> 24); }
/* 0: it is not finished */
static int command(int cmd, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
  uint32_t r = 0;
  memset(s_arg, 0, sizeof(s_arg));
  s_arg[0] = a, s_arg[1] = b, s_arg[2] = c, s_arg[3] = d;
  int state = mkgp2pc_netlink_command((uint16_t)cmd, s_arg, &r);
  s_answer = answer(r);
  return state != MKGP2PC_NETLINK_LATER;
}
static int call(int cmd, uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return command(cmd, a, b, c, d) ? s_answer : -99; }
static int poll(int cmd, uint32_t a) {
  uint32_t r = 0;
  memset(s_arg, 0, sizeof(s_arg));
  s_arg[0] = a;
  int state = mkgp2pc_netlink_poll((uint16_t)cmd, s_arg, &r);
  s_answer = answer(r);
  return state != MKGP2PC_NETLINK_LATER;
}
static void address(int cabinet) {
  const uint16_t port = GAME_PORT;
  uint8_t a[8] = {8, 2, 0, 0, 192, 168, 29, (uint8_t)(149 + cabinet)};
  memcpy(a + 2, &port, 2);
  memcpy(s_board + WHERE, a, 8);
}
static uint8_t byte_at(int from, uint32_t i) { return (uint8_t)((i * 2654435761u) >> 23 ^ i ^ (uint32_t)from * 57); }

int main(int argc, char** argv) {
  const double seconds = argc > 1 ? atof(argv[1]) : 10;
  signed char id = 1;
  setvbuf(stdout, NULL, _IONBF, 0);
  setvbuf(stderr, NULL, _IONBF, 0);
  uint64_t began = now_ms();
  mkgp2pc_boot_cabinet(&id);
  printf("cabinet %d after %u ms\n", id, (unsigned)(now_ms() - began));
  int n = sprintf((char*)s_board + TEXT, "192.168.29.%d", 149 + id);
  if (call(MY_IP, TEXT, (uint32_t)n + 1, 0, 0) != 0 || !mkgp2pc_netlink_address_ok()) {
    printf("no address\n");
    return 1;
  }
  int waiting = -1, asking = 0, link = -1, other = id == 1 ? 2 : 1; /* `waiting`: the socket that listens or connects */
  int links = 0, wrong = 0, said = 0;
  uint32_t out = 0, in = 0;
  uint64_t sent = 0, got = 0, last = 0, gap = 0, frame = 0, later = 0;
  began = now_ms();
  for (;;) {
    const uint64_t now = now_ms();
    if (now - began > (uint64_t)(seconds * 1000)) {
      break;
    }
    mkgp2pc_netlink_tick();
    if (link < 0 && now >= later) {
      if (waiting < 0) {
        waiting = call(MAKE, 2, 1, 0, 0);
        call(TIMEOUTS, (uint32_t)waiting, 3000, 3000, 3000);
        address(id == 1 ? id : other);
        if (id == 1) {
          call(BIND, (uint32_t)waiting, WHERE, 8, 0);
          call(LISTEN, (uint32_t)waiting, 4, 0, 0);
        }
        asking = 0;
      }
      if (!asking) {
        command(id == 1 ? ACCEPT : CONNECT, (uint32_t)waiting, id == 1 ? 0 : WHERE, 0, 0);
        asking = 1;
      } else if (poll(id == 1 ? ACCEPT : CONNECT, (uint32_t)waiting)) {
        asking = 0;
        if (s_answer >= 0) {
          link = id == 1 ? s_answer : waiting;
          links++;
          out = in = 0;
          last = now;
          printf("linked after %u ms\n", (unsigned)(now - began));
        } else if (id != 1) {
          call(CLOSE, (uint32_t)waiting, 0, 0, 0);
          waiting = -1;
          later = now + 200;
        }
      }
    }
    if (link >= 0) {
      const uint32_t length = 200 + (uint32_t)(frame * 7919 % 1800); /* a race's frame, or a card */
      for (uint32_t i = 0; i < length; i++) {
        s_board[DATA + i] = byte_at(id, out + i);
      }
      int r = call(SEND, (uint32_t)link, DATA, length, 0);
      if (r > 0) {
        out += (uint32_t)r, sent += (uint32_t)r;
      }
      while ((r = call(RECV, (uint32_t)link, DATA, DATA_SIZE, 0)) > 0) {
        for (int i = 0; i < r; i++) {
          wrong += s_board[DATA + i] != byte_at(other, in + (uint32_t)i);
        }
        in += (uint32_t)r, got += (uint32_t)r;
        if (now - last > gap) {
          gap = now - last;
        }
        last = now;
      }
      if (r == 0 || call(LAST_ERROR, (uint32_t)link, 0, 0, 0) != WOULD_BLOCK) {
        printf("link ended after %u ms\n", (unsigned)(now - began));
        call(CLOSE, (uint32_t)link, 0, 0, 0);
        if (link == waiting) {
          waiting = -1;
        }
        link = -1;
        later = now + 200;
      }
    }
    if ((int)((now - began) / 1000) != said) {
      said = (int)((now - began) / 1000);
      printf("at %d sent %u got %u\n", said, (unsigned)sent, (unsigned)got);
    }
    frame++;
    frame_wait();
  }
  printf("end: links %d sent %u got %u wrong %d gap %u\n", links, (unsigned)sent, (unsigned)got, wrong, (unsigned)gap);
  return 0;
}
