#ifndef MKGP2PC_USAGE_H
#define MKGP2PC_USAGE_H

#ifdef __cplusplus
extern "C" {
#endif

/* What the process uses of what can run out (port/platform/debug/usage.c). */
typedef struct {
  unsigned long long spaceUsed;    /* address space taken, reserved included */
  unsigned long long spaceFree;    /* not taken */
  unsigned long long spaceLargest; /* the largest hole in it */
  unsigned long long privateBytes; /* memory only this process has */
  int regions;
  int threads;
  int handles; /* Windows: kernel handles; Linux: open files */
  unsigned long long heapUsed, heapFree, heapLargest; /* the game's own heap */
  int heapBlocks, heapHoles;
  unsigned long long audioFrames; /* rendered for the sound device since the start */
} Mkgp2pcUsage;

void mkgp2pc_usage(Mkgp2pcUsage* u);
/* From the sound output, any thread. */
void mkgp2pc_usage_audio(int frames);

#ifdef __cplusplus
}
#endif

#endif
