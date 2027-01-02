/*
 * Settings that are passwords or keys and stay out of every file the game
 * writes for others to read (the dump folders' state.txt, crash reports):
 * the room name, which is the room's password, a TURN relay's user and
 * password (docs/port/internet_play.md), and any MKGP2* name with PASS,
 * SECRET or TOKEN in it. entry is "NAME=value" or "NAME". The writers put
 * "hidden NAME" in the place of such a line.
 */
#ifndef MKGP2PC_SECRET_ENV_H
#define MKGP2PC_SECRET_ENV_H

#include <string.h>

static inline int mkgp2pc_env_secret(const char* entry) {
  static const char* const names[] = {"MKGP2PC_LINK_ROOM", "MKGP2PC_LINK_TURN_USER"};
  static const char* const words[] = {"PASS", "SECRET", "TOKEN"};
  char name[96];
  size_t n = strcspn(entry, "=");
  if (n >= sizeof(name)) {
    return 1;
  }
  memcpy(name, entry, n);
  name[n] = 0;
  for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
    if (strcmp(name, names[i]) == 0) {
      return 1;
    }
  }
  for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
    if (strstr(name, words[i]) != NULL) {
      return 1;
    }
  }
  return 0;
}

#endif
