/* The half of the self-test (port/platform/debug/selftest.c) that is compiled
 * the way the game's own units are: link_census.py takes it through every
 * rewrite of port/tools/mwcc_*.py and, for Windows, win_ir, and its calls of
 * the C library end where the game's end. That way is what differs between
 * Linux and Windows, and a mistake in it shows in no build log: from PR 229
 * to PR 239 the game's sprintf wrote nothing on Windows.
 *
 * The expected values are the console's (MSL and PowerPC). */
#include <stdarg.h>

extern "C" {
int sprintf(char* s, const char* format, ...);
int snprintf(char* s, unsigned int n, const char* format, ...);
int vsprintf(char* s, const char* format, va_list arg);
unsigned int strlen(const char* s);
char* strcpy(char* d, const char* s);
char* strncpy(char* d, const char* s, unsigned int n);
char* strcat(char* d, const char* s);
char* strncat(char* d, const char* s, unsigned int n);
int strcmp(const char* a, const char* b);
char* strstr(const char* a, const char* b);
char* strtok(char* s, const char* sep);
long strtol(const char* s, char** end, int base);
int memcmp(const void* a, const void* b, unsigned int n);
double modf(double x, double* whole);
int rand(void);
void srand(unsigned int seed);

/* selftest.c */
void mkgp2pc_selftest_text(const char* what, const char* got, const char* want);
void mkgp2pc_selftest_number(const char* what, double got, double want);
double mkgp2pc_selftest_mixed(int a, double b, unsigned char c, long long d, float e, const char* f, short g);
long long mkgp2pc_selftest_wide(long long a, int b);
float mkgp2pc_selftest_float(float a);

void mkgp2pc_selftest_game(void);
}

