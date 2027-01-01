/*
 * A copy of a dump or crash folder to hand to somebody else, without the
 * photos and the names (docs/port/crash_trail.md, "A copy to hand on").
 *
 *   mkgp2-gfx.exe --share <folder>      (the settings program's 控えを作る)
 *
 * makes <folder>_share next to it:
 *   - stacks.txt, state.txt, input.txt, memory.txt, symbols.txt.gz and the
 *     drawing commands (gx_fifo*.bin.gz) as they are, and the log (gfx.log
 *     of the folder the game runs in); in the texts the user's folder, the
 *     account's name and network addresses are replaced;
 *   - card_start.bin with the card's name replaced by ＡＢＣＤＥ letters in its pattern (the sum
 *     made right again);
 *   - backup_start.bin with the time attack records' names and the last
 *     card's name replaced (the records' sums and the file's CRC made right);
 *   - trail.bin without what the link wrote into the board's memory (the
 *     other players' photos, names and karts, the camera's pictures): the
 *     link journal keeps its answers and questions only.
 * Left out: the memory (mem1.bin.gz, image.bin.gz, crash.dmp) and the
 * pictures of the screen (frame.png, frame_small.jpg), which show or hold
 * all of it.
 *
 * A playback of the copy comes out as the original's as long as nothing of
 * the link's data was needed: a game without the link does (names do not
 * steer the game); a linked one goes apart where the link's first data came
 * in (the entry).
 */
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0755)
#endif

static uint8_t* read_all(const char* path, long* n) {
  FILE* f = fopen(path, "rb");
  uint8_t* p = NULL;
  *n = -1;
  if (f == NULL) {
    return NULL;
  }
  if (fseek(f, 0, SEEK_END) == 0) {
    const long size = ftell(f);
    if (size >= 0 && fseek(f, 0, SEEK_SET) == 0 && (p = (uint8_t*)malloc((size_t)size + 1)) != NULL) {
      if (fread(p, 1, (size_t)size, f) == (size_t)size) {
        *n = size;
        p[size] = 0;
      } else {
        free(p);
        p = NULL;
      }
    }
  }
  fclose(f);
  return p;
}
static int write_all(const char* path, const uint8_t* p, long n) {
  FILE* f = fopen(path, "wb");
  if (f == NULL) {
    return 0;
  }
  const int ok = fwrite(p, 1, (size_t)n, f) == (size_t)n;
  return fclose(f) == 0 && ok;
}

/* ---- texts: the user's folder, the account, addresses ---- */
static char* replace_all(char* text, const char* what, const char* with) {
  const size_t a = strlen(what), b = strlen(with);
  if (a == 0) {
    return text;
  }
  size_t count = 0;
  for (const char* p = text; (p = strstr(p, what)) != NULL; p += a) {
    count++;
  }
  if (count == 0) {
    return text;
  }
  char* out = (char*)malloc(strlen(text) + count * (b > a ? b - a : 0) + 1);
  if (out == NULL) {
    return text;
  }
  char* o = out;
  for (const char* p = text;;) {
    const char* q = strstr(p, what);
    if (q == NULL) {
      strcpy(o, p);
      break;
    }
    memcpy(o, p, (size_t)(q - p));
    o += q - p;
    memcpy(o, with, b);
    o += b;
    p = q + a;
  }
  free(text);
  return out;
}
/* Dotted IPv4 addresses other than this machine's loopback and the
 * cabinets' own network inside the game (192.168.29.x). */
