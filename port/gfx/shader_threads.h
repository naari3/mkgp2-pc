/* How many threads compile the listed shaders before the game starts
 * (docs/port/start_time.md). One core is left to the window, and more than
 * four gain little: each compiler holds its own memory in a 32-bit process.
 * MKGP2PC_SHADER_THREADS=N asks for another number, 1 is Aurora's own way. */
#pragma once
#include <cstdlib>
#include <thread>

inline int mkgp2pc_shader_threads() {
  const char* text = std::getenv("MKGP2PC_SHADER_THREADS");
  int n = text != nullptr ? std::atoi(text) : static_cast<int>(std::thread::hardware_concurrency()) - 1;
  const int most = text != nullptr ? 16 : 4;
  return n < 1 ? 1 : n > most ? most : n;
}