#define TEXT(want, ...)                          \
    do {                                         \
        buf[0] = '?', buf[1] = 0;                \
        int n = sprintf(buf, __VA_ARGS__);       \
        mkgp2pc_selftest_text(#__VA_ARGS__, buf, want); \
        mkgp2pc_selftest_number("  its length", n, sizeof(want) - 1); \
    } while (0)
#define NUMBER(want, x) mkgp2pc_selftest_number(#x, x, want)

/* Every kind of conversion the game's formats use. */
static void Formats(void)
{
    char buf[256];
    TEXT("cameraman_a_cameraman_c_joint", "%s%c_joint", "cameraman_a_cameraman_", 'c');
    TEXT("-7", "%d", -7);
    TEXT("07", "%02d", 7);
    TEXT("007", "%03d", 7);
    TEXT("0042", "%04d", 42);
    TEXT("00042", "%05d", 42);
    TEXT("001234", "%06d", 1234);
    TEXT("-0000042", "%08d", -42);
    TEXT(" 9", "%2d", 9);
    TEXT("    9", "%5d", 9);
    TEXT(" 007", "% 04d", 7);
    TEXT("+007", "%+04d", 7);
    TEXT("-07", "%+03d", -7);
    TEXT("beef", "%x", 0xBEEF);
    TEXT("0000beef", "%08x", 0xBEEF);
    TEXT("0F", "%02X", 15);
    TEXT(" a", "%2s", "a");
    TEXT("            word", "%16s", "word");
    TEXT("word       |", "%-11s|", "word");
    TEXT("    123", "%7llu", 123ull);
    TEXT("100%", "%d%%", 100);
    TEXT("1.500000", "%f", 1.5);
    TEXT("059.9", "%05.1f", 59.94);
    TEXT("1.0000", "%4.4f", 1.0);
    TEXT(" 12.346", "%7.3f", 12.3456);
    TEXT("      1.500000", "% 14f", 1.5);
    TEXT("  2.50", "%6.2f", 2.5);
    /* an exact tie goes to the even digit */
    TEXT("006.2", "%05.1f", 6.25);
    TEXT("006.8", "%05.1f", 6.75);
    TEXT("0.12", "%1.2f", 0.125);
    TEXT("2", "%.0f", 2.5);
    TEXT("\x83\x4A\x81\x5B\x83\x67 1", "カート %d", 1); /* Shift-JIS */

    buf[0] = '?';
    NUMBER(9, snprintf(buf, 5, "%s", "too long!"));
    mkgp2pc_selftest_text("snprintf cut off", buf, "too ");
}

static int Through(char* buf, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsprintf(buf, format, args);
    va_end(args);
    return n;
}

static double Sum(int count, ...)
{
    va_list args;
    va_start(args, count);
    double sum = 0;
    for (int i = 0; i < count; i++) {
        switch (i % 4) {
        case 0: sum += va_arg(args, int); break;
        case 1: sum += va_arg(args, double); break;
        case 2: sum += (double)va_arg(args, long long); break;
        case 3: sum += *va_arg(args, const char*); break;
        }
    }
    va_end(args);
    return sum;
}

static void Variadic(void)
{
    char buf[128];
    float small = 0.5f;
    unsigned char byte = 200;
    NUMBER(21, Through(buf, "%s %d %05.1f %c %7llu", "lap", 3, 83.25, 'x', 12345ull));
    mkgp2pc_selftest_text("vsprintf", buf, "lap 3 083.2 x   12345");
    Through(buf, "%f %d", small, byte);
    mkgp2pc_selftest_text("float and byte as arguments", buf, "0.500000 200");
    NUMBER(1 + 2.5 + 5000000000.0 + 'A' + 6 + 7.25, Sum(6, 1, 2.5, 5000000000ll, "A", 6, 7.25));
}

static void Strings(void)
{
    char buf[64], *end;
    strcpy(buf, "abc");
    strcat(buf, "def");
    strncat(buf, "ghi", 1);
    mkgp2pc_selftest_text("strcpy, strcat, strncat", buf, "abcdefg");
    strncpy(buf, "xy", 6);
    NUMBER(0, buf[5]);
    NUMBER('g', buf[6]);
    NUMBER(6, strlen("カート"));
    NUMBER(1, strcmp("b", "a") > 0);
    NUMBER(1, strcmp("\x83", "a") > 0); /* bytes compare unsigned */
    NUMBER(1, memcmp("a\0b", "a\0c", 3) < 0);
    mkgp2pc_selftest_text("strstr", strstr("one two", "tw"), "two");
    strcpy(buf, "10,,20");
    mkgp2pc_selftest_text("strtok, first", strtok(buf, ","), "10");
    mkgp2pc_selftest_text("strtok, next", strtok(0, ","), "20");
    NUMBER(1, strtok(0, ",") == 0);
    NUMBER(-26, strtol(" -1Az", &end, 16));
    NUMBER('z', *end);
}

/* volatile: worked out when it runs, not by the compiler */
static volatile float fNumber;
static volatile int iNumber;
static volatile unsigned int uNumber;

static void Numbers(void)
{
    double whole;
    NUMBER(-0.25, modf(-3.25, &whole));
    NUMBER(-3, whole);
    srand(1);
    NUMBER(16838, rand()); /* MSL's generator */
    NUMBER(5758, rand());

    iNumber = 32;
    uNumber = 0xFFFFFFFFu;
    NUMBER(0, uNumber >> iNumber);
    NUMBER(0, uNumber << iNumber);
    iNumber = -7;
    NUMBER(-3, iNumber / 2);
    NUMBER(-1, iNumber % 2);
    NUMBER(-4, iNumber >> 1);
    fNumber = 1e20f;
    NUMBER(2147483647, (int)fNumber);
    NUMBER(4294967295.0, (unsigned int)fNumber);
    fNumber = -1e20f;
    NUMBER(-2147483648.0, (int)fNumber);
    NUMBER(0, (unsigned int)fNumber);
    fNumber = -2.75f;
    NUMBER(-2, (int)fNumber);
    char c = (char)0x83;
    NUMBER(-125, c);
    fNumber = 0.1f;
    NUMBER(0.10000000149011612, fNumber * 1.0);
}

/* (No pointer to a virtual member function: the game has none, and the port's
 * vtables do not support one.) What the game's classes and functions pass to each other: these follow
 * other rules on Windows until win_ir takes them out again. */
struct Pair { short a, b; };
struct Spot { float x, y, z; };
static Pair __attribute__((noinline)) MakePair(int a, int b) { Pair p; p.a = (short)a; p.b = (short)b; return p; }
static Spot __attribute__((noinline)) MakeSpot(float x) { Spot s; s.x = x; s.y = x * 2; s.z = x * 3; return s; }
static float __attribute__((noinline)) Add(Spot s, Pair p) { return s.x + s.y + s.z + p.a * p.b; }

class Base {
public:
    Base() : base(1) {}
    virtual ~Base() {}
    virtual int Which(int a, float b) { return base + a + (int)b; }
    virtual Spot Where() { return MakeSpot(1.0f); }
    int base;
};
class Derived : public Base {
public:
    Derived() : more(10) {}
    virtual ~Derived() { gone++; }
    virtual int Which(int a, float b) { return more * a + (int)b; }
    virtual Spot Where() { return MakeSpot((float)more); }
    int more;
    static int gone;
};
int Derived::gone;

static int Counted(void)
{
    static Derived once; /* made at the first call */
    return once.more++;
}

static void Calls(void)
{
    Pair p = MakePair(-3, 4);
    NUMBER(-3, p.a);
    NUMBER(4, p.b);
    NUMBER(9.0 - 12.0, Add(MakeSpot(1.5f), p));
    {
        Derived d;
        Base* b = &d;
        NUMBER(23, b->Which(2, 3.5f));
        NUMBER(30, b->Where().z);
        NUMBER(4, b->Base::Which(1, 2.0f));
    }
    NUMBER(1, Derived::gone);
    NUMBER(10, Counted());
    NUMBER(11, Counted());
    /* into a C function of the port and back */
    NUMBER(1 + 2.5 + 200 + 5000000000.0 + 0.5 + 'q' - 9, mkgp2pc_selftest_mixed(1, 2.5, 200, 5000000000ll, 0.5f, "q", -9));
    NUMBER(-10000000000.0, (double)mkgp2pc_selftest_wide(5000000000ll, -2));
    NUMBER(1.25, mkgp2pc_selftest_float(0.25f));
}

void mkgp2pc_selftest_game(void)
{
    Formats();
    Variadic();
    Strings();
    Numbers();
    Calls();
}
