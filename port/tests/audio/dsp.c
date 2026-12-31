/*
 * The DSP of the GameCube as an interpreter, for console_sound.c.
 *
 * The instruction set is the one DSP programs of the console are known to use
 * (the facts as Dolphin's documentation describes them; no code of it is
 * here). The program itself is read from main.dol by the caller.
 *
 * What cannot come from the disc is the DSP's own ROM:
 *  - five mixing routines MusyX calls there (0x80E7, 0x81F9, 0x8282, 0x845D
 *    and what they share) are written out in rom_call() from what the callers
 *    hand over and take back. How the ROM rounds is not known: at most one
 *    step of 1/32768 a voice;
 *  - the coefficient ROM (dsp_coef) is the caller's too.
 */
#include "dsp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint16_t dsp_coef[0x800];
unsigned long long dsp_steps;

static const DspEnv* env;
static uint16_t iram[0x1000], dram[0x1000], hw[0x100];
static uint16_t pc, ar[4], ix[4], wr[4], cr, sr;
static uint16_t stk[4][64];
static int sp[4];
static int64_t ac[2];       /* 40 bits, sign-extended */
static uint16_t axl[2], axh[2];
static uint16_t pl, pm, ph, pm2;
static uint32_t mail_in, mail_out;
static int mail_there, waiting, exception_due;

enum { SR_C = 1, SR_O = 2, SR_Z = 4, SR_S = 8, SR_AS32 = 16, SR_TB = 32, SR_LZ = 64, SR_IE = 0x200, SR_MUL1 = 0x2000, SR_40 = 0x4000, SR_U = 0x8000 };

static void stop(const char* what, unsigned v) {
  fprintf(stderr, "dsp: %s %04x at %04x\n", what, v, pc);
  exit(3);
}

/* ---- the sample port ---- */
static uint32_t addr32(int hi) { return (uint32_t)hw[hi] << 16 | hw[hi + 1]; }
static void set_addr32(int hi, uint32_t v) { hw[hi] = v >> 16, hw[hi + 1] = v; }
static uint8_t aram8(uint32_t a) { return env->aram[a & env->aram_mask]; }
static int32_t clamp16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
static uint16_t accelerator(void) {
  uint32_t cur = addr32(0xD8), end = addr32(0xD6);
  int32_t v;
  int format = hw[0xD1], idx = hw[0xDA] >> 4 & 7;
  int32_t c1 = (int16_t)hw[0xA0 + 2 * idx], c2 = (int16_t)hw[0xA1 + 2 * idx];
  int32_t y1 = (int16_t)hw[0xDB], y2 = (int16_t)hw[0xDC];
  if (format == 0) {
    int n = cur & 1 ? aram8(cur >> 1) & 15 : aram8(cur >> 1) >> 4;
    if (n > 7) n -= 16;
    v = clamp16((((int32_t)(1 << (hw[0xDA] & 15)) * n << 11) + 0x400 + c1 * y1 + c2 * y2) >> 11);
    cur++;
    if ((cur & 15) == 0) {
      hw[0xDA] = aram8(cur >> 1);
      cur += 2;
    }
  } else if (format == 0x0A) {
    v = (int16_t)(aram8(2 * cur) << 8 | aram8(2 * cur + 1));
    cur++;
  } else if (format == 0x19) {
    v = (int8_t)aram8(cur) * 256;
    cur++;
  } else {
    stop("sample format", format);
    v = 0;
  }
  hw[0xDC] = hw[0xDB], hw[0xDB] = v;
  /* one past the end: back to the loop, and the program is told */
  uint32_t past = end + 1;
  if (format == 0 && (past & 15) == 0) past += 2;
  if (cur == past) {
    cur = addr32(0xD4);
    exception_due = 1;
  }
  set_addr32(0xD8, cur);
  return v;
}

