#ifndef MKGP2PC_USAGE_H
#define MKGP2PC_USAGE_H

#ifdef __cplusplus
extern "C" {
#endif

/* What the process uses of what can run out (port/platform/debug/usage.c).
 * The 64-bit counts come first and the ints fill whole 8-byte words: this
 * header is read by code built with -malign-double (link_census.py, the
 * platform code) and by code built without it (port/gfx through CMake), and
 * a 64-bit field behind an odd number of ints would sit 4 bytes apart in the
 * two (on Linux the graphics build's VIWaitForRetrace had 84 bytes for the
 * 88 usage.c cleared). */
typedef struct {
  unsigned long long spaceUsed;    /* address space taken, reserved included */
  unsigned long long spaceFree;    /* not taken */
  unsigned long long spaceLargest; /* the largest hole in it */
  unsigned long long privateBytes; /* memory only this process has */
  unsigned long long heapUsed, heapFree, heapLargest; /* the game's own heap */
  unsigned long long audioFrames; /* rendered for the sound device since the start */
  int regions;
  int threads;
  int handles; /* Windows: kernel handles; Linux: open files */
  int heapBlocks, heapHoles;
  int unused;
} Mkgp2pcUsage;
#ifdef __cplusplus
static_assert(sizeof(Mkgp2pcUsage) == 88, "Mkgp2pcUsage: the same layout with and without -malign-double");
#else
_Static_assert(sizeof(Mkgp2pcUsage) == 88, "Mkgp2pcUsage: the same layout with and without -malign-double");
#endif

void mkgp2pc_usage(Mkgp2pcUsage* u);
/* Only the address space, for any thread: what is not taken and the largest
 * hole, in bytes. Under Wine the program is not told what the Linux
 * libraries of the graphics driver take, so there the Linux list counts too.
 * Every call also goes into the lowest values since the start
 * (mkgp2pc_space_lowest). */
void mkgp2pc_space(unsigned long long* left, unsigned long long* largest);
void mkgp2pc_space_lowest(unsigned long long* left, unsigned long long* largest);
/* For tests: MKGP2PC_SPACE_TAKEN=<MB> of it is taken and never used. */
void mkgp2pc_space_take(void);
#ifdef _WIN32
/* The same of another process (a HANDLE), without the game's heap and the
 * sound: runtime/reset.c, whose first process watches the game's. */
void mkgp2pc_usage_of(void* process, Mkgp2pcUsage* u);
#endif
/* The program is dying and writes a report into the folder `dir`; done: it
 * is complete (port/gfx/diag.c tells runtime/reset.c). */
void mkgp2pc_reset_report(const char* dir, int done);
/* Before that: the graphics device is gone, nothing more can be drawn. The
 * first process says so in a window and offers to start again. */
void mkgp2pc_reset_device_lost(void);
/* The same for a graphics card without memory left. */
void mkgp2pc_reset_gpu_full(void);
/* The same for the program's own memory (the 4 GB of a 32-bit program)
 * nearly all taken when it died (port/gfx/diag.c). */
void mkgp2pc_reset_space_full(void);
/* The program ends on purpose, without exit(). */
void mkgp2pc_reset_leaving(void);
/* From the sound output, any thread. */
void mkgp2pc_usage_audio(int frames);

#ifdef __cplusplus
}
#endif

#endif