static void hide_addresses(char* text) {
  for (char* p = text; *p != 0; p++) {
    if (!isdigit((unsigned char)*p) || (p > text && (isdigit((unsigned char)p[-1]) || p[-1] == '.'))) {
      continue;
    }
    unsigned v[4];
    int used = 0;
    if (sscanf(p, "%3u.%3u.%3u.%3u%n", &v[0], &v[1], &v[2], &v[3], &used) != 4 || used < 7 || v[0] > 255 ||
        v[1] > 255 || v[2] > 255 || v[3] > 255 || isdigit((unsigned char)p[used]) || p[used] == '.') {
      continue;
    }
    if (v[0] == 127 || (v[0] == 0 && v[1] == 0) || (v[0] == 192 && v[1] == 168 && v[2] == 29)) {
      p += used - 1;
      continue;
    }
    for (int i = 0; i < used; i++) {
      if (isdigit((unsigned char)p[i])) {
        p[i] = 'x';
      }
    }
    p += used - 1;
  }
}
static int copy_text(const char* from, const char* to) {
  long n;
  char* text = (char*)read_all(from, &n);
  if (text == NULL) {
    return 0;
  }
  text[n] = 0;
  const char* home = getenv("USERPROFILE");
  if (home == NULL || home[0] == 0) {
    home = getenv("HOME");
  }
  if (home != NULL && strlen(home) > 3) {
    text = replace_all(text, home, "%USERPROFILE%");
    /* the same with the other slashes (paths the game wrote itself) */
    char other[512];
    snprintf(other, sizeof(other), "%s", home);
    for (char* p = other; *p != 0; p++) {
      *p = *p == '\\' ? '/' : *p == '/' ? '\\' : *p;
    }
    text = replace_all(text, other, "%USERPROFILE%");
  }
  const char* user = getenv("USERNAME");
  if (user == NULL || user[0] == 0) {
    user = getenv("USER");
  }
  if (user != NULL && strlen(user) >= 3) {
    text = replace_all(text, user, "<user>");
  }
  hide_addresses(text);
  const int ok = write_all(to, (const uint8_t*)text, (long)strlen(text));
  free(text);
  return ok;
}
static int copy_file(const char* from, const char* to) {
  long n;
  uint8_t* p = read_all(from, &n);
  if (p == NULL) {
    return 0;
  }
  const int ok = write_all(to, p, n);
  free(p);
  return ok;
}

/* ---- the card: NAME, five 8-bit codes from bit 44 (every version) ---- */
static void card_put(uint8_t* card, int bit, int width, unsigned v) {
  for (int i = 0; i < width; i++) {
    const int b = bit + width - 1 - i;
    if (v >> i & 1) {
      card[b >> 3] |= (uint8_t)(0x80 >> (b & 7));
    } else {
      card[b >> 3] &= (uint8_t) ~(0x80 >> (b & 7));
    }
  }
}
static unsigned card_get(const uint8_t* card, int bit, int width) {
  unsigned v = 0;
  for (int i = 0; i < width; i++) {
    const int b = bit + i;
    v = v << 1 | (card[b >> 3] >> (7 - (b & 7)) & 1);
  }
  return v;
}
/* The name becomes ＡＢＣＤＥ in the pattern of the old one: the same
 * length, the same letters where the old one repeated one (テスト -> ＡＢＣ,
 * ママ -> ＡＡ), spaces and the empty end as they were. A name of another
 * length makes the game read the disc a different number of times where the
 * card is read, and a playback of the copy goes out of step there. */
static int share_card(const char* from, const char* to) {
  long n;
  uint8_t* card = read_all(from, &n);
  if (card == NULL) {
    return 0;
  }
  int named = 0;
  for (int b = 44; b < 44 + 40; b++) {
    named |= n == 69 && (card[b >> 3] >> (7 - (b & 7)) & 1);
  }
  if (named && memcmp(card, "MKA", 3) == 0) { /* a card without a name keeps none */
    unsigned old[5], seen[5];
    int distinct = 0;
    for (int i = 0; i < 5; i++) {
      old[i] = card_get(card, 44 + 8 * i, 8);
    }
    for (int i = 0; i < 5; i++) {
      if (old[i] == 0 || old[i] == 1 || old[i] == 66) { /* empty, space, full-width space */
        continue;
      }
      int k = 0;
      while (k < distinct && seen[k] != old[i]) {
        k++;
      }
      if (k == distinct) {
        seen[distinct++] = old[i];
      }
      card_put(card, 44 + 8 * i, 8, 14 + (unsigned)k); /* Ａ = 14 in the card's letters */
    }
    unsigned sum = 0;
    for (int i = 0; i < 69; i++) {
      sum += i == 3 ? 0 : card[i];
    }
    card[3] = (uint8_t)sum;
  }
  const int ok = write_all(to, card, n);
  free(card);
  return ok ? 1 + named : 0;
}