static void dma(uint16_t bytes) {
  uint8_t* m = env->main_mem(addr32(0xCE));
  uint16_t at = hw[0xCD];
  for (int i = 0; i < bytes / 2; i++, m += 2, at++) {
    if (hw[0xC9] & 2) {
      if (!(hw[0xC9] & 1)) iram[at & 0xFFF] = m[0] << 8 | m[1];
    } else if (hw[0xC9] & 1) {
      uint16_t v = dram[at & 0xFFF];
      m[0] = v >> 8, m[1] = v;
    } else {
      dram[at & 0xFFF] = m[0] << 8 | m[1];
    }
  }
}

static uint16_t rd(uint16_t a) {
  if (a < 0x1000) return dram[a];
  if (a < 0x1800) return dsp_coef[a - 0x1000];
  if (a >= 0xFF00) {
    int r = a & 0xFF;
    switch (r) {
    case 0xC9: case 0xFC: case 0xFD: return 0;
    case 0xFE: if (!mail_there) waiting = 1; return mail_there ? mail_in >> 16 | 0x8000 : 0;
    case 0xFF: mail_there = 0; return mail_in;
    case 0xDD: return accelerator();
    default: return hw[r];
    }
  }
  stop("read", a);
  return 0;
}
static void wrt(uint16_t a, uint16_t v) {
  if (a < 0x1000) { dram[a] = v; return; }
  if (a < 0xFF00) stop("write", a);
  int r = a & 0xFF;
  hw[r] = v;
  if (r == 0xCB) dma(v);
  if (r == 0xFD) mail_out = (uint32_t)hw[0xFC] << 16 | v;
}

/* ---- registers ---- */
static int64_t s40(int64_t v) { return (int64_t)((uint64_t)v << 24) >> 24; }
static int64_t prod(void) {
  int64_t low = (int64_t)(int8_t)ph << 32 | (uint32_t)(pm << 16 | pl);
  return s40(low + ((int64_t)pm2 << 16));
}
static void set_prod(int64_t v) { pl = v, pm = v >> 16, ph = v >> 32 & 0xFF, pm2 = 0; }
static uint16_t acm_out(int d) {
  if ((sr & SR_40) && ac[d] != (int32_t)ac[d]) return ac[d] > 0 ? 0x7FFF : 0x8000;
  return ac[d] >> 16;
}
static uint16_t pop(int s) {
  if (!sp[s]) stop("empty stack", s);
  return stk[s][--sp[s]];
}
static void push(int s, uint16_t v) {
  if (sp[s] == 64) stop("full stack", s);
  stk[s][sp[s]++] = v;
}
static uint16_t get(int r) {
  switch (r >> 2) {
  case 0: return ar[r & 3];
  case 1: return ix[r & 3];
  case 2: return wr[r & 3];
  case 3: return pop(r & 3);
  case 4: return r < 18 ? (uint16_t)(ac[r & 1] >> 32) : r == 18 ? cr : sr;
  case 5: return r == 20 ? pl : r == 21 ? pm : r == 22 ? ph : pm2;
  case 6: return r < 26 ? axl[r & 1] : axh[r & 1];
  default: return r < 30 ? (uint16_t)ac[r & 1] : acm_out(r & 1);
  }
}
static void set(int r, uint16_t v) {
  int d = r & 1;
  switch (r >> 2) {
  case 0: ar[r & 3] = v; break;
  case 1: ix[r & 3] = v; break;
  case 2: wr[r & 3] = v; break;
  case 3: push(r & 3, v); break;
  case 4:
    if (r < 18) ac[d] = (int64_t)(int8_t)v << 32 | (uint32_t)ac[d];
    else if (r == 18) cr = v & 0xFF;
    else sr = v;
    break;
  case 5: if (r == 20) pl = v; else if (r == 21) pm = v; else if (r == 22) ph = v & 0xFF; else pm2 = v; break;
  case 6: if (r < 26) axl[d] = v; else axh[d] = v; break;
  default:
    if (r < 30) ac[d] = (ac[d] & ~(int64_t)0xFFFF) | v;
    else if (sr & SR_40) ac[d] = (int64_t)(int16_t)v * 65536;
    else ac[d] = s40((ac[d] & ~(int64_t)0xFFFF0000) | (int64_t)v << 16);
  }
}

