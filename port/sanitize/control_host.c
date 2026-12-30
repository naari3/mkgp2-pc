/*
 * The control port's `sym`, `read`, `u32`, `w32` ... for the executable
 * without graphics, which has no port/gfx/diag.c to answer them (sanitizer,
 * lockstep and Windows builds, docs/port/sanitize.md: the
 * play-through scripts read and write the game's choices with them). Symbols
 * from the executable's own symbol table, readable memory from
 * /proc/self/maps, on Windows from VirtualQuery.
 */
#ifdef _WIN32
#include <windows.h>
#else
#include <elf.h>
#endif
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

#ifdef _WIN32
static void load_symbols(void) {
  char path[MAX_PATH];
  uint8_t* base = (uint8_t*)GetModuleHandleA(NULL);
  const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
  const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
  const uint32_t count = nt->FileHeader.NumberOfSymbols;
  uint32_t strSize = 0;
  IMAGE_DOS_HEADER dos;
  IMAGE_NT_HEADERS disk;
  uint8_t* tab = malloc((size_t)count * 18 + 1);
  FILE* f;
  if (GetModuleFileNameA(NULL, path, sizeof path) == 0 || (f = fopen(path, "rb")) == NULL) {
    return;
  }
  /* the base the link assumed: absolute symbols are addresses at it */
  if (fread(&dos, sizeof dos, 1, f) != 1 || fseek(f, dos.e_lfanew, SEEK_SET) != 0 || fread(&disk, sizeof disk, 1, f) != 1 ||
      fseek(f, (long)nt->FileHeader.PointerToSymbolTable, SEEK_SET) != 0 || fread(tab, 18, count, f) != count ||
      fread(&strSize, 4, 1, f) != 1) {
    fclose(f);
    return;
  }
  s_names = calloc(strSize + 1, 1);
  if (fread(s_names + 4, 1, strSize - 4, f) != strSize - 4) {
    memset(s_names, 0, strSize);
  }
  fclose(f);
  char* shortNames = calloc(count, 9);
  s_syms = calloc(count + 1, sizeof *s_syms);
  for (uint32_t i = 0; i < count; i += 1 + tab[i * 18 + 17]) {
    const uint8_t* e = tab + (size_t)i * 18;
    uint32_t zero, at, value;
    int16_t in;
    memcpy(&zero, e, 4);
    memcpy(&at, e + 4, 4);
    memcpy(&value, e + 8, 4);
    memcpy(&in, e + 12, 2);
    if ((e[16] != IMAGE_SYM_CLASS_EXTERNAL && e[16] != IMAGE_SYM_CLASS_STATIC) || in == 0 || in < -1 ||
        in > nt->FileHeader.NumberOfSections || (zero == 0 && at >= strSize)) {
      continue;
    }
    const char* name = zero != 0 ? memcpy(shortNames + (size_t)i * 9, e, 8) : s_names + at;
    s_syms[s_count].name = name + (name[0] == '_'); /* C names have a _ in front here */
    s_syms[s_count].addr = in == -1 ? (uintptr_t)base + (value - (uint32_t)disk.OptionalHeader.ImageBase)
                                    : (uintptr_t)base + sec[in - 1].VirtualAddress + value;
    s_count++;
  }
  free(tab);
}
#else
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
#endif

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

#ifdef _WIN32
static size_t readable(uintptr_t addr) {
  MEMORY_BASIC_INFORMATION mi;
  if (VirtualQuery((void*)addr, &mi, sizeof mi) == 0 || mi.State != MEM_COMMIT ||
      (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0 || (mi.Protect & 0xFF) == 0) {
    return 0;
  }
  return (uintptr_t)mi.BaseAddress + mi.RegionSize - addr;
}
#else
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
#endif

static const Mkgp2pcControlHost s_control = {0, NULL, NULL, NULL, NULL, NULL, symbol, readable};

__attribute__((constructor)) static void install(void) { mkgp2pc_control_host(&s_control); }
