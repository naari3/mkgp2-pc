/*
 * OSResetSystem: the game restarts itself.
 *
 * The cabinet's test mode is not a scene the game switches to. On the test
 * button the game shuts its devices down (Game_Shutdown__Fv), leaves 256 bytes
 * for its next start with OSSetSaveRegion (first word 1: "start in test
 * mode") and calls OSResetSystem(0, 0, 0); the console restarts the program
 * and BootDispatcher__FPUc reads the bytes back with OSGetSavedRegion. The media
 * board's error path (acLib) resets too, without saved bytes.
 *
 * EXIT in the test menu calls the same Game_Shutdown__Fv, first word 1 again:
 * by the game's code alone the next start would be the test mode once more.
 * On the board the program that starts the game (not on the disc, not
 * decompiled) stands between the two; what it does with the bytes is not
 * known. This port's stand-in: a run that was started with saved bytes
 * (the test mode) passes none on, so the reset after EXIT starts the game.
 *
 * Here the reset ends the process and the program is started again with the
 * saved bytes:
 *
 *   Linux    the process replaces itself (execv of /proc/self/exe); the
 *            bytes travel in MKGP2PC_SAVED_REGION.
 *   Windows  a process cannot replace itself, so the program first started
 *            only supervises: it starts itself once more as the game, waits,
 *            and starts it again when the game leaves with RESET_EXIT_CODE;
 *            any other exit code becomes its own. The bytes are in a small
 *            shared mapping whose handle the game inherits
 *            (MKGP2PC_RESET_MAP). What started the program (the launcher,
 *            run-gfx.cmd) sees one process from the first start to the last
 *            exit. MKGP2PC_NO_SUPERVISOR=1 runs the game in the first
 *            process as before; a reset then just ends it.
 *            It also writes down how the game ended when that was not by
 *            itself (game_ended): what a crash inside a driver leaves, or
 *            one that ends the process without telling it.
 *
 * Scripted inputs (MKGP2PC_SCRIPT, MKGP2PC_SCRIPT_FILE) count retraces from
 * the start of the process and would press the same buttons again, so they
 * are dropped at a reset; MKGP2PC_RESET_SCRIPT_FILE names the script file of
 * the run after the reset (it is used once).
 *
 * Like the window's close button (port/gfx/video_aurora.c, quit_now) the
 * reset ends the process at once, without the rendering library's shutdown.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <mkgp2pc/usage.h>
#else
#ifdef MKGP2PC_SANITIZE
#include <sanitizer/coverage_interface.h>
#endif
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#endif

void mkgp2pc_baseboard_flush(void); /* ../triforce/baseboard.c: the backup memory file */

#define REGION_MAX 0x1000u
#define RESET_EXIT_CODE 0x52535431u /* "RST1" */

/* what the game set for its next start */
static void* s_nextStart;
static void* s_nextEnd;
/* what the run before this one left */
static uint8_t s_saved[REGION_MAX];
static uint32_t s_savedSize;

void OSGetSavedRegion(void** start, void** end) {
  *start = s_saved;
  *end = s_saved + s_savedSize;
}
void OSSetSaveRegion(void* start, void* end) {
  s_nextStart = start;
  s_nextEnd = end;
}

static uint32_t next_size(void) {
  uintptr_t a = (uintptr_t)s_nextStart, b = (uintptr_t)s_nextEnd;
  /* (s_savedSize: this run is the test mode; see the top of the file) */
  if (s_savedSize != 0 || s_nextStart == NULL || b <= a) {
    return 0;
  }
  return b - a > REGION_MAX ? REGION_MAX : (uint32_t)(b - a);
}

#ifdef _WIN32

/* the shared mapping: the size of the region, then its bytes */
typedef struct ResetShare {
  uint32_t size;
  uint8_t bytes[REGION_MAX];
  /* the report of a dying game (port/gfx/diag.c): 0 none, 1 begun, 2 complete */
  uint32_t report;
  char reportDir[600];
  uint32_t left; /* the game ends on purpose (mkgp2pc_reset_leaving) */
  uint32_t deviceLost; /* 1 mkgp2pc_reset_device_lost, 2 mkgp2pc_reset_gpu_full, 3 mkgp2pc_reset_space_full */
  char discNote[600];  /* mkgp2pc_reset_disc_note, UTF-8 */
} ResetShare;
static ResetShare* s_share;