/* ---- address registers, with their wrap ranges ---- */
static void step(int a, int32_t by) {
  uint32_t v = ar[a], w = wr[a], n;
  if (w == 0xFFFF) { ar[a] = v + by; return; }
  uint32_t m = (w | 1) << 1, u = (uint32_t)by;
  n = v + u;
  uint32_t carry = (n ^ v ^ u) & m;
  if (by >= 0) {
    if (carry > w) n -= w + 1;
  } else if ((((n + w + 1) ^ n) & carry) <= w) {
    n += w + 1;
  }
  ar[a] = n;
}
#define INC(a) step(a, 1)
#define DEC(a) step(a, -1)
#define ADDIX(a) step(a, (int16_t)ix[a])

/* ---- flags ---- */
static void flags(int64_t v, int c, int o) {
  sr &= ~0x3F;
  if (c) sr |= SR_C;
  if (o) sr |= SR_O | 0x80;
  if (!v) sr |= SR_Z;
  if (v < 0) sr |= SR_S;
  if (v != (int32_t)v) sr |= SR_AS32;
  int t = (int)(v >> 30) & 3;
  if (t == 0 || t == 3) sr |= SR_TB;
}
static int64_t add40(int64_t a, int64_t b) {
  int64_t r = s40(a + b);
  flags(r, (uint64_t)a > (uint64_t)r, ((a ^ r) & (b ^ r)) < 0);
  return r;
}
static int64_t sub40(int64_t a, int64_t b) {
  int64_t r = s40(a - b);
  flags(r, (uint64_t)a >= (uint64_t)r, ((a ^ b) & (a ^ r)) < 0);
  return r;
}
static void flags16(int d) {
  int16_t v = ac[d] >> 16;
  sr &= ~0x3F;
  if (!v) sr |= SR_Z;
  if (v < 0) sr |= SR_S;
  if (ac[d] != (int32_t)ac[d]) sr |= SR_AS32;
  int t = (uint16_t)v >> 14;
  if (t == 0 || t == 3) sr |= SR_TB;
}
static int cond(int c) {
  int lt = !!(sr & SR_O) ^ !!(sr & SR_S), z = !!(sr & SR_Z);
  switch (c) {
  case 0: return !lt;
  case 1: return lt;
  case 2: return !lt && !z;
  case 3: return lt || z;
  case 4: return !z;
  case 5: return z;
  case 6: return !(sr & SR_C);
  case 7: return !!(sr & SR_C);
  case 8: return !(sr & SR_AS32);
  case 9: return !!(sr & SR_AS32);
  case 12: return !(sr & SR_LZ);
  case 13: return !!(sr & SR_LZ);
  case 14: return !!(sr & SR_O);
  case 15: return 1;
  default: stop("condition", c); return 0;
  }
}

/* ---- the multiplier ---- */
/* su: 0 signed by signed; 1 x may be unsigned; 2 both may be (AX0.L by AX1.L) */
static int64_t mul(uint16_t x, uint16_t y, int ux, int uy) {
  int u = !!(sr & SR_U);
  int64_t p = (int64_t)(u && ux ? (int32_t)x : (int16_t)x) * (u && uy ? (int32_t)y : (int16_t)y);
  return sr & SR_MUL1 ? p : p * 2;
}
static int64_t round16(int64_t v) { return (v & 0x10000 ? v + 0x8000 : v + 0x7FFF) & ~(int64_t)0xFFFF; }

/* ---- the ROM's mixing routines ----
 * AR0 32 samples, AR1 the volume with its step a sample behind it, AR2 a
 * 32-bit sum of the mix (high word first), IX0 and IX1 the second channel's
 * samples and sum, whose volume follows the first one's. They leave the last
 * sample each channel got in AX0.L and AX1.H, for the fade when a voice is
 * cut. With a step the volume goes back to memory. */
