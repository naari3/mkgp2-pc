/*
 * Whether a file is the disc image this build is made for, from the first
 * bytes of the file, its file table and the head of its main.dol: three
 * small reads, nothing that makes a start with the right image slower.
 * Used by the settings program before it starts the game
 * (port/launcher/launcher.c) and by the game when it opens the image
 * (port/nogfx/dvd_min.c). Plain C, no system calls: the caller reads.
 *
 * The image is the one with main.dol SHA-1 ea30f3b1cd90b133ce9affa3ffe3bb26408e7e65
 * (mkgp2-decomp README). What is compared is not the whole file (another
 * dump may lay the files out in other places) but:
 *  - the file table: names, folders and lengths, not where the files lie;
 *  - the 0x100-byte header of main.dol (section sizes and addresses, entry);
 *  - the contents of every file, only while the game runs, in the
 *    background (disc_content_*; port/nogfx/dvd_min.c, warm_main).
 * port/tests/disc/disc_print.c prints the three numbers of an image.
 */
#ifndef MKGP2PC_DISC_CHECK_H
#define MKGP2PC_DISC_CHECK_H

#include <stdint.h>
#include <string.h>

#define DISC_EXPECT_FILES 0xf4915a572bf0375aull   /* disc_files_sig of the right image */
#define DISC_EXPECT_DOL 0xc9a7fb4469d7ae8dull     /* disc_dol_sig */
#define DISC_EXPECT_CONTENT 0x32799ba8b8d4442cull /* the sum of disc_content_add */

enum {
  DISC_OK,
  DISC_EMPTY,        /* nothing, or less than a disc header */
  DISC_COMPRESSED,   /* RVZ, WIA, GCZ, CISO, WBFS, NFS, TGC: disc_format names it */
  DISC_WII,          /* a Wii disc image */
  DISC_NOT_IMAGE,    /* not a GameCube disc image at all */
  DISC_BROKEN,       /* a GameCube header, but its file table lies outside the file */
  DISC_OTHER_GAME,   /* another game: disc_game_id / disc_game_name say which */
  DISC_OTHER_VERSION,/* this game, but not the version this build is made for */
  DISC_SHORT         /* the right image, cut off: files go past its end */
};

#define DISC_HEAD 0x440
#define DISC_DOL_HEAD 0x100