static void next_script(void) {
  wchar_t path[1024];
  DWORD n = GetEnvironmentVariableW(L"MKGP2PC_RESET_SCRIPT_FILE", path, 1024);
  SetEnvironmentVariableW(L"MKGP2PC_SCRIPT", NULL);
  SetEnvironmentVariableW(L"MKGP2PC_SCRIPT_FILE", n > 0 && n < 1024 ? path : NULL);
  SetEnvironmentVariableW(L"MKGP2PC_RESET_SCRIPT_FILE", NULL);
}

void mkgp2pc_reset_report(const char* dir, int done) {
  if (s_share != NULL) {
    snprintf(s_share->reportDir, sizeof(s_share->reportDir), "%s", dir);
    s_share->report = done ? 2 : 1;
  }
}

void mkgp2pc_reset_device_lost(void) {
  if (s_share != NULL) {
    s_share->deviceLost = 1;
  }
}

void mkgp2pc_reset_gpu_full(void) {
  if (s_share != NULL) {
    s_share->deviceLost = 2;
  }
}

void mkgp2pc_reset_space_full(void) {
  if (s_share != NULL && s_share->deviceLost == 0) {
    s_share->deviceLost = 3;
  }
}

/* Something about the disc image that the window after a crash should say
 * (port/nogfx/dvd_min.c: its contents are not the original's). */
void mkgp2pc_reset_disc_note(const char* text) {
  if (s_share != NULL) {
    snprintf(s_share->discNote, sizeof(s_share->discNote), "%s", text);
  }
}

/* Every way out that the program takes itself comes through here: exit()
 * through the destructor, the window's close button (video_aurora.c,
 * quit_now) directly. An end without it is one to write down, whatever its
 * code: a process killed from the Linux side under Wine ends with 0. */
__attribute__((destructor)) void mkgp2pc_reset_leaving(void) {
  if (s_share != NULL) {
    s_share->left = 1;
  }
}

/* ---- how the game ended -------------------------------------------------
 * The game writes a report when it crashes (port/gfx/diag.c), but only when
 * Windows tells it: not when a driver ends the process (__fastfail, its own
 * abort), and under Wine not when the Linux side of a driver dies. Then the
 * log just stopped, with nothing about the end (2026-12-31, the rehearsal of
 * the update). This process is still there, so it writes the end: the code,
 * how long the game ran and what it last used of the address space, which is
 * 4 GB for a 32-bit program; the log is kept in the dumps folder, because the
 * next start empties it. */