static uint16_t mix(uint16_t src, uint16_t vol, uint16_t dst, int ramp) {
  int32_t v = (int16_t)rd(vol), step_ = ramp ? (int16_t)rd(vol + 1) : 0, last = 0;
  for (int i = 0; i < 32; i++, v += step_) {
    last = (int16_t)rd(src + i) * (int32_t)(int16_t)v >> 15;
    uint32_t sum = (uint32_t)rd(dst + 2 * i) << 16 | rd(dst + 2 * i + 1);
    sum += last;
    wrt(dst + 2 * i, sum >> 16), wrt(dst + 2 * i + 1, sum);
  }
  if (ramp) wrt(vol, v);
  return last;
}
static void rom_call(uint16_t to) {
  int ramp = to == 0x845D || to == 0x8282, two = to == 0x80E7 || to == 0x8282;
  if (!ramp && !two && to != 0x81F9) stop("ROM routine", to);
  uint16_t second = ar[1] + 2;
  axl[0] = mix(ar[0], ar[1], ar[2], ramp);
  if (two) axh[1] = mix(ix[0], second, ix[1], ramp);
}

/* ---- the second half of an instruction: a move next to the arithmetic ---- */
static int late_n, late_r[2];
static uint16_t late_v[2];
static void late(int r, uint16_t v) { late_r[late_n] = r, late_v[late_n++] = v; }
static void parallel(int e) {
  int a = e & 3;
  late_n = 0;
  if (e < 4) return;
  if (e < 8) { DEC(a); return; }
  if (e < 12) { INC(a); return; }
  if (e < 16) { ADDIX(a); return; }
  if (e < 32) { late(0x18 + (e >> 2 & 3), get(0x1C + a)); return; }
  if (e < 64) { wrt(ar[a], get(0x1C + (e >> 3 & 3))); if (e & 4) ADDIX(a); else INC(a); return; }
  if (e < 128) { late(0x18 + (e >> 3 & 7), rd(ar[a])); if (e & 4) ADDIX(a); else INC(a); return; }
  if (e < 0xC0) {
    int from = e & 2 ? 3 : 0;
    uint16_t v = get(0x1E + (e & 1));
    late(0x18 + (e >> 4 & 3), rd(ar[from]));
    wrt(ar[3 - from], v);
    if (e & 4) ADDIX(0); else INC(0);
    if (e & 8) ADDIX(3); else INC(3);
    return;
  }
  int x, y, other;
  if (a == 3) {
    other = e >> 4 & 1, x = 0x1A + (e >> 5 & 1), y = 0x18 + (e >> 5 & 1);
  } else {
    other = a, x = 0x18 + (e >> 5 & 1) * 2, y = 0x19 + (e >> 4 & 1) * 2;
  }
  uint16_t p = rd(ar[other]);
  /* both out of one 1 K block: the second port sees the first one's word */
  uint16_t q = ar[other] >> 10 == ar[3] >> 10 ? p : rd(ar[3]);
  late(x, p), late(y, q);
  if (e & 4) ADDIX(other); else INC(other);
  if (e & 8) ADDIX(3); else INC(3);
}

static int words(uint16_t o) {
  if ((o & 0xFFE0) == 0x60 || (o >= 0x80 && o < 0x100)) return 2;
  if (o >> 8 == 0x11 || o >> 8 == 0x16) return 2;
  if (o >> 9 == 1) {
    int k = o & 0xF0;
    if (!(o & 15) && (k == 0 || k == 0x20 || k == 0x40 || k == 0x60 || k == 0x80 || k == 0xA0 || k == 0xC0)) return 2;
    if (k == 0x90 || k == 0xB0) return 2;
  }
  return 1;
}

