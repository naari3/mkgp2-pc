/* Steering drive board ("STR PCB") on the baseboard's serial port 0.
 *
 * Minimal stand-in, written from the game's side of the protocol
 * (src/game/StrPcbDevice.cpp): the game sends 10-byte packets (target position,
 * motor strength, effect) and reads 3-byte messages:
 *   "C01"  ready (idle)          "C06"  initialising (busy)
 *   "Exx"  error code xx; "E00" is "no error"
 *   'H' hi lo   current wheel position, 0..0x3FF, centre 0x1FF
 * It also gives up when nothing has arrived for a while.
 *
 * Output bit 0x80 of the I/O board starts and stops the motor. The game
 * raises it for a race (ForceRun), takes "C01" as "started" and only then
 * lets the strength of its commands grow from 0; it lowers the strength to
 * 0, drops the bit and takes "C06" as "stopped". This stand-in answers every
 * packet with "C01" while the bit is high. While it is low it says "C06"
 * once and then gives the wheel's position (the centre). It must not repeat
 * "C06": the bit goes out over the JVS bus a frame or more after the packet
 * that ForceRun causes, so the answer to that packet would still say
 * "stopped", the game would drop the bit again, and the strength would stay
 * at 1/60 for the whole race (as it did until 2026-12-31). All this is
 * inferred from the game's code alone, not from a real board; the wheel
 * never moves.
 *
 * A command packet: FF FF, position (14 bits, low byte first), motor
 * strength, 0, damper, 0, vibration (signed, -127..127, already scaled by
 * the test menu's steering power), 0. The vibration is kept for the
 * controller's rumble motors (port/gfx/input_pad.c); position, strength and
 * damper go to a wheel with force feedback when the player switches that on
 * (input_pad.c, force=; docs/port/controller.md, "Wheel force").
 */
#include <stdint.h>
#include <string.h>

#include <mkgp2pc/triforce.h>

static uint8_t s_rx[64];
static int s_rxLen;
static uint8_t s_tx[10];
static uint8_t s_last[10]; /* the last whole packet */
static int s_txCount;
static int s_vibration;
static unsigned s_packets;
static int s_enabled;
static int s_stopped; /* "C06" was said since the bit went low */

void mkgp2pc_jvs_outputs(uint8_t bits) {
  s_enabled = (bits & 0x80) != 0;
  if (s_enabled) {
    s_stopped = 0;
  }
}

void mkgp2pc_serial_write(int port, const uint8_t* data, int n) {
  if (port == 1) {
    mkgp2pc_card_serial_write(data, n);
    return;
  }
  if (port != 0) {
    return;
  }
  for (int i = 0; i < n; i++) {
    if (s_txCount < 2 && data[i] != 0xFF) {
      s_txCount = 0; /* not the start of a packet */
      continue;
    }
    s_tx[s_txCount++] = data[i];
    if (s_txCount < 10) {
      continue;
    }
    s_txCount = 0;
    memcpy(s_last, s_tx, sizeof(s_last));
    s_vibration = (int8_t)s_tx[8];
    s_packets++;
    if (s_rxLen + 3 <= (int)sizeof(s_rx)) {
      static const uint8_t centre[3] = {'H', 0x01, 0xFF};
      memcpy(&s_rx[s_rxLen], s_enabled ? (const uint8_t*)"C01" : s_stopped ? centre : (const uint8_t*)"C06", 3);
      s_stopped = !s_enabled;
      s_rxLen += 3;
    }
  }
}

unsigned mkgp2pc_wheel_force(MkgpWheelForce* out) {
  out->position = s_last[2] | ((s_last[3] & 0x3F) << 8);
  out->spring = s_last[4];
  out->damper = s_last[6];
  out->vibration = (int8_t)s_last[8];
  out->running = s_enabled;
  return s_packets;
}

unsigned mkgp2pc_wheel_vibration(int* level) {
  *level = s_vibration < 0 ? -s_vibration : s_vibration;
  return s_packets;
}

int mkgp2pc_serial_read(int port, uint8_t* out, int max) {
  if (port == 1) {
    return mkgp2pc_card_serial_read(out, max);
  }
  if (port != 0) {
    return 0;
  }
  int n = s_rxLen < max ? s_rxLen : max;
  memcpy(out, s_rx, (size_t)n);
  memmove(s_rx, &s_rx[n], (size_t)(s_rxLen - n));
  s_rxLen -= n;
  return n;
}