enum { WATCH_MS = 5000 };
typedef struct Watch {
  ULONGLONG start, last;
  Mkgp2pcUsage now;
  unsigned long long mostTaken, leastPiece, mostPrivate;
} Watch;
static void watch_game(HANDLE game, Watch* w) {
  memset(w, 0, sizeof(*w));
  w->start = GetTickCount64();
  w->leastPiece = ~0ull;
  while (WaitForSingleObject(game, WATCH_MS) == WAIT_TIMEOUT) {
    Mkgp2pcUsage u;
    mkgp2pc_usage_of(game, &u);
    if (u.regions == 0 || WaitForSingleObject(game, 0) != WAIT_TIMEOUT) {
      continue; /* it ended meanwhile */
    }
    w->now = u;
    w->last = GetTickCount64();
    w->mostTaken = u.spaceUsed > w->mostTaken ? u.spaceUsed : w->mostTaken;
    w->mostPrivate = u.privateBytes > w->mostPrivate ? u.privateBytes : w->mostPrivate;
    w->leastPiece = u.spaceLargest < w->leastPiece ? u.spaceLargest : w->leastPiece;
  }
}
static const char* code_name(DWORD code) {
  switch (code) {
    case 0: return "ended from outside or by a library";
    case 3: return "abort or a failed assertion";
    case 0x80000003u: return "breakpoint";
    case 0xC0000005u: return "access violation";
    case 0xC0000017u: return "out of memory";
    case 0xC000001Du: return "illegal instruction";
    case 0xC0000094u: return "division by zero";
    case 0xC00000FDu: return "stack overflow";
    case 0xC0000374u: return "damaged heap";
    case 0xC0000409u: return "ended by a library: damaged stack or its own abort";
    case 0xE06D7363u: return "C++ exception";
    default: return NULL;
  }
}
/* the log so far (stderr, when that is a file) as dumps/ended_<time>.log */
static void keep_log(void) {
  static wchar_t from[32768];
  HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
  DWORD n = GetFileType(err) == FILE_TYPE_DISK ? GetFinalPathNameByHandleW(err, from, 32768, 0) : 0;
  if (n == 0 || n >= 32768) {
    return;
  }
  HANDLE in = CreateFileW(from, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
  if (in == INVALID_HANDLE_VALUE) {
    return;
  }
  const char* base = getenv("MKGP2PC_DUMP_DIR");
  if (base == NULL || *base == 0) {
    base = "dumps";
  }
  CreateDirectoryA(base, NULL);
  SYSTEMTIME st;
  GetLocalTime(&st);
  char to[700];
  snprintf(to, sizeof(to), "%s/ended_%04u%02u%02u_%02u%02u%02u_%lu.log", base, (unsigned)st.wYear, (unsigned)st.wMonth,
           (unsigned)st.wDay, (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond, (unsigned long)GetCurrentProcessId());
  HANDLE out = CreateFileA(to, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
  if (out != INVALID_HANDLE_VALUE) {
    static char block[65536];
    DWORD got, put;
    while (ReadFile(in, block, sizeof(block), &got, NULL) && got > 0 && WriteFile(out, block, got, &put, NULL)) {
    }
    CloseHandle(out);
    fprintf(stderr, "ended: this log is kept as %s\n", to);
  }
  CloseHandle(in);
}
static void game_ended(DWORD code, const Watch* w, const ResetShare* share) {
  const ULONGLONG end = GetTickCount64();
  const char* name = code_name(code);
  fprintf(stderr, "ended: the game ended with code %08lX%s%s%s after %llu s; ", (unsigned long)code, name != NULL ? " (" : "",
          name != NULL ? name : "", name != NULL ? ")" : "", (end - w->start) / 1000);
  if (share->report != 0) {
    fprintf(stderr, "its report is %s%s\n", share->reportDir, share->report == 1 ? ", not complete" : "");
  } else {
    fprintf(stderr, "it wrote no report itself\n");
  }
  if (w->last != 0) {
    fprintf(stderr,
            "ended: %llu s before the end: address space %llu MB taken, %llu MB free, %llu MB in one piece; private %llu MB; "
            "%d threads. Of the whole run: at most %llu MB taken, at least %llu MB in one piece, private at most %llu MB\n",
            (end - w->last) / 1000, w->now.spaceUsed >> 20, w->now.spaceFree >> 20, w->now.spaceLargest >> 20,
            w->now.privateBytes >> 20, w->now.threads, w->mostTaken >> 20, w->leastPiece >> 20,
            w->mostPrivate >> 20);
  }
  /* (left: the program gave up by itself and said why) */
  if (share->report != 2 && !share->left) {
    fflush(stderr);
    keep_log();
  }
  fflush(stderr);
}

/* The game's window is gone, and the log is nothing a player looks at: says
 * in a window what happened and asks whether to start again. Only when the
 * launcher asks for it (MKGP2PC_END_WINDOW=1): tests and runs from a console
 * must not wait for an answer. */
static int start_again(const ResetShare* share) {
  const char* wanted = getenv("MKGP2PC_END_WINDOW");
  if (wanted == NULL || strcmp(wanted, "1") != 0) {
    return 0;
  }
  typedef int(WINAPI * Box)(HWND, LPCWSTR, LPCWSTR, UINT);
  HMODULE user = LoadLibraryA("user32.dll");
  Box box = user != NULL ? (Box)(void*)GetProcAddress(user, "MessageBoxW") : NULL;
  if (box == NULL) {
    return 0;
  }
  const wchar_t* text =
      share->deviceLost == 3
          ? L"ゲームが使えるメモリ（32 ビットのプログラムの 4 GB）がほとんど埋まったため、ゲームを終わりました。\n\n"
            L"ランチャーで「高解像度のテクスチャ」と「アンチエイリアス」を切ると、使う量が減ります。\n\n"
            L"カードと記録は、最後に保存したところまで残っています。途中だったレースは残りません。\n\n"
            L"詳しい記録は gfx.log と dumps フォルダにあります。\n\nもう一度起動しますか？"
      : share->deviceLost == 2
          ? L"グラフィックカードのメモリが足りなくなったため、画面を描けなくなりました。ゲームを終わりました。\n\n"
            L"ほかのゲームやブラウザーを閉じるか、ランチャーで「高解像度のテクスチャ」と「アンチエイリアス」を切り、"
            L"「窓の大きさ」を小さくしてください。\n\n"
            L"カードと記録は、最後に保存したところまで残っています。途中だったレースは残りません。\n\nもう一度起動しますか？"
      : share->deviceLost
          ? L"グラフィックドライバーが止まったか、入れ替わったため、画面を描けなくなりました。ゲームを終わりました。\n\n"
            L"カードと記録は、最後に保存したところまで残っています。途中だったレースは残りません。\n\nもう一度起動しますか？"
          : L"ゲームが途中で異常終了しました。\n\n原因を調べるための記録が gfx.log と dumps フォルダに残っています。\n\nもう一度起動しますか？";
  static wchar_t withNote[1400];
  wchar_t note[700];
  if (share->discNote[0] != 0 && !share->deviceLost &&
      MultiByteToWideChar(CP_UTF8, 0, share->discNote, -1, note, 700) > 0) {
    swprintf(withNote, 1400, L"%ls\n\n%ls", note, text);
    text = withNote;
  }
  const int answer = box(NULL, text, L"mkgp2-pc", MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
  fprintf(stderr, "ended: the window said so; start again: %s\n", answer == IDYES ? "yes" : "no");
  fflush(stderr);
  return answer == IDYES;
}

/* Returns only when no game process could be started. */
static void supervise(void) {
  SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
  HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(ResetShare), NULL);
  ResetShare* share = map != NULL ? (ResetShare*)MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ResetShare)) : NULL;
  if (share == NULL) {
    return;
  }
  wchar_t text[32];
  swprintf(text, 32, L"%lu", (unsigned long)(uintptr_t)map);
  SetEnvironmentVariableW(L"MKGP2PC_RESET_MAP", text);
  static wchar_t exe[32768];
  DWORD len = GetModuleFileNameW(NULL, exe, 32768);
  if (len == 0 || len >= 32768) {
    SetEnvironmentVariableW(L"MKGP2PC_RESET_MAP", NULL);
    return;
  }
  /* The game ends with the supervisor, however that one ends. */
  HANDLE job = CreateJobObjectW(NULL, NULL);
  if (job != NULL) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    memset(&limits, 0, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
  }
  for (int run = 0;; ++run) {
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    /* CreateProcess may write to the command line it is given. */
    size_t chars = wcslen(GetCommandLineW()) + 1;
    wchar_t* command = (wchar_t*)malloc(chars * sizeof(wchar_t));
    if (command == NULL) {
      break;
    }
    memcpy(command, GetCommandLineW(), chars * sizeof(wchar_t));
    /* Started without a console (the launcher): the game gets none either. */
    DWORD flags = GetConsoleWindow() != NULL ? 0 : CREATE_NO_WINDOW;
    share->report = share->left = share->deviceLost = 0;
    share->discNote[0] = 0;
    BOOL ok = CreateProcessW(exe, command, NULL, NULL, TRUE, flags, NULL, NULL, &si, &pi);
    free(command);
    if (!ok) {
      if (run == 0) {
        break; /* the game runs in this process, without resets */
      }
      fprintf(stderr, "reset: the game could not be started again (error %lu)\n", (unsigned long)GetLastError());
      fflush(NULL);
      ExitProcess(1);
    }
    if (job != NULL) {
      AssignProcessToJobObject(job, pi.hProcess);
    }
    CloseHandle(pi.hThread);
    Watch watch;
    watch_game(pi.hProcess, &watch);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    int again = 0;
    if (code != RESET_EXIT_CODE && (code != 0 || !share->left)) {
      game_ended(code, &watch, share);
      if (!share->left) {
        again = start_again(share);
      }
    }
    CloseHandle(pi.hProcess);
    if (again) {
      share->size = 0; /* from the start, not into the test mode */
      continue;
    }
    if (code != RESET_EXIT_CODE) {
      ExitProcess(code);
    }
    next_script();
  }
  SetEnvironmentVariableW(L"MKGP2PC_RESET_MAP", NULL);
  if (job != NULL) {
    CloseHandle(job);
  }
  UnmapViewOfFile(share);
  CloseHandle(map);
}

/* (priority 101: with the first start-up functions, before the game's
 * static initialisers; the supervisor never gets to those) */
__attribute__((constructor(101))) static void reset_start(void) {
  const char* text = getenv("MKGP2PC_RESET_MAP");
  if (text == NULL) {
    if (getenv("MKGP2PC_NO_SUPERVISOR") == NULL) {
      supervise();
    }
    return;
  }
  HANDLE map = (HANDLE)(uintptr_t)strtoul(text, NULL, 10);
  s_share = (ResetShare*)MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ResetShare));
  if (s_share == NULL) {
    return;
  }
  if (s_share->size > 0 && s_share->size <= REGION_MAX) {
    s_savedSize = s_share->size;
    memcpy(s_saved, s_share->bytes, s_savedSize);
    fprintf(stderr, "reset: started again, %u bytes saved, first word %u\n", (unsigned)s_savedSize, (unsigned)*(uint32_t*)s_saved);
  }
  s_share->size = 0;
}

