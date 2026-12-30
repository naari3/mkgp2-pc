#ifndef GEKKO_H
#define GEKKO_H
#include <stdint.h>
/* A small interpreter of the Gekko's integer, floating-point and
 * paired-single instructions: enough to run the console's own math
 * functions out of main.dol and take their results as the truth. */
int gekko_load(const char* dol);          /* 0: read */
double gekko_call(uint32_t fn);           /* runs until the function returns; f1 */
extern uint32_t gk_r[32];
extern double gk_f[32][2];
uint8_t* gekko_mem(uint32_t addr);        /* big-endian memory */
void gekko_put_floats(uint32_t addr, const float* v, int n);
void gekko_get_floats(uint32_t addr, float* v, int n);
extern unsigned long gk_steps;
#endif
