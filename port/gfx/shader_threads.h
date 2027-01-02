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

/* So many of the added threads go on with the list while the game runs (the
 * title, the menus): two cores stay for the game. The others, and Aurora's
 * own thread, which answers what the game itself waits for, join in again
 * when the game is held. */
inline int mkgp2pc_shader_threads_running() {
  const int n = static_cast<int>(std::thread::hardware_concurrency()) - 2;
  return n < 1 ? 1 : n;
}

/* Room for another pipeline of the list? A driver keeps what it compiles in
 * the process, and a software driver takes about 1.5 MB for each: the list of
 * 2,316 would fill the 4 GB before the game starts. Asked before each one is
 * made, looked up for every 16th (gx_shim.cpp). */
bool mkgp2pc_shader_room() noexcept;
/* So many of the list were left out for want of it. */
void mkgp2pc_shaders_left(unsigned left) noexcept;
