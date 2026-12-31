/* An interpreter of the GameCube's sound DSP, enough of it for the program
 * MusyX runs there (console_sound.c). */
#ifndef MKGP2PC_TESTS_DSP_H
#define MKGP2PC_TESTS_DSP_H
#include <stdint.h>

/* main memory and sound memory (ARAM) are the caller's */
typedef struct DspEnv {
  uint8_t* (*main_mem)(uint32_t address);
  uint8_t* aram;
  uint32_t aram_mask;
} DspEnv;

extern uint16_t dsp_coef[0x800];    /* the coefficient ROM, 0x1000.. */
extern unsigned long long dsp_steps; /* instructions run so far */

void dsp_start(const DspEnv* env, const uint8_t* program, uint32_t bytes, uint16_t entry);
/* gives the program one mail and runs it until it waits for the next one */
void dsp_mail(uint32_t mail);
/* the last mail it sent */
uint32_t dsp_sent(void);
#endif