static void restart(void) {
  uint32_t size = next_size();
  if (s_share == NULL) {
    fprintf(stderr, "reset: nothing supervises this process (MKGP2PC_NO_SUPERVISOR?); leaving\n");
    mkgp2pc_baseboard_flush();
    fflush(NULL);
    TerminateProcess(GetCurrentProcess(), 0);
    _exit(0);
  }
  memcpy(s_share->bytes, s_nextStart, size);
  s_share->size = size;
  fprintf(stderr, "reset: starting again, %u bytes saved\n", (unsigned)size);
  mkgp2pc_baseboard_flush();
  fflush(NULL);
  TerminateProcess(GetCurrentProcess(), RESET_EXIT_CODE);
  _exit(0);
}

#else

void mkgp2pc_reset_report(const char* dir, int done) { (void)dir, (void)done; }
void mkgp2pc_reset_leaving(void) {}
void mkgp2pc_reset_device_lost(void) {}
void mkgp2pc_reset_gpu_full(void) {}
void mkgp2pc_reset_space_full(void) {}
void mkgp2pc_reset_disc_note(const char* text) { (void)text; }

__attribute__((constructor(101))) static void reset_start(void) {
  const char* text = getenv("MKGP2PC_SAVED_REGION");
  if (text == NULL) {
    return;
  }
  uint32_t n = 0;
  unsigned byte;
  while (n < REGION_MAX && sscanf(text + 2 * n, "%2x", &byte) == 1) {
    s_saved[n++] = (uint8_t)byte;
  }
  s_savedSize = n;
  unsetenv("MKGP2PC_SAVED_REGION");
  if (n >= 4) {
    fprintf(stderr, "reset: started again, %u bytes saved, first word %u\n", (unsigned)n, (unsigned)*(uint32_t*)s_saved);
  }
}