static void arith(uint16_t o) {
  int h = o >> 8, d = h & 1, k = h & 7;
  int64_t* A = &ac[d];
  switch (h >> 4) {
  case 3: {
    uint16_t m = *A >> 16, x = axh[h >> 1 & 1], v;
    if (o & 0x80) {
      if (h >> 1 == 0x19) v = ~m; else { stop("instruction", o); return; }
    } else switch (h >> 1 & 7) {
      case 0: case 1: v = m ^ x; break;
      case 2: case 3: v = m & x; break;
      case 4: case 5: v = m | x; break;
      case 6: v = m & (uint16_t)(ac[!d] >> 16); break;
      default: v = m | (uint16_t)(ac[!d] >> 16); break;
    }
    *A = (*A & ~(int64_t)0xFFFF0000) | (int64_t)v << 16;
    flags16(d);
    return;
  }
  case 4: case 5: case 6: {
    int s = h >> 1 & 7;
    int64_t v;
    if (s < 4) v = (int64_t)(int16_t)(s == 0 ? axl[0] : s == 1 ? axl[1] : s == 2 ? axh[0] : axh[1]) * 65536;
    else if (s < 6) v = (int32_t)((uint32_t)axh[s - 4] << 16 | axl[s - 4]);
    else v = s == 6 ? ac[!d] : prod();
    if (h >> 4 == 4) *A = add40(*A, v);
    else if (h >> 4 == 5) *A = sub40(*A, v);
    else *A = v, flags(v, 0, 0);
    return;
  }
  case 7:
    switch (h >> 1 & 7) {
    case 0: *A = add40(*A, axl[0]); return;
    case 1: *A = add40(*A, axl[1]); return;
    case 2: *A = add40(*A, 0x10000); return;
    case 3: *A = add40(*A, 1); return;
    case 4: *A = sub40(*A, 0x10000); return;
    case 5: *A = sub40(*A, 1); return;
    case 6: *A = s40(-*A), flags(*A, 0, 0); return;
    default: *A = s40(-prod()), flags(*A, 0, 0); return;
    }
  case 8:
    switch (h & 15) {
    case 0: case 8: return;
    case 1: ac[0] = 0, flags(0, 0, 0); return;
    case 9: ac[1] = 0, flags(0, 0, 0); return;
    case 2: sub40(ac[0], ac[1]); return;
    case 3: set_prod(mul(axh[0], axh[0], 0, 0)); return;
    case 4: pl = 0, pm = 0xFFF0, ph = 0xFF, pm2 = 0x10; return;
    case 5: flags(prod(), 0, 0); return;
    case 6: case 7: flags((int64_t)(int16_t)axh[d] * 65536, 0, 0); return;
    case 10: sr &= ~SR_MUL1; return;
    case 11: sr |= SR_MUL1; return;
    case 12: sr &= ~SR_U; return;
    case 13: sr |= SR_U; return;
    case 14: sr &= ~SR_40; return;
    default: sr |= SR_40; return;
    }
  case 14: {
    uint16_t x, y;
    if (h < 0xE8) x = h & 2 ? axh[0] : axl[0], y = h & 1 ? axh[1] : axl[1];
    else x = ac[h >> 1 & 1] >> 16, y = axh[h & 1];
    /* these four are always signed */
    int64_t p = (int64_t)(int16_t)x * (int16_t)y * (sr & SR_MUL1 ? 1 : 2);
    set_prod(h & 4 ? prod() - p : prod() + p);
    return;
  }
  case 15:
    switch (h >> 1 & 7) {
    case 0: *A = s40(*A * 65536), flags(*A, 0, 0); return;
    case 1: set_prod(prod() + (int64_t)(int16_t)axl[d] * (int16_t)axh[d] * (sr & SR_MUL1 ? 1 : 2)); return;
    case 2: *A = (int64_t)(((uint64_t)*A & 0xFFFFFFFFFFull) >> 16), flags(*A, 0, 0); return;
    case 3: set_prod(prod() - (int64_t)(int16_t)axl[d] * (int16_t)axh[d] * (sr & SR_MUL1 ? 1 : 2)); return;
    case 4: case 5: *A = s40(round16(prod()) + (int64_t)(int16_t)axh[h >> 1 & 1] * 65536), flags(*A, 0, 0); return;
    case 6: *A = s40(round16(*A)), flags(*A, 0, 0); return;
    default: *A = s40(round16(prod())), flags(*A, 0, 0); return;
    }
  }
  /* 9 to D: a product, and the one before it into an accumulator */
  if (k == 1) {
    int s = h >> 3 & 1;
    switch (h >> 4) {
    case 9: ac[s] >>= 16, flags(ac[s], 0, 0); return;
    case 10: if (ac[s] < 0) ac[s] = s40(-ac[s]); flags(ac[s], 0, 0); return;
    case 11: flags(ac[s], 0, 0); return;
    default: sub40(ac[h >> 4 & 1], (int64_t)(int16_t)axh[s] * 65536); return;
    }
  }
  int64_t next, old = prod();
  int s = h >> 3 & 1, t = h >> 4 & 1;
  if (h < 0xA0) next = mul(axl[s], axh[s], 1, 0);
  else if (h < 0xC0) next = mul(t ? axh[0] : axl[0], s ? axh[1] : axl[1], !t, !s);
  else next = mul(ac[t] >> 16, axh[s], 0, 0);
  if (k >= 6) *A = old, flags(*A, 0, 0);
  else if (k >= 4) *A = add40(*A, old);
  else if (k >= 2) *A = s40(round16(old)), flags(*A, 0, 0);
  set_prod(next);
}

