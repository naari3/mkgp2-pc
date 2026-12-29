/*
 * The control port's `sym`, `read`, `u32`, `w32` ... for the executable
 * without graphics, which has no port/gfx/diag.c to answer them (sanitizer
 * build only, docs/port/sanitize.md: the play-through script reads the
 * game's choices with them). Symbols from the executable's own symbol table,
 * readable memory from /proc/self/maps.
 */
#include <elf.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mkgp2pc/control.h"

typedef struct {
  const char* name;
  uintptr_t addr;
} Sym;
static Sym* s_syms;
static size_t s_count;
static char* s_names;

static void load_symbols(void) {
  FILE* f = fopen("/proc/self/exe", "rb");
  Elf32_Ehdr eh;
  if (f == NULL) {
    return;
  }
  if (fread(&eh, sizeof eh, 1, f) == 1 && eh.e_shentsize == sizeof(Elf32_Shdr)) {
    Elf32_Shdr* sh = calloc(eh.e_shnum, sizeof *sh);
    fseek(f, (long)eh.e_shoff, SEEK_SET);
    if (fread(sh, sizeof *sh, eh.e_shnum, f) == eh.e_shnum) {
      for (unsigned i = 0; i < eh.e_shnum; i++) {
        if (sh[i].sh_type != SHT_SYMTAB || sh[i].sh_link >= eh.e_shnum) {
          continue;
        }
        Elf32_Shdr* str = &sh[sh[i].sh_link];
        size_t n = sh[i].sh_size / sizeof(Elf32_Sym);
        Elf32_Sym* es = malloc(sh[i].sh_size);
        s_names = malloc(str->sh_size + 1);
        fseek(f, (long)sh[i].sh_offset, SEEK_SET);
        if (fread(es, sizeof *es, n, f) != n) {
          n = 0;
        }
        fseek(f, (long)str->sh_offset, SEEK_SET);
        if (fread(s_names, 1, str->sh_size, f) != str->sh_size) {
          n = 0;
        }
        s_names[str->sh_size] = 0;
        s_syms = calloc(n + 1, sizeof *s_syms);
        for (size_t k = 0; k < n; k++) {
          int type = ELF32_ST_TYPE(es[k].st_info);
          if (es[k].st_name != 0 && es[k].st_name < str->sh_size && es[k].st_shndx != SHN_UNDEF &&
              (type == STT_OBJECT || type == STT_FUNC || type == STT_NOTYPE)) {
            s_syms[s_count].name = s_names + es[k].st_name;
            s_syms[s_count].addr = es[k].st_value;
            s_count++;
          }
        }
        free(es);
        break;
      }
    }
    free(sh);
  }
  fclose(f);
}

static int symbol(const char* name, uintptr_t* addr) {
  if (s_syms == NULL) {
    load_symbols();
  }
  for (size_t i = 0; i < s_count; i++) {
    if (strcmp(s_syms[i].name, name) == 0) {
      *addr = s_syms[i].addr;
      return 1;
    }
  }
  return 0;
}

static size_t readable(uintptr_t addr) {
  FILE* f = fopen("/proc/self/maps", "r");
  char line[512];
  size_t out = 0;
  if (f == NULL) {
    return 0;
  }
  while (fgets(line, sizeof line, f) != NULL) {
    unsigned long lo, hi;
    char perm[8];
    if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perm) == 3 && perm[0] == 'r' && addr >= lo && addr < hi) {
      out = hi - addr;
      break;
    }
  }
  fclose(f);
  return out;
}

static const Mkgp2pcControlHost s_host = {0, NULL, NULL, NULL, NULL, NULL, symbol, readable};

__attribute__((constructor)) static void install(void) { mkgp2pc_control_host(&s_host); }
