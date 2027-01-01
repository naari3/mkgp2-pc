// port/tools/date_check.py --conversion: Aurora's OSTicksToCalendarTime (the
// build with graphics) for the seconds (since 2000-01-01) read from stdin.
#include <aurora/aurora.h>
#include <dolphin/os.h>

#include <cstdio>
#include <cstdlib>

extern "C" {
uintptr_t OSBaseAddress = 0;
}
namespace aurora {
AuroraConfig g_config{};
void log_internal(AuroraLogLevel, const char*, const char* message, unsigned int) noexcept {
  std::fprintf(stderr, "%s\n", message != nullptr ? message : "");
  std::abort();
}
} // namespace aurora

int main() {
  long long s;
  OSCalendarTime t;
  while (std::scanf("%lld", &s) == 1) {
    OSTicksToCalendarTime(static_cast<OSTime>(s) * OS_TIMER_CLOCK + 12345, &t);
    std::printf("%lld %d %d %d %d %d %d %d %d\n", s, t.year, t.mon, t.mday, t.hour, t.min, t.sec, t.wday, t.yday);
  }
  return 0;
}