static inline uint32_t disc_be32(const unsigned char* p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* what a compressed or container format starts with; NULL for none */
static inline const char* disc_format(const unsigned char* head, long long size) {
  if (size < 8) {
    return NULL;
  }
  if (memcmp(head, "RVZ\x01", 4) == 0) return "RVZ";
  if (memcmp(head, "WIA\x01", 4) == 0) return "WIA";
  if (memcmp(head, "CISO", 4) == 0) return "CISO";
  if (memcmp(head, "WBFS", 4) == 0) return "WBFS";
  if (memcmp(head, "EGGS", 4) == 0) return "NFS";
  if (head[0] == 0x01 && head[1] == 0xC0 && head[2] == 0x0B && head[3] == 0xB1) return "GCZ";
  if (disc_be32(head) == 0xAE0F38A2u) return "TGC";
  return NULL;
}

/* the file table: where it is and how large, when it lies inside the file */
static inline int disc_fst_place(const unsigned char* head, long long size, uint32_t* off, uint32_t* len) {
  *off = disc_be32(head + 0x424);
  *len = disc_be32(head + 0x428);
  return *len >= 12 && *len <= (16u << 20) && (long long)*off + *len <= size;
}

static inline uint64_t disc_fnv64(uint64_t h, const unsigned char* p, size_t n) {
  while (n--) {
    h = (h ^ *p++) * 0x100000001B3ull;
  }
  return h;
}
#define DISC_FNV64_START 0xCBF29CE484222325ull

/* Names, folders and lengths of the file table, in its order. 0 when the
 * table does not hold together. *end: where the last file ends. */
static inline uint64_t disc_files_sig(const unsigned char* fst, uint32_t len, long long* end) {
  uint32_t n = disc_be32(fst + 8);
  uint64_t h = DISC_FNV64_START;
  *end = 0;
  if (n == 0 || (uint64_t)n * 12 > len) {
    return 0;
  }
  for (uint32_t i = 1; i < n; i++) {
    const unsigned char* e = fst + i * 12;
    uint32_t name = disc_be32(e) & 0xFFFFFF;
    const unsigned char* s = fst + n * 12 + name;
    size_t k = 0;
    if ((uint64_t)n * 12 + name >= len) {
      return 0;
    }
    while (s + k < fst + len && s[k] != 0) {
      k++;
    }
    h = disc_fnv64(h, e, 1);
    h = disc_fnv64(h, s, k + 1);
    h = disc_fnv64(h, e[0] != 0 ? e + 4 : e + 8, e[0] != 0 ? 8 : 4);
    if (e[0] == 0 && (long long)disc_be32(e + 4) + disc_be32(e + 8) > *end) {
      *end = (long long)disc_be32(e + 4) + disc_be32(e + 8);
    }
  }
  return h;
}

static inline uint64_t disc_dol_sig(const unsigned char* dolHead) {
  return disc_fnv64(DISC_FNV64_START, dolHead, DISC_DOL_HEAD);
}

/*
 * The whole check. head: the first DISC_HEAD bytes, size: the file's size
 * (when it is below DISC_HEAD, head holds that many), fst / dolHead: NULL when they could not be
 * read (then only the header is judged). Returns one of the DISC_ codes.
 */
static inline int disc_check(const unsigned char* head, long long size, const unsigned char* fst,
                             uint32_t fstLen, const unsigned char* dolHead) {
  uint32_t off, len;
  long long end;
  if (disc_format(head, size) != NULL) {
    return DISC_COMPRESSED;
  }
  if (size < DISC_HEAD) {
    return DISC_EMPTY;
  }
  if (disc_be32(head + 0x18) == 0x5D1C9EA3u) {
    return DISC_WII;
  }
  if (disc_be32(head + 0x1C) != 0xC2339F3Du) {
    return DISC_NOT_IMAGE;
  }
  if (!disc_fst_place(head, size, &off, &len) || fst == NULL || fstLen != len) {
    return DISC_BROKEN;
  }
  uint64_t files = disc_files_sig(fst, len, &end);
  if (files == 0) {
    return DISC_BROKEN;
  }
  if (files != DISC_EXPECT_FILES || dolHead == NULL || disc_dol_sig(dolHead) != DISC_EXPECT_DOL) {
    /* the game's own name stands in the header */
    return strstr((const char*)head + 0x20, "Mario Kart Arcade GP 2") != NULL ? DISC_OTHER_VERSION
                                                                              : DISC_OTHER_GAME;
  }
  return end > size ? DISC_SHORT : DISC_OK;
}

/* the game's six-letter id and its name, as printable text */
static inline void disc_game_id(const unsigned char* head, char out[7]) {
  for (int i = 0; i < 6; i++) {
    out[i] = head[i] >= 0x20 && head[i] < 0x7F ? (char)head[i] : '?';
  }
  out[6] = 0;
}
static inline void disc_game_name(const unsigned char* head, char* out, size_t n) {
  size_t k = 0;
  for (; k + 1 < n && k < 0x3E0 - 0x20 && head[0x20 + k] != 0; k++) {
    out[k] = head[0x20 + k] >= 0x20 && head[0x20 + k] < 0x7F ? (char)head[0x20 + k] : '?';
  }
  out[k] = 0;
}

/* What to say, in Japanese (UTF-8), for a code that is not DISC_OK. */
static inline const char* disc_problem(int code) {
  switch (code) {
  case DISC_EMPTY:
    return "ディスクイメージが空か、短すぎます。";
  case DISC_COMPRESSED:
    return "圧縮されたディスクイメージは読めません。Dolphin のゲーム一覧で右クリックして変換を選び、形式を "
           "ISO にして元の大きさに戻してから選んでください。";
  case DISC_WII:
    return "Wii のディスクイメージです。マリオカート アーケードグランプリ2 のディスクイメージを選んでください。";
  case DISC_NOT_IMAGE:
    return "ゲームキューブ（トライフォース）のディスクイメージではありません。";
  case DISC_BROKEN:
    return "ディスクイメージの初めの部分が壊れていて、中のファイルの一覧が読めません。";
  case DISC_OTHER_GAME:
    return "別のゲームのディスクイメージです。";
  case DISC_OTHER_VERSION:
    return "マリオカート アーケードグランプリ2 の、このプログラムが作られたものとは別の版のディスクイメージです。"
           "別の版では、途中で止まったり、おかしく動いたりすることがあります。";
  case DISC_SHORT:
    return "ディスクイメージが途中で切れています（コピーやダウンロードが終わっていないかもしれません）。";
  }
  return "";
}

/*
 * The contents of every file, summed in any order, so that a background
 * pass can read the image front to back. One call per file, with its
 * number in the file table and the disc_fnv32 of its bytes.
 */
static inline uint32_t disc_fnv32(uint32_t h, const unsigned char* p, size_t n) {
  while (n--) {
    h = (h ^ *p++) * 0x01000193u;
  }
  return h;
}
#define DISC_FNV32_START 0x811C9DC5u
static inline uint64_t disc_content_add(uint64_t sum, uint32_t index, uint32_t fileHash) {
  return sum + (((uint64_t)fileHash << 32 | index) ^ ((uint64_t)index * 0x9E3779B97F4A7C15ull));
}

#endif
