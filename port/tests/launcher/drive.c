/* Two small Windows programs for port/tools/launcher_check.py.
 *
 * -DSTANDIN: takes the place of mkgp2-gfx.exe. It writes the MKGP2*
 * variables it was started with (that is all the settings program hands
 * over) and ends with the exit code in STANDIN_EXIT.
 *
 * Otherwise: works every control of the settings program's window as a user
 * would, starts the "game" after each change and prints what came out.
 *   drive.exe <gfx.log> <seconds>
 * Without arguments it closes the message box that `--run` may show.
 */
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static void utf8(const wchar_t* text) {
  char out[8192];
  int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, out, sizeof(out), NULL, NULL);
  if (n > 0) fputs(out, stdout);
}

#ifdef STANDIN
int main(void) {
  wchar_t code[16] = L"0";
  wchar_t* all = GetEnvironmentStringsW();
  for (wchar_t* p = all; *p != 0; p += wcslen(p) + 1) {
    if (wcsncmp(p, L"MKGP2", 5) == 0) {
      utf8(p);
      fputs("\n", stdout);
    }
  }
  fputs("end\n", stdout);
  fflush(stdout);
  wchar_t wait[16] = L"0"; /* STANDIN_SLEEP: milliseconds to stay, as a game would (place_check.py) */
  GetEnvironmentVariableW(L"STANDIN_SLEEP", wait, 16);
  Sleep((DWORD)wcstoul(wait, NULL, 0));
  GetEnvironmentVariableW(L"STANDIN_EXIT", code, 16);
  return (int)wcstoul(code, NULL, 0);
}
#else

static HWND g_main;
static DWORD g_pid;
static DWORD g_of; /* DRIVE_PID: the settings program meant, when several are open; 0 any */
static HWND find(const wchar_t* cls) {
  for (HWND w = NULL; (w = FindWindowExW(NULL, w, cls, NULL)) != NULL;) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (g_of == 0 || pid == g_of) return w;
  }
  return NULL;
}
static const char* g_log;

static void fail(const char* what) {
  printf("FAIL %s\n", what);
  fflush(stdout);
  exit(1);
}

/* An answer within 5 seconds, or the program hangs. */
static LRESULT ask(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  DWORD_PTR out = 0;
  if (!SendMessageTimeoutW(w, msg, wp, lp, SMTO_NORMAL, 5000, &out)) {
    fail(IsWindow(g_main) ? "the window does not answer" : "the window is gone");
  }
  return (LRESULT)out;
}

/* A visible window of the program other than its main one. */
static HWND g_other;
static BOOL CALLBACK other(HWND w, LPARAM lp) {
  DWORD pid;
  (void)lp;
  GetWindowThreadProcessId(w, &pid);
  if (pid == g_pid && w != g_main && IsWindowVisible(w)) {
    g_other = w;
    return FALSE;
  }
  return TRUE;
}
/* What a click on its "cancel" does, or on its only button, or on "no": a message with
 * OK alone has that one under IDCANCEL on Windows and under IDOK on Wine. */
static void press(HWND box) {
  HWND b = GetDlgItem(box, IDCANCEL);
  if (b == NULL) b = GetDlgItem(box, IDOK);
  if (b == NULL) b = GetDlgItem(box, IDNO); /* a question: no */
  if (b != NULL) PostMessageW(box, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(b), BN_CLICKED), (LPARAM)b);
}
/* `wait`: how long one may take to come up, in steps of 50 ms. */
static int close_others(int wait) {
  int seen = 0;
  for (int i = 0; i < wait + 100; i++) {
    wchar_t title[128] = L"";
    g_other = NULL;
    EnumWindows(other, 0);
    if (g_other == NULL) {
      /* a window that is about to open has disabled the main one already */
      if ((seen || i > wait) && IsWindowEnabled(g_main)) break;
      Sleep(50);
      continue;
    }
    if (!seen) {
      wchar_t text[600] = L"";
      GetWindowTextW(g_other, title, 128);
      GetDlgItemTextW(g_other, 0xFFFF, text, 600);
      for (wchar_t* c = text; *c != 0; c++) {
        if (*c == L'\r' || *c == L'\n') *c = L' ';
      }
      fputs("  window: ", stdout);
      utf8(title);
      if (text[0] != 0) {
        fputs(": ", stdout);
        utf8(text);
      }
      fputs("\n", stdout);
    }
    seen = 1;
    press(g_other);
    PostMessageW(g_other, WM_CLOSE, 0, 0);
    Sleep(100);
  }
  if (g_other != NULL) {
    wchar_t cls[64] = L"";
    DWORD_PTR none;
    GetClassNameW(g_other, cls, 64);
    printf("window %p, class %ls, answers %d, enabled %d, main enabled %d\n", (void*)g_other, cls,
           SendMessageTimeoutW(g_other, WM_NULL, 0, 0, SMTO_NORMAL, 1000, &none) != 0, IsWindowEnabled(g_other), IsWindowEnabled(g_main));
    fail("a window stays open");
  }
  return seen;
}

