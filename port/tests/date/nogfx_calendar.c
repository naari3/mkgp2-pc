/* port/tools/date_check.py --conversion: the no-graphics build's
 * OSTicksToCalendarTime for the seconds (since 2000-01-01) read from stdin. */
#include "port/nogfx/os_min.c"

int main(void) {
  PortCalendarTime t;
  long long s;
  while (scanf("%lld", &s) == 1) {
    OSTicksToCalendarTime(s * TICKS_PER_SEC + 12345, &t);
    printf("%lld %d %d %d %d %d %d %d %d\n", s, t.year, t.mon, t.mday, t.hour, t.min, t.sec, t.wday, t.yday);
  }
  return 0;
}