/* ---- the backup memory (port/platform/triforce/baseboard.c: "MKGP2BKP",
 * version, CRC-32 big-endian, 0x10000 bytes). The game's record is found by
 * its ambackup header (id, words, sum; include/game/types/BackupData.h for
 * the offsets), in each of its copies. ---- */
static uint32_t crc32_of(const uint8_t* p, uint32_t n) {
  uint32_t c = 0xFFFFFFFFu;
  while (n-- != 0) {
    c ^= *p++;
    for (int k = 0; k < 8; k++) {
      c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
  }
  return ~c;
}
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
/* the course names the game fills an empty record with (Backup.cpp) */
static const uint16_t kDefaults[6][6] = {
    {0x826C, 0x8281, 0x8292, 0x8289, 0x828F}, {0x8263, 0x826A}, {0x8276, 0x8281, 0x8292, 0x8289, 0x828F},
    {0x826F, 0x8281, 0x8283}, {0x826A, 0x8268, 0x826D, 0x8266}, {0x826F, 0x8285, 0x8281, 0x8283, 0x8288},
};
static const uint16_t kName[6] = {0x826D, 0x8260, 0x826C, 0x8264}; /* ＮＡＭＥ */
static int hide_name(uint8_t* p) {
  uint16_t name[6];
  int any = 0;
  for (int i = 0; i < 6; i++) {
    name[i] = get16(p + 2 * i);
    any |= name[i] != 0;
  }
  if (!any) {
    return 0;
  }
  for (int d = 0; d < 6; d++) {
    if (memcmp(name, kDefaults[d], sizeof(name)) == 0) {
      return 0;
    }
  }
  for (int i = 0; i < 6; i++) {
    put16(p + 2 * i, kName[i]);
  }
  return 1;
}
enum { GAME_SIZE = 0x6A20, STORE = 0x10000, HEAD = 16 };
static int share_backup(const char* from, const char* to, int* names, int* records) {
  long n;
  uint8_t* file = read_all(from, &n);
  if (file == NULL) {
    return 0;
  }
  *names = -1;
  if (n == HEAD + STORE && memcmp(file, "MKGP2BKP", 8) == 0) {
    uint8_t* store = file + HEAD;
    *names = 0;
    *records = 0;
    for (uint32_t at = 0; at + 12 + GAME_SIZE <= STORE; at += 4) {
      uint8_t* data = store + at + 12;
      if (get16(store + at + 8) != GAME_SIZE / 4) {
        continue;
      }
      uint16_t sum = 0;
      for (uint32_t i = 0; i < GAME_SIZE; i++) {
        sum = (uint16_t)(sum + data[i]);
      }
      if (sum != get16(store + at + 10)) {
        continue;
      }
      ++*records;
      *names += hide_name(data + 0x64 + 0x2C); /* card.player.name */
      for (uint32_t r = 0; r < 2 * 9 * 2 * 2 * 10; r++) {
        *names += hide_name(data + 0x4E0 + 16 * r);
      }
      sum = 0;
      for (uint32_t i = 0; i < GAME_SIZE; i++) {
        sum = (uint16_t)(sum + data[i]);
      }
      put16(store + at + 10, sum);
      at += 12 + GAME_SIZE - 4;
    }
    const uint32_t crc = crc32_of(store, STORE);
    file[12] = (uint8_t)(crc >> 24), file[13] = (uint8_t)(crc >> 16), file[14] = (uint8_t)(crc >> 8), file[15] = (uint8_t)crc;
  }
  const int ok = write_all(to, file, n);
  free(file);
  return ok;
}

/* ---- the trail: the link journal without its blocks
 * (port/platform/triforce/linkjournal.c) ---- */
static int varint(const uint8_t* p, uint32_t n, uint32_t* at, uint64_t* v) {
  *v = 0;
  for (int shift = 0; *at < n && shift < 64; shift += 7) {
    const uint8_t b = p[(*at)++];
    *v |= (uint64_t)(b & 0x7f) << shift;
    if (!(b & 0x80)) {
      return 1;
    }
  }
  return 0;
}
static int share_trail(const char* from, const char* to, uint32_t* dropped) {
  long n;
  uint8_t* t = read_all(from, &n);
  *dropped = 0;
  if (t == NULL) {
    return 0;
  }
  uint32_t size[4];
  if (n < 24 || memcmp(t, "MKTRL3\0\0", 8) != 0) {
    const int ok = write_all(to, t, n); /* another format: as it is */
    free(t);
    return ok;
  }
  for (int k = 0; k < 4; k++) {
    size[k] = (uint32_t)t[8 + 4 * k] | (uint32_t)t[9 + 4 * k] << 8 | (uint32_t)t[10 + 4 * k] << 16 | (uint32_t)t[11 + 4 * k] << 24;
  }
  const uint32_t linkAt = 24 + size[0] + size[1] + size[2];
  if (linkAt > (uint32_t)n || size[3] > (uint32_t)n - linkAt) {
    free(t);
    return 0;
  }
  const uint8_t* log = t + linkAt;
  uint8_t* out = (uint8_t*)malloc(size[3] + 1);
  uint32_t at = 0, o = 0;
  while (out != NULL && at < size[3]) {
    const uint32_t start = at;
    const uint8_t kind = log[at++];
    uint64_t v, blocks, length;
    if (kind == 'Q') {
      at++;
      if (!varint(log, size[3], &at, &v)) {
        break;
      }
      memcpy(out + o, log + start, at - start);
      o += at - start;
      continue;
    }
    if (kind == 'a') {
      out[o++] = kind;
      continue;
    }
    if (kind != 'A' && kind != 'P') {
      break;
    }
    if (!varint(log, size[3], &at, &v) || at >= size[3]) {
      break;
    }
    at++; /* state */
    if (!varint(log, size[3], &at, &v) || !varint(log, size[3], &at, &blocks)) {
      break;
    }
    const uint32_t head = at;
    int ok = 1;
    for (uint64_t b = 0; ok && b < blocks; b++) {
      ok = varint(log, size[3], &at, &v) && varint(log, size[3], &at, &length);
      for (uint64_t done = 0, zeros, other; ok && done < length; done += zeros + other) {
        ok = varint(log, size[3], &at, &zeros) && varint(log, size[3], &at, &other) && zeros + other != 0 &&
             other <= size[3] - at;
        at += ok ? (uint32_t)other : 0;
      }
    }
    if (!ok) {
      at = start;
      break;
    }
    /* the entry up to its count of blocks, with 0 blocks */
    uint32_t countAt = head - 1;
    while (countAt > start && (log[countAt - 1] & 0x80)) {
      countAt--;
    }
    memcpy(out + o, log + start, countAt - start);
    o += countAt - start;
    out[o++] = 0;
    *dropped += (uint32_t)blocks;
  }
  int ok = out != NULL && at == size[3];
  if (ok) {
    for (int i = 0; i < 4; i++) {
      t[20 + i] = (uint8_t)(o >> (8 * i));
    }
    FILE* f = fopen(to, "wb");
    ok = f != NULL && fwrite(t, 1, linkAt, f) == linkAt && fwrite(out, 1, o, f) == o;
    ok = f != NULL && fclose(f) == 0 && ok;
  }
  free(out);
  free(t);
  return ok;
}

int mkgp2pc_share_copy(const char* folder) {
  char dir[1024], from[1200], to[1200];
  size_t len = strlen(folder);
  while (len > 1 && (folder[len - 1] == '/' || folder[len - 1] == '\\')) {
    len--;
  }
  snprintf(dir, sizeof(dir), "%.*s_share", (int)len, folder);
  if (make_dir(dir) != 0 && errno != EEXIST) {
    fprintf(stderr, "share: cannot make %s\n", dir);
    return 1;
  }
  int bad = 0;
  static const char* const texts[] = {"stacks.txt", "state.txt", "input.txt", "memory.txt"};
  for (int i = 0; i < 4; i++) {
    snprintf(from, sizeof(from), "%.*s/%s", (int)len, folder, texts[i]);
    snprintf(to, sizeof(to), "%s/%s", dir, texts[i]);
    copy_text(from, to);
  }
  static const char* const files[] = {"symbols.txt.gz", "gx_fifo.bin.gz", "gx_fifo_prev.bin.gz"};
  for (int i = 0; i < 3; i++) {
    snprintf(from, sizeof(from), "%.*s/%s", (int)len, folder, files[i]);
    snprintf(to, sizeof(to), "%s/%s", dir, files[i]);
    copy_file(from, to);
  }
  snprintf(to, sizeof(to), "%s/gfx.log", dir);
  copy_text("gfx.log", to);
  snprintf(from, sizeof(from), "%.*s/card_start.bin", (int)len, folder);
  snprintf(to, sizeof(to), "%s/card_start.bin", dir);
  const int card = share_card(from, to);
  int names = -1, records = 0;
  snprintf(from, sizeof(from), "%.*s/backup_start.bin", (int)len, folder);
  snprintf(to, sizeof(to), "%s/backup_start.bin", dir);
  share_backup(from, to, &names, &records);
  uint32_t dropped = 0;
  snprintf(from, sizeof(from), "%.*s/trail.bin", (int)len, folder);
  snprintf(to, sizeof(to), "%s/trail.bin", dir);
  FILE* probe = fopen(from, "rb");
  const int hasTrail = probe != NULL;
  if (probe != NULL) {
    fclose(probe);
    if (!share_trail(from, to, &dropped)) {
      fprintf(stderr, "share: trail.bin could not be read; left out\n");
      remove(to);
      bad = 1;
    }
  }
  char trailLine[96];
  if (!hasTrail) {
    snprintf(trailLine, sizeof(trailLine), "none");
  } else if (bad) {
    snprintf(trailLine, sizeof(trailLine), "could not be read, left out");
  } else {
    snprintf(trailLine, sizeof(trailLine), "blocks of the link's data taken out: %u", (unsigned)dropped);
  }
  snprintf(to, sizeof(to), "%s/share.txt", dir);
  FILE* f = fopen(to, "w");
  if (f != NULL) {
    fprintf(f,
            "A copy of %.*s without the photos and the names (docs/port/crash_trail.md, \"A copy to hand on\").\n"
            "Left out: mem1.bin.gz, image.bin.gz, crash.dmp, frame.png, frame_small.jpg.\n"
            "card_start.bin: %s.\n"
            "backup_start.bin: names replaced by NAME: %d (copies of the game's record: %d).\n"
            "trail.bin: %s.\n"
            "Texts: the user's folder, the account's name and network addresses replaced.\n",
            (int)len, folder, card == 2 ? "the name replaced by ABCDE letters" : card == 1 ? "no name on the card" : "none",
            names < 0 ? 0 : names, records,
            trailLine);
    fclose(f);
  }
  fprintf(stderr, "share: %s written (%d names, %u blocks of the link taken out)\n", dir, names < 0 ? 0 : names,
          (unsigned)dropped);
  printf("%s\n", dir);
  return bad;
}