static HWND g_start, g_save;

static void start(const char* what, int n) {
  char line[4096];
  printf("== %s %d\n", what, n);
  for (int i = 0; i < 200 && IsWindow(g_main) && !(IsWindowEnabled(g_main) && IsWindowEnabled(g_start)); i++) Sleep(50);
  remove(g_log);
  PostMessageW(g_start, BM_CLICK, 0, 0);
  /* until the game has a log or a message is up; the first message of a run
   * takes Windows a while */
  for (int i = 0; i < 200 && IsWindow(g_main) && IsWindowEnabled(g_main); i++) {
    FILE* f = fopen(g_log, "r");
    if (f != NULL) {
      fclose(f);
      break;
    }
    Sleep(25);
  }
  Sleep(50);
  if (close_others(4)) return; /* it said why it does not start */
  for (int i = 0; !IsWindowEnabled(g_start); i++) {
    if (!IsWindow(g_main)) break;
    if (i > 200) fail("the game does not end");
    Sleep(50);
  }
  DWORD_PTR none;
  if (!SendMessageTimeoutW(g_main, WM_NULL, 0, 0, SMTO_NORMAL, 5000, &none) && !IsWindow(g_main)) { /* 起動後に閉じる */
    printf("closed\nOK\n");
    exit(0);
  }
  FILE* f = fopen(g_log, "r");
  if (f == NULL) fail("no log");
  while (fgets(line, sizeof(line), f) != NULL) fputs(line, stdout);
  fclose(f);
  close_others(2); /* what it says after the game (a DLL that could not be loaded) */
  fflush(stdout);
}

static HWND g_ctl[200];
static int g_n;
static BOOL CALLBACK child(HWND w, LPARAM lp) {
  (void)lp;
  if (g_n < 200) g_ctl[g_n++] = w;
  return TRUE;
}

