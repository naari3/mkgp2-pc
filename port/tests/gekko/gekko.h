#ifndef GEKKO_H
#define GEKKO_H
#include <stdint.h>
/* A small interpreter of the Gekko's integer, floating-point and
 * paired-single instructions: enough to run the console's own math
 * functions out of main.dol and take their results as the truth. */
int gekko_load(const char* dol);          /* 0: read */
double gekko_call(uint32_t fn);           /* runs until the function returns; f1 */
extern int gk_float_load; /* set while a word is read into a float register */
extern uint32_t gk_r[32];
extern double gk_f[32][2];
uint8_t* gekko_mem(uint32_t addr);        /* big-endian memory */
void gekko_put_floats(uint32_t addr, const float* v, int n);
void gekko_get_floats(uint32_t addr, float* v, int n);
extern unsigned long gk_steps;

/* Another memory in place of the interpreter's own (instructions still come
 * from main.dol): port/tests/gekko/lockstep.c runs the console's code on the
 * running port's data. */
typedef struct {
  uint64_t (*read)(uint32_t addr, int size);
  void (*write)(uint32_t addr, int size, uint64_t v);
  /* before a call: 0 run the console's code at *fn, 1 it is done */
  int (*call)(uint32_t* fn);
  void (*stop)(const char* why, uint32_t pc, uint32_t what); /* does not return */
  unsigned long max_steps;
} GekkoEnv;
extern const GekkoEnv* gk_env;
#endif