/* Every descriptor but the three standard ones ends with this image. execv
 * keeps open files and sockets that were not opened close-on-exec: the
 * control port's listening socket among them, which kept the port taken, so
 * the program after the reset could not open it ("cannot be opened") and a
 * connected client waited for an answer from no one. The link's sockets
 * would stay bound the same way. */
static void close_on_exec_all(void) {
  DIR* d = opendir("/proc/self/fd");
  if (d == NULL) {
    return;
  }
  int own = dirfd(d);
  struct dirent* e;
  while ((e = readdir(d)) != NULL) {
    int fd = atoi(e->d_name);
    if (fd > 2 && fd != own) {
      fcntl(fd, F_SETFD, fcntl(fd, F_GETFD) | FD_CLOEXEC);
    }
  }
  closedir(d);
}

static void restart(void) {
  uint32_t size = next_size();
  static char text[2 * REGION_MAX + 1];
  for (uint32_t i = 0; i < size; ++i) {
    sprintf(text + 2 * i, "%02x", ((const uint8_t*)s_nextStart)[i]);
  }
  setenv("MKGP2PC_SAVED_REGION", text, 1);
  const char* script = getenv("MKGP2PC_RESET_SCRIPT_FILE");
  unsetenv("MKGP2PC_SCRIPT");
  if (script != NULL) {
    setenv("MKGP2PC_SCRIPT_FILE", script, 1);
    unsetenv("MKGP2PC_RESET_SCRIPT_FILE");
  } else {
    unsetenv("MKGP2PC_SCRIPT_FILE");
  }
  /* the arguments of this process, as the kernel keeps them */
  static char args[4096];
  static char* argv[64];
  int argc = 0;
  FILE* f = fopen("/proc/self/cmdline", "rb");
  if (f != NULL) {
    size_t got = fread(args, 1, sizeof(args) - 1, f);
    fclose(f);
    for (size_t at = 0; at < got && argc < 63; at += strlen(args + at) + 1) {
      argv[argc++] = args + at;
    }
  }
  if (argc == 0) {
    argv[argc++] = "mkgp2-pc";
  }
  argv[argc] = NULL;
  fprintf(stderr, "reset: starting again, %u bytes saved\n", (unsigned)size);
  mkgp2pc_baseboard_flush();
  fflush(NULL);
  close_on_exec_all();
#ifdef MKGP2PC_SANITIZE
  /* the coverage build (link_census.py --coverage) writes what this image
   * reached: the exec skips the exit handlers that would */
  __sanitizer_cov_dump();
#endif
  execv("/proc/self/exe", argv);
  perror("reset: execv");
  _exit(1);
}

#endif

void OSResetSystem(int reset, uint32_t resetCode, int forceMenu) {
  (void)reset, (void)resetCode, (void)forceMenu; /* the game only ever asks for a restart: (0, 0, 0) */
  restart();
}