static void run(void) {
  waiting = 0;
  while (!waiting) {
    if (exception_due && (sr & SR_IE)) {
      exception_due = 0;
      push(0, pc), push(1, sr);
      sr &= ~SR_IE;
      pc = 0x0A;
    }
    dsp_steps++;
    uint16_t here = pc, o = iram[pc & 0xFFF], n = iram[(pc + 1) & 0xFFF];
    int h = o >> 8, d = h & 1;
    pc += words(o);
    if (h >= 0x30) {
      parallel(h < 0x40 ? o & 0x7F : o & 0xFF);
      int ln = late_n;
      arith(o);
      for (int i = 0; i < ln; i++) set(late_r[i], late_v[i]);
    } else if (o < 0x20) {
      int a = o & 3;
      switch (o >> 2) {
      case 0: break;
      case 1: DEC(a); break;
      case 2: INC(a); break;
      case 3: step(a, -(int16_t)ix[a]); break;
      default: step(a, (int16_t)ix[o >> 2 & 3]); break;
      }
    } else if (o == 0x21) {
      return;
    } else if (o < 0x60 || h == 0x10) { /* LOOP */
      int count = h == 0x10 ? o & 0xFF : get(o & 31);
      if (!count) pc += words(iram[pc & 0xFFF]);
      else push(0, pc), push(2, pc), push(3, count);
    } else if (o < 0x80 || h == 0x11) { /* BLOOP */
      int count = h == 0x11 ? o & 0xFF : get(o & 31);
      if (!count) pc = n + words(iram[n & 0xFFF]);
      else push(0, pc), push(2, n), push(3, count);
    } else if (o < 0xA0) {
      set(o & 31, n);
    } else if (h == 0 && o >= 0xC0) {
      if (o < 0xE0) set(o & 31, rd(n)); else wrt(n, get(o & 31));
    } else if (h == 2 || h == 3) {
      int k = o & 0xF0;
      uint16_t m = ac[d] >> 16;
      if (k == 0x10) {
        int a = o & 3;
        set(0x1E + d, iram[ar[a] & 0xFFF]);
        switch (o >> 2 & 3) { case 1: DEC(a); break; case 2: INC(a); break; case 3: ADDIX(a); break; }
      } else if (k == 0x70) {
        if (!cond(o & 15)) pc += words(iram[pc & 0xFFF]);
      } else if (k == 0x90) {
        if (cond(o & 15)) pc = n;
      } else if (k == 0xB0) {
        if (cond(o & 15)) {
          if (n >= 0x8000) rom_call(n);
          else push(0, pc), pc = n;
        }
      } else if (k == 0xD0) {
        if (cond(o & 15)) { pc = pop(0); continue; }
      } else if (k == 0xF0) {
        sr = pop(1), pc = pop(0);
        continue;
      } else if (o & 15) {
        stop("instruction", o);
      } else switch (k) {
        case 0: ac[d] = add40(ac[d], (int64_t)(int16_t)n * 65536); break;
        case 0x20: case 0x40: case 0x60:
          m = k == 0x20 ? m ^ n : k == 0x40 ? m & n : m | n;
          ac[d] = (ac[d] & ~(int64_t)0xFFFF0000) | (int64_t)m << 16;
          flags16(d);
          break;
        case 0x80: sub40(ac[d], (int64_t)(int16_t)n * 65536); break;
        case 0xA0: sr = (m & n) == 0 ? sr | SR_LZ : sr & ~SR_LZ; break;
        case 0xC0: sr = (m & n) == n ? sr | SR_LZ : sr & ~SR_LZ; break;
        default: stop("instruction", o);
      }
    } else if (h == 4 || h == 5) {
      ac[d] = add40(ac[d], (int64_t)(int8_t)o * 65536);
    } else if (h == 6 || h == 7) {
      sub40(ac[d], (int64_t)(int8_t)o * 65536);
    } else if (h >= 8 && h < 16) {
      set(0x18 + h - 8, (int8_t)o);
    } else if (h == 0x12) {
      sr &= ~(1 << ((o & 7) + 6));
    } else if (h == 0x13) {
      sr |= 1 << ((o & 7) + 6);
    } else if (h == 0x14 || h == 0x15) {
      int c = o & 63;
      if (o & 64) c = 64 - c;
      switch (o >> 6 & 3) {
      case 0: case 2: ac[d] = s40((int64_t)((uint64_t)ac[d] << c)); break;
      case 1: ac[d] = (int64_t)(((uint64_t)ac[d] & 0xFFFFFFFFFFull) >> (c & 63)); break;
      default: ac[d] >>= c & 63; break;
      }
      flags(ac[d], 0, 0);
    } else if (h == 0x16) {
      wrt(0xFF00 | (o & 0xFF), n);
    } else if (h == 0x17) {
      if (cond(o & 15)) {
        uint16_t to = get(o >> 5 & 7);
        if (o & 16) push(0, pc);
        pc = to;
      }
    } else if (h < 0x1C) {
      int a = o >> 5 & 3, r = o & 31;
      if (o & 0x200) wrt(ar[a], get(r)); else set(r, rd(ar[a]));
      switch (o >> 7 & 3) { case 1: DEC(a); break; case 2: INC(a); break; case 3: ADDIX(a); break; }
    } else if (h < 0x20) {
      set(o >> 5 & 31, get(o & 31));
    } else if (h < 0x28) {
      set(0x18 + (h & 7), rd(cr << 8 | (o & 0xFF)));
    } else if (h >= 0x2C) {
      wrt(cr << 8 | (o & 0xFF), get(0x1C + (h & 3)));
    } else {
      wrt(cr << 8 | (o & 0xFF), ac[d] >> 32);
    }
    /* the end of a loop's last instruction */
    if (sp[2] && here == stk[2][sp[2] - 1] && !(h == 0x10 || h == 0x11 || (o >= 0x40 && o < 0x80 && h == 0))) {
      if (--stk[3][sp[3] - 1]) pc = stk[0][sp[0] - 1];
      else sp[0]--, sp[2]--, sp[3]--;
    }
  }
  /* the instruction that asked for mail is asked again */
}

void dsp_start(const DspEnv* e, const uint8_t* program, uint32_t bytes, uint16_t entry) {
  env = e;
  memset(iram, 0, sizeof iram), memset(dram, 0, sizeof dram), memset(hw, 0, sizeof hw);
  memset(sp, 0, sizeof sp);
  for (uint32_t i = 0; i + 1 < bytes; i += 2) iram[i / 2] = program[i] << 8 | program[i + 1];
  for (int i = 0; i < 4; i++) wr[i] = 0xFFFF;
  ac[0] = ac[1] = 0, sr = 0, cr = 0xFF, pc = entry;
  mail_there = exception_due = 0;
  run();
}
void dsp_mail(uint32_t m) {
  mail_in = m, mail_there = 1;
  run();
}
uint32_t dsp_sent(void) { return mail_out; }