static void click(HWND w, int x, int y) {
  PostMessageW(w, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
  PostMessageW(w, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
  Sleep(30);
  ask(g_main, WM_NULL, 0, 0);
}

int main(int argc, char** argv) {
  static wchar_t big[6000], kept[4096];
  HWND tab = NULL, list = NULL;
  double limit = argc > 2 ? atof(argv[2]) : 60;
  DWORD began = GetTickCount();
  g_log = argc > 1 ? argv[1] : "";
  if (getenv("DRIVE_PID") != NULL) g_of = (DWORD)strtoul(getenv("DRIVE_PID"), NULL, 10);
  setvbuf(stdout, NULL, _IOFBF, 65536);
  if (argc == 1) { /* the message of --run: read it, close it */
    HWND box;
    if ((box = find(L"#32770")) == NULL) return 2;
    wchar_t text[600] = L"";
    /* the window can be found a moment before its text and button are in it */
    for (int i = 0; i < 100 && GetDlgItemTextW(box, 0xFFFF, text, 600) == 0; i++) Sleep(20);
    utf8(text);
    press(box);
    for (int i = 0; i < 100 && IsWindow(box); i++) Sleep(30);
    return IsWindow(box);
  }
  for (int i = 0; i < 400 && g_main == NULL; i++) {
    Sleep(50);
    g_main = find(L"Mkgp2Launcher");
  }
  if (g_main == NULL) fail("no window");
  GetWindowThreadProcessId(g_main, &g_pid);
  /* found while it is still being made on a busy computer: until it is shown */
  for (int t = 0; t < 200 && (g_start == NULL || g_save == NULL || !IsWindowVisible(g_main)); t++) {
    Sleep(100);
    g_n = 0;
    EnumChildWindows(g_main, child, 0);
    for (int i = 0; i < g_n; i++) {
      wchar_t text[64] = L"";
      GetWindowTextW(g_ctl[i], text, 64);
      if (wcscmp(text, L"ゲームを起動") == 0) g_start = g_ctl[i];
      if (wcscmp(text, L"保存") == 0) g_save = g_ctl[i];
    }
  }
  Sleep(200);
  if (g_start == NULL || g_save == NULL) fail("no start button");
  start("as it opens", 0);
  if (limit > 0) {
    for (int i = 0; i < 5999; i++) big[i] = L"x=;,%s\\\"あ"[i % 9];
    for (int i = 0; i < g_n; i++) {
      wchar_t cls[32], text[64] = L"";
      LONG style = GetWindowLongW(g_ctl[i], GWL_STYLE);
      if (GetTickCount() - began > (DWORD)(limit * 1000)) fail("too slow");
      GetClassNameW(g_ctl[i], cls, 32);
      if (lstrcmpiW(cls, WC_TABCONTROLW) == 0) {
        tab = g_ctl[i];
      } else if (lstrcmpiW(cls, WC_LISTVIEWW) == 0) {
        list = g_ctl[i];
        for (int y = 5; y < 190; y += 60) click(list, 260, y);
      } else if (lstrcmpiW(cls, WC_COMBOBOXW) == 0) {
        int n = (int)ask(g_ctl[i], CB_GETCOUNT, 0, 0), was = (int)ask(g_ctl[i], CB_GETCURSEL, 0, 0);
        for (int k = 0; k <= n; k++) { /* the last step puts it back */
          ask(g_ctl[i], CB_SETCURSEL, (WPARAM)(k < n ? k : was), 0);
          ask(g_main, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(g_ctl[i]), CBN_SELCHANGE), (LPARAM)g_ctl[i]);
          start("list", GetDlgCtrlID(g_ctl[i]) * 100 + k);
        }
      } else if (lstrcmpiW(cls, WC_EDITW) == 0) {
        DWORD_PTR got;
        SendMessageTimeoutW(g_ctl[i], WM_GETTEXT, 4096, (LPARAM)kept, SMTO_NORMAL, 5000, &got);
        for (int k = 0; k < 3; k++) {
          ask(g_ctl[i], WM_SETTEXT, 0, (LPARAM)(k == 0 ? big : k == 1 ? L"-99999999999999" : kept));
          start("text", GetDlgCtrlID(g_ctl[i]) * 100 + k);
        }
      } else if (lstrcmpiW(cls, WC_BUTTONW) == 0 && g_ctl[i] != g_start) {
        GetWindowTextW(g_ctl[i], text, 64);
        if ((style & BS_TYPEMASK) == BS_AUTOCHECKBOX) {
          /* closing the window on start would end the run; the tool has a file with it */
          if (wcscmp(text, L"起動後に閉じる") == 0) continue;
          for (int k = 0; k < 2; k++) {
            ask(g_ctl[i], BM_CLICK, 0, 0);
            start("check", GetDlgCtrlID(g_ctl[i]) * 100 + k);
          }
        } else if (wcsstr(text, L"を開く") == NULL) { /* those start another program */
          fputs("-- button ", stdout);
          utf8(text);
          fputs("\n", stdout);
          PostMessageW(g_ctl[i], BM_CLICK, 0, 0);
          /* Windows takes its time over the first window to choose a file */
          int opens = wcsstr(text, L"選ぶ") != NULL;
          if (!close_others(opens ? 400 : 20) && opens) fail("no window to choose a file");
          ask(g_main, WM_NULL, 0, 0);
          start("button", GetDlgCtrlID(g_ctl[i]));
        }
      }
    }
    for (int x = 10; tab != NULL && x < 520; x += 15) click(tab, x, 10);
    start("the end", 0);
  }
  PostMessageW(g_main, WM_CLOSE, 0, 0);
  for (int i = 0; i < 100 && IsWindow(g_main); i++) Sleep(50);
  if (IsWindow(g_main)) fail("the window does not close");
  printf("OK\n");
  return 0;
}
#endif
