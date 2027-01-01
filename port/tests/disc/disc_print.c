/* Prints what port/launcher/disc_check.h makes of a disc image: the check's
 * code and the three numbers DISC_EXPECT_* hold for the right image.
 *     cc -O2 -o disc_print port/tests/disc/disc_print.c && ./disc_print IMAGE
 * (port/tools/disc_check.py builds and runs it.) */
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <stdlib.h>
#include "../../launcher/disc_check.h"

static long long read_at(FILE* f, void* buf, long long n, long long off) {
  if (fseeko(f, off, SEEK_SET) != 0) {
    return -1;
  }
  return (long long)fread(buf, 1, (size_t)n, f);
}

int main(int argc, char** argv) {
  unsigned char head[DISC_HEAD] = {0}, dol[DISC_DOL_HEAD];
  unsigned char* fst = NULL;
  uint32_t off = 0, len = 0;
  long long end = 0;
  FILE* f = argc > 1 ? fopen(argv[1], "rb") : NULL;
  if (f == NULL) {
    fprintf(stderr, "usage: disc_print IMAGE\n");
    return 2;
  }
  fseeko(f, 0, SEEK_END);
  long long size = ftello(f);
  long long got = read_at(f, head, DISC_HEAD, 0);
  long long judged = got < DISC_HEAD ? got : size; /* the file's size, or what there is of the header */
  int dolOk = 0;
  if (judged >= DISC_HEAD && disc_fst_place(head, size, &off, &len)) {
    fst = malloc(len);
    if (read_at(f, fst, len, off) != len) {
      free(fst);
      fst = NULL;
    }
    dolOk = read_at(f, dol, DISC_DOL_HEAD, disc_be32(head + 0x420)) == DISC_DOL_HEAD;
  }
  int code = disc_check(head, judged, fst, len, dolOk ? dol : NULL);
  printf("code %d%s%s\n", code, code ? " " : "", code ? disc_problem(code) : "");
  if (fst != NULL) {
    uint64_t files = disc_files_sig(fst, len, &end);
    printf("files 0x%016llxull end 0x%llx size 0x%llx\n", (unsigned long long)files, end, size);
  }
  if (dolOk) {
    printf("dol 0x%016llxull\n", (unsigned long long)disc_dol_sig(dol));
  }
  if (fst != NULL && argc > 2) { /* --content: the files' contents */
    uint32_t n = disc_be32(fst + 8);
    uint64_t sum = 0;
    unsigned char* buf = malloc(1 << 20);
    for (uint32_t i = 1; i < n; i++) {
      const unsigned char* e = fst + i * 12;
      if (e[0] != 0) continue;
      long long at = disc_be32(e + 4), left = disc_be32(e + 8);
      uint32_t h = DISC_FNV32_START;
      while (left > 0) {
        long long want = left < (1 << 20) ? left : (1 << 20);
        long long r = read_at(f, buf, want, at);
        if (r <= 0) break;
        h = disc_fnv32(h, buf, (size_t)r);
        at += r, left -= r;
      }
      sum = disc_content_add(sum, i, h);
    }
    printf("content 0x%016llxull\n", (unsigned long long)sum);
  }
  return code;
}
