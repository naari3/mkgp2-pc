/*
 * mkgp2-launcher.exe: the settings program of the Windows build.
 *
 * The game program (mkgp2-gfx.exe) takes its settings from environment
 * variables (docs/port/launcher.md lists them). This program shows them as
 * a window, keeps them in mkgp2-pc.ini next to itself and starts the game
 * with the variables set, the log going to gfx.log as run-gfx.cmd does.
 *
 *   mkgp2-launcher.exe          the window
 *   mkgp2-launcher.exe --run    start the game with the saved settings, no window
 *
 * Plain Win32, no library of the port and no game code: it builds alone
 * (port/launcher/build.sh). This file is UTF-8; the texts are Japanese.
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "disc_check.h"

#define GAME_EXE L"mkgp2-gfx.exe"
#define INI_NAME L"mkgp2-pc.ini"
#define LOG_NAME L"gfx.log"
static wchar_t g_logName[32] = LOG_NAME; /* the log of the game this launcher started last */
#define LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ---- settings ---------------------------------------------------------- */

#define KEY_SLOTS 2
typedef struct {
  const wchar_t* id;    /* the name in MKGP2PC_KEYS and in the ini file */
  const wchar_t* label;
  int defaults[KEY_SLOTS]; /* USB keyboard usages = SDL scancodes */
} KeyAction;

static const KeyAction kActions[] = {
    {L"left", L"ハンドル 左", {80, 0}},
    {L"right", L"ハンドル 右", {79, 0}},
    {L"accel", L"アクセル", {82, 29}},
    {L"brake", L"ブレーキ", {81, 27}},
    {L"item", L"アイテム", {44, 40}},
    {L"cancel", L"キャンセル (マリオボタン)", {225, 0}},
    {L"coin", L"コイン", {34, 6}},
    {L"card", L"カード挿入", {12, 0}},
    {L"test", L"テスト", {58, 0}},
    {L"service", L"サービス", {59, 0}},
    {L"pause", L"一時停止", {19, 0}},
    {L"step", L"コマ送り", {18, 0}},
    {L"fast", L"全速 (切り替え)", {67, 0}},
    {L"fasthold", L"全速 (押下中)", {43, 0}},
    {L"dump", L"ダンプ", {66, 0}},
    {L"hires", L"高解像度 (切り替え)", {65, 0}},
    {L"menu", L"メニュー", {41, 0}},
    {L"back", L"一つ前の画面に戻る", {42, 0}},
    {L"debug", L"デバッグ表示 (切り替え)", {60, 0}},
    {L"debugpage", L"デバッグ表示のページ送り", {61, 0}},
    {L"devup", L"開発用 上", {75, 0}},
    {L"devdown", L"開発用 下", {78, 0}},
    {L"devstart", L"開発用 決定/戻る", {77, 0}},
    {L"devsub", L"開発用 サブ", {74, 0}},
};
#define ACTIONS LEN(kActions)

/* MKGP2PC_LINK_MODE (docs/port/cabinet_link.md); the first is the default */
static const wchar_t* const kLinkModes[] = {L"solo", L"network", L"ask", L"arcade"};
static const wchar_t* const kLinkModeNames[] = {L"ひとりで遊ぶ", L"通信対戦", L"ゲーム内で選ぶ", L"アーケード方式"};

typedef struct {
  wchar_t iso[MAX_PATH];
  int card;
  wchar_t cardFile[MAX_PATH];
  int closeOnStart;
  int bootSkip;
  wchar_t camera[256]; /* MKGP2PC_CAMERA: "" none, otherwise a device's name */
  int wide;            /* 16:9 instead of 4:3 */
  int wideHudEdge;     /* 16:9: the race HUD and the menu screens' corner parts at the edges, not where 4:3 has them */
  int scale;           /* window height in hundredths of 480 lines: 150 = 720 */
  wchar_t backend[16]; /* "" = the library's own choice */
  int resizable;
  int fullscreen; /* borderless, Alt+Enter in the game (docs/port/fullscreen.md) */
  int shadowSmooth;
  int fast;
  int asyncPipelines;
  int goodsDisc;
  int hires;
  int aa; /* anti-aliasing: bit 0 = MSAA 4x, bit 1 = supersampling 2x */
  int linkMode; /* index into kLinkModes */
  int pcbId; /* 1..4, 0 = not given: 1, or with a room the first free one */
  wchar_t peers[256];
  wchar_t room[64];
  wchar_t server[200];
  /* a TURN relay for when direct does not get through (internet_play.md),
   * only in the file, no field in the window: "auto" "1" "0", host:port,
   * its user and password. Without turn the rendezvous server names one. */
  wchar_t relay[8], turn[160], turnUser[160], turnPass[160];
  wchar_t port[16];
  int keys[ACTIONS][KEY_SLOTS];
  /* the controller (MKGP2PC_PAD): row 0 is the wheel, row i + 1 is kActions[i].
   * A row holds a source as the game reads it ("a2~", "b3"), "" for the
   * game's default and "-" for nothing. */
  int padOn, padRumble;
  int padForce; /* [pad] force=0..100, percent of the wheel's motor; 0 off (no field in the window yet) */
  wchar_t padDevice[128]; /* "" = the game's own choice */
  wchar_t padDeadzone[8], padRange[8], padCurve[8], padPedalCurve[8], padPedalRange[8];
  wchar_t pad[ACTIONS + 1][24];
  wchar_t extra[2048]; /* NAME=VALUE lines, CR LF between them */
} Settings;

static Settings g_set;
static wchar_t g_dir[MAX_PATH]; /* where this program is, with the last backslash */
/* the longest name the game reads or writes inside its folder:
 * hires\models\tex1_1024x1024_<16>_<16>_14_mip10.png (75), dumps\crash_...\gx_fifo_prev.bin.gz (50) */
#define DEEPEST_FILE 80
static wchar_t g_ini[MAX_PATH];

static void defaults_keys(Settings* s) {
  for (int i = 0; i < ACTIONS; i++) {
    for (int k = 0; k < KEY_SLOTS; k++) {
      s->keys[i][k] = kActions[i].defaults[k];
    }
  }
}

static void defaults(Settings* s) {
  ZeroMemory(s, sizeof(*s));
  s->card = 1;
  s->scale = 100;
  s->shadowSmooth = 1;
  s->pcbId = 1;
  s->padOn = 1;
  s->padRumble = 1;
  defaults_keys(s);
}

#define PAD_ROWS (ACTIONS + 1)
static const wchar_t* pad_id(int row) { return row == 0 ? L"steer" : kActions[row - 1].id; }
static const wchar_t* pad_label(int row) { return row == 0 ? L"ハンドル" : kActions[row - 1].label; }

static int keys_are_default(const Settings* s) {
  for (int i = 0; i < ACTIONS; i++) {
    for (int k = 0; k < KEY_SLOTS; k++) {
      if (s->keys[i][k] != kActions[i].defaults[k]) return 0;
    }
  }
  return 1;
}

static int clampi(int v, int lo, int hi, int def) { return v < lo || v > hi ? def : v; }

static void ini_str(const wchar_t* key, wchar_t* out, int size) {
  GetPrivateProfileStringW(L"settings", key, out, out, (DWORD)size, g_ini);
}
static int ini_int(const wchar_t* key, int def) { return (int)GetPrivateProfileIntW(L"settings", key, def, g_ini); }

static void load_settings(Settings* s) {
  defaults(s);
  ini_str(L"iso", s->iso, LEN(s->iso));
  s->card = ini_int(L"card", 1) != 0;
  ini_str(L"card_file", s->cardFile, LEN(s->cardFile));
  s->closeOnStart = ini_int(L"close_on_start", 0) != 0;
  s->bootSkip = ini_int(L"boot_skip", 0) != 0;
  ini_str(L"camera", s->camera, LEN(s->camera));
  s->wide = ini_int(L"wide", 0) != 0;
  {
    wchar_t text[16] = L"";
    ini_str(L"wide_hud", text, LEN(text));
    s->wideHudEdge = wcscmp(text, L"edge") == 0;
  }
  {
    wchar_t text[16] = L"1";
    ini_str(L"scale", text, LEN(text));
    s->scale = clampi((int)(wcstod(text, NULL) * 100 + 0.5), 25, 800, 100);
  }
  ini_str(L"backend", s->backend, LEN(s->backend));
  s->resizable = ini_int(L"resizable", 0) != 0;
  s->fullscreen = ini_int(L"fullscreen", 0) != 0;
  s->shadowSmooth = ini_int(L"shadow_smooth", 1) != 0;
  s->fast = ini_int(L"fast", 0) != 0;
  s->asyncPipelines = ini_int(L"async_pipelines", 0) != 0;
  s->goodsDisc = ini_int(L"goods_disc", 0) != 0;
  s->hires = ini_int(L"hires", 0) != 0;
  s->aa = clampi(ini_int(L"aa", 0), 0, 3, 0);
  {
    wchar_t text[16] = L"";
    ini_str(L"link_mode", text, LEN(text));
    for (int i = 0; i < LEN(kLinkModes); i++) {
      if (wcscmp(text, kLinkModes[i]) == 0) s->linkMode = i;
    }
  }
  s->pcbId = clampi(ini_int(L"pcb_id", 1), 0, 4, 1);
  ini_str(L"room", s->room, LEN(s->room));
  ini_str(L"server", s->server, LEN(s->server));
  ini_str(L"relay", s->relay, LEN(s->relay));
  ini_str(L"turn", s->turn, LEN(s->turn));
  ini_str(L"turn_user", s->turnUser, LEN(s->turnUser));
  ini_str(L"turn_pass", s->turnPass, LEN(s->turnPass));
  ini_str(L"peers", s->peers, LEN(s->peers));
  ini_str(L"port", s->port, LEN(s->port));
  for (int i = 0; i < ACTIONS; i++) {
    wchar_t text[64], missing[] = L"?";
    GetPrivateProfileStringW(L"keys", kActions[i].id, missing, text, LEN(text), g_ini);
    if (text[0] == L'?') continue; /* not in the file: the default stays */
    wchar_t* p = text;
    for (int k = 0; k < KEY_SLOTS; k++) {
      s->keys[i][k] = clampi((int)wcstol(p, &p, 10), 0, 511, 0);
      if (*p == L',') p++;
    }
  }
  s->padOn = (int)GetPrivateProfileIntW(L"pad", L"on", 1, g_ini) != 0;
  s->padRumble = (int)GetPrivateProfileIntW(L"pad", L"rumble", 1, g_ini) != 0;
  s->padForce = clampi((int)GetPrivateProfileIntW(L"pad", L"force", 0, g_ini), 0, 100, 0);
  GetPrivateProfileStringW(L"pad", L"device", L"", s->padDevice, LEN(s->padDevice), g_ini);
  GetPrivateProfileStringW(L"pad", L"deadzone", L"", s->padDeadzone, LEN(s->padDeadzone), g_ini);
  GetPrivateProfileStringW(L"pad", L"range", L"", s->padRange, LEN(s->padRange), g_ini);
  GetPrivateProfileStringW(L"pad", L"curve", L"", s->padCurve, LEN(s->padCurve), g_ini);
  GetPrivateProfileStringW(L"pad", L"pedalrange", L"", s->padPedalRange, LEN(s->padPedalRange), g_ini);
  GetPrivateProfileStringW(L"pad", L"pedalcurve", L"", s->padPedalCurve, LEN(s->padPedalCurve), g_ini);
  for (int i = 0; i < PAD_ROWS; i++) {
    GetPrivateProfileStringW(L"pad", pad_id(i), L"", s->pad[i], LEN(s->pad[i]), g_ini);
  }
  /* [env]: the section's lines as they are */
  static wchar_t section[4096];
  DWORD n = GetPrivateProfileSectionW(L"env", section, LEN(section), g_ini);
  s->extra[0] = 0;
  for (wchar_t* line = section; n != 0 && *line != 0; line += wcslen(line) + 1) {
    if (wcslen(s->extra) + wcslen(line) + 3 < (size_t)LEN(s->extra)) {
      wcscat(s->extra, line);
      wcscat(s->extra, L"\r\n");
    }
  }
}

/* Saving: the settings go into mkgp2-pc.ini.new (a copy of the file, so
 * that lines of others stay), which is flushed to the disk and then put in
 * the file's place whole. A program killed or a power cut in between leaves
 * the old file or the new one, never a part; a write that fails (no room, a
 * read-only file, another program holding it) leaves the old file and says
 * why (save_problem). Until 2027-01-01 every line was written into the file
 * itself and only the first write was looked at. */
static wchar_t g_iniNew[MAX_PATH + 8];
static const wchar_t* g_iniOut = g_ini;
static DWORD g_iniErr; /* the first failure of this save; 0 none */
enum { INI_READ_ONLY = 0x20000001u };
static void ini_put(const wchar_t* section, const wchar_t* key, const wchar_t* value) {
  if (!WritePrivateProfileStringW(section, key, value, g_iniOut) && g_iniErr == 0) {
    g_iniErr = GetLastError() != 0 ? GetLastError() : ERROR_WRITE_FAULT;
  }
}
static void ini_section(const wchar_t* section, const wchar_t* lines) {
  if (!WritePrivateProfileSectionW(section, lines, g_iniOut) && g_iniErr == 0) {
    g_iniErr = GetLastError() != 0 ? GetLastError() : ERROR_WRITE_FAULT;
  }
}
static int ini_begin(void) {
  static const wchar_t head[] = L"\xFEFF; mkgp2-launcher.exe の設定 (このプログラムが書き換えます)\r\n";
  g_iniErr = 0;
  swprintf(g_iniNew, LEN(g_iniNew), L"%ls.new", g_ini);
  const DWORD attr = GetFileAttributesW(g_ini);
  if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY) != 0) {
    g_iniErr = INI_READ_ONLY;
    return 0;
  }
  if (attr != INVALID_FILE_ATTRIBUTES) {
    if (!CopyFileW(g_ini, g_iniNew, FALSE)) {
      g_iniErr = GetLastError();
      DeleteFileW(g_iniNew); /* a copy cut short by a full disk */
      return 0;
    }
    SetFileAttributesW(g_iniNew, FILE_ATTRIBUTE_NORMAL);
  } else {
    /* A file that starts with the UTF-16 mark is kept in UTF-16 by the
     * profile functions; otherwise paths outside the ANSI code page are lost. */
    HANDLE f = CreateFileW(g_iniNew, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD done = 0;
    const DWORD size = (DWORD)(wcslen(head) * sizeof(wchar_t));
    if (f == INVALID_HANDLE_VALUE) {
      g_iniErr = GetLastError();
      return 0;
    }
    if (!WriteFile(f, head, size, &done, NULL) || done != size) {
      g_iniErr = GetLastError() != 0 ? GetLastError() : ERROR_DISK_FULL;
    }
    CloseHandle(f);
    if (g_iniErr != 0) {
      DeleteFileW(g_iniNew);
      return 0;
    }
  }
  g_iniOut = g_iniNew;
  return 1;
}
static int ini_end(void) {
  g_iniOut = g_ini;
  WritePrivateProfileStringW(NULL, NULL, NULL, g_iniNew); /* flush; always answers FALSE */
  if (g_iniErr == 0) {
    HANDLE f = CreateFileW(g_iniNew, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE || !FlushFileBuffers(f)) {
      g_iniErr = GetLastError() != 0 ? GetLastError() : ERROR_WRITE_FAULT;
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
  }
  if (g_iniErr == 0 && !MoveFileExW(g_iniNew, g_ini, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    g_iniErr = GetLastError() != 0 ? GetLastError() : ERROR_WRITE_FAULT;
  }
  if (g_iniErr != 0) {
    DeleteFileW(g_iniNew);
    return 0;
  }
  return 1;
}
/* Why the settings could not be saved, for a message. */
static void ini_problem(wchar_t* out, size_t size) {
  ULARGE_INTEGER room;
  const int full = GetDiskFreeSpaceExW(g_dir, &room, NULL, NULL) && room.QuadPart < 256 * 1024;
  if (g_iniErr == INI_READ_ONLY) {
    swprintf(out, size, L"%ls が読み取り専用になっています。\n\nエクスプローラーでこのファイルを右クリックし、"
                         L"「プロパティ」の「読み取り専用」のチェックを外してから、もう一度押してください。\n%ls",
             INI_NAME, g_ini);
  } else if (full || g_iniErr == ERROR_DISK_FULL || g_iniErr == ERROR_HANDLE_DISK_FULL) {
    swprintf(out, size, L"ディスクの空きがありません。\n\nゲームはこのフォルダに設定、カード、記録、ログを書きます。"
                         L"空きを作ってから、もう一度押してください。\n%ls", g_dir);
  } else if (g_iniErr == ERROR_SHARING_VIOLATION || g_iniErr == ERROR_LOCK_VIOLATION) {
    swprintf(out, size, L"ほかのプログラム（エディターなど）が %ls を開いています。\n\n閉じてから、もう一度押してください。\n%ls",
             INI_NAME, g_ini);
  } else {
    swprintf(out, size, L"このフォルダに書き込めないようです（エラー %lu）。\n\nゲームはこのフォルダに設定、カード、記録、ログを書きます。"
                         L"読み取り専用のフォルダや Program Files の下なら、ドキュメントの下など書き込めるフォルダへ、"
                         L"フォルダごと移してください。\n%ls",
             (unsigned long)g_iniErr, g_dir);
  }
}

static void put_str(const wchar_t* key, const wchar_t* value) { ini_put(L"settings", key, value); }
static void put_int(const wchar_t* key, int value) {
  wchar_t text[16];
  swprintf(text, LEN(text), L"%d", value);
  put_str(key, text);
}

static int save_settings(const Settings* s) {
  if (!ini_begin()) return 0;
  put_str(L"iso", s->iso);
  put_int(L"card", s->card);
  put_str(L"card_file", s->cardFile);
  put_int(L"close_on_start", s->closeOnStart);
  put_int(L"boot_skip", s->bootSkip);
  put_str(L"camera", s->camera);
  put_int(L"wide", s->wide);
  put_str(L"wide_hud", s->wideHudEdge ? L"edge" : L"center");
  {
    wchar_t text[16];
    swprintf(text, LEN(text), L"%g", s->scale / 100.0);
    put_str(L"scale", text);
  }
  put_str(L"backend", s->backend);
  put_int(L"resizable", s->resizable);
  put_int(L"fullscreen", s->fullscreen);
  put_int(L"shadow_smooth", s->shadowSmooth);
  put_int(L"fast", s->fast);
  put_int(L"async_pipelines", s->asyncPipelines);
  put_int(L"goods_disc", s->goodsDisc);
  put_int(L"hires", s->hires);
  put_int(L"aa", s->aa);
  put_str(L"link_mode", kLinkModes[s->linkMode]);
  put_int(L"pcb_id", s->pcbId);
  put_str(L"peers", s->peers);
  put_str(L"room", s->room);
  put_str(L"server", s->server);
  if (s->relay[0] != 0) put_str(L"relay", s->relay);
  if (s->turn[0] != 0) put_str(L"turn", s->turn);
  if (s->turnUser[0] != 0) put_str(L"turn_user", s->turnUser);
  if (s->turnPass[0] != 0) put_str(L"turn_pass", s->turnPass);
  put_str(L"port", s->port);
  for (int i = 0; i < ACTIONS; i++) {
    wchar_t text[32];
    swprintf(text, LEN(text), L"%d,%d", s->keys[i][0], s->keys[i][1]);
    ini_put(L"keys", kActions[i].id, text);
  }
  /* [pad] holds more names than the actions: "on", "rumble", ... */
  ini_put(L"pad", L"on", s->padOn ? L"1" : L"0");
  ini_put(L"pad", L"rumble", s->padRumble ? L"1" : L"0");
  if (s->padForce > 0) {
    wchar_t force[8];
    swprintf(force, LEN(force), L"%d", s->padForce);
    ini_put(L"pad", L"force", force);
  }
  ini_put(L"pad", L"device", s->padDevice);
  ini_put(L"pad", L"deadzone", s->padDeadzone);
  ini_put(L"pad", L"range", s->padRange);
  ini_put(L"pad", L"curve", s->padCurve);
  ini_put(L"pad", L"pedalrange", s->padPedalRange);
  ini_put(L"pad", L"pedalcurve", s->padPedalCurve);
  for (int i = 0; i < PAD_ROWS; i++) {
    ini_put(L"pad", pad_id(i), s->pad[i]);
  }
  static wchar_t section[4096];
  int n = 0;
  for (const wchar_t* p = s->extra; *p != 0;) {
    size_t len = wcscspn(p, L"\r\n");
    if (len != 0 && n + (int)len + 2 < LEN(section)) {
      memcpy(section + n, p, len * sizeof(wchar_t));
      n += (int)len;
      section[n++] = 0;
    }
    p += len;
    while (*p == L'\r' || *p == L'\n') p++;
  }
  section[n] = 0;
  section[n + 1] = 0;
  ini_section(L"env", section);
  return ini_end();
}

/* ---- keys -------------------------------------------------------------- */

/* Scan code of a Windows key message (set 1) to USB keyboard usage, the
 * number SDL calls scancode. [1] is for keys with the extended bit. */
static const unsigned char kScanToUsage[2][0x80] = {
    {[0x01] = 41, [0x02] = 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, [0x0C] = 45, 46, 42, 43,
     [0x10] = 20, 26, 8, 21, 23, 28, 24, 12, 18, 19, [0x1A] = 47, 48, 40, 224,
     [0x1E] = 4, 22, 7, 9, 10, 11, 13, 14, 15, [0x27] = 51, 52, 53, 225, 49,
     [0x2C] = 29, 27, 6, 25, 5, 17, 16, [0x33] = 54, 55, 56, 229, 85, 226, 44, 57,
     [0x3B] = 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, [0x45] = 83, 71,
     [0x47] = 95, 96, 97, 86, 92, 93, 94, 87, 89, 90, 91, 98, 99,
     [0x57] = 68, 69, [0x70] = 136, [0x73] = 135, [0x79] = 138, [0x7B] = 139, [0x7D] = 137},
    {[0x1C] = 88, [0x1D] = 228, [0x35] = 84, [0x38] = 230, [0x47] = 74, [0x48] = 82, [0x49] = 75,
     [0x4B] = 80, [0x4D] = 79, [0x4F] = 77, [0x50] = 81, [0x51] = 78, [0x52] = 73, [0x53] = 76},
};

static const struct {
  int usage;
  const wchar_t* name;
} kKeyNames[] = {
    {40, L"Enter"}, {41, L"Esc"}, {42, L"Backspace"}, {43, L"Tab"}, {44, L"スペース"},
    {45, L"-"}, {46, L"^ (=)"}, {47, L"@ ([)"}, {48, L"[ (])"}, {49, L"] (\\)"},
    {51, L";"}, {52, L": (')"}, {53, L"半角/全角 (`)"}, {54, L","}, {55, L"."}, {56, L"/"},
    {57, L"CapsLock"}, {71, L"ScrollLock"}, {73, L"Insert"}, {74, L"Home"}, {75, L"PageUp"},
    {76, L"Delete"}, {77, L"End"}, {78, L"PageDown"}, {79, L"→"}, {80, L"←"}, {81, L"↓"}, {82, L"↑"},
    {83, L"NumLock"}, {84, L"テンキー /"}, {85, L"テンキー *"}, {86, L"テンキー -"}, {87, L"テンキー +"},
    {88, L"テンキー Enter"}, {99, L"テンキー ."}, {135, L"ろ (\\)"}, {136, L"カタカナ/ひらがな"},
    {137, L"¥"}, {138, L"変換"}, {139, L"無変換"}, {224, L"左 Ctrl"}, {225, L"左 Shift"},
    {226, L"左 Alt"}, {228, L"右 Ctrl"}, {229, L"右 Shift"}, {230, L"右 Alt"},
};

static const wchar_t* key_name(int usage, wchar_t* buf, int size) {
  if (usage == 0) return L"";
  if (usage >= 4 && usage <= 29) {
    swprintf(buf, size, L"%c", L'A' + usage - 4);
  } else if (usage >= 30 && usage <= 39) {
    swprintf(buf, size, L"%d", (usage - 29) % 10);
  } else if (usage >= 58 && usage <= 69) {
    swprintf(buf, size, L"F%d", usage - 57);
  } else if (usage >= 89 && usage <= 98) {
    swprintf(buf, size, L"テンキー %d", (usage - 88) % 10);
  } else {
    for (int i = 0; i < LEN(kKeyNames); i++) {
      if (kKeyNames[i].usage == usage) return kKeyNames[i].name;
    }
    swprintf(buf, size, L"キー番号 %d", usage);
  }
  return buf;
}

/* ---- starting the game -------------------------------------------------- */

static void env_flag(const wchar_t* name, int on) { SetEnvironmentVariableW(name, on ? L"1" : NULL); }
static void env_text(const wchar_t* name, const wchar_t* value) {
  SetEnvironmentVariableW(name, value != NULL && value[0] != 0 ? value : NULL);
}

static void apply_environment(const Settings* s) {
  wchar_t text[1024];
  /* The game writes the settings changed in its menu (設定) into this file;
   * the name is enough, the game runs in this program's folder. */
  env_text(L"MKGP2PC_INI", INI_NAME);
  env_text(L"MKGP2_ISO", s->iso);
  env_text(L"MKGP2PC_CARD", s->card ? NULL : L"0");
  env_text(L"MKGP2PC_CARD_FILE", s->cardFile);
  env_flag(L"MKGP2PC_BOOT_SKIP", s->bootSkip);
  env_text(L"MKGP2PC_CAMERA", s->camera);
  swprintf(text, LEN(text), L"%g", s->scale / 100.0);
  env_text(L"MKGP2PC_SCALE", s->scale != 100 ? text : NULL);
  env_text(L"MKGP2PC_ASPECT", s->wide ? L"16:9" : NULL);
  env_text(L"MKGP2PC_WIDE_HUD", s->wide && s->wideHudEdge ? L"edge" : NULL);
  env_text(L"MKGP2PC_BACKEND", s->backend);
  env_flag(L"MKGP2PC_RESIZABLE", s->resizable);
  env_flag(L"MKGP2PC_FULLSCREEN", s->fullscreen);
  env_flag(L"MKGP2PC_SHADOW_NEAREST", !s->shadowSmooth);
  env_flag(L"MKGP2PC_FAST", s->fast);
  env_flag(L"MKGP2PC_ASYNC_PIPELINES", s->asyncPipelines);
  env_flag(L"MKGP2PC_GOODS_DISC", s->goodsDisc);
  env_flag(L"MKGP2PC_HIRES", s->hires);
  env_flag(L"MKGP2PC_END_WINDOW", 1); /* reset.c: says so when the game ends by itself */
  env_text(L"MKGP2PC_MSAA", (s->aa & 1) ? L"4" : NULL);
  env_text(L"MKGP2PC_SSAA", (s->aa & 2) ? L"2" : NULL);
  /* solo also switches the link off outright, which is what a game from
   * before MKGP2PC_LINK_MODE understands */
  env_text(L"MKGP2PC_LINK_MODE", kLinkModes[s->linkMode]);
  env_text(L"MKGP2PC_LINK", s->linkMode == 0 ? L"0" : NULL);
  swprintf(text, LEN(text), L"%d", s->pcbId);
  env_text(L"MKGP2PC_PCB_ID", s->pcbId > 0 ? text : NULL);
  env_text(L"MKGP2PC_LINK_ROOM", s->room);
  env_text(L"MKGP2PC_LINK_SERVER", s->server);
  env_text(L"MKGP2PC_LINK_RELAY", s->relay);
  env_text(L"MKGP2PC_LINK_TURN", s->turn);
  env_text(L"MKGP2PC_LINK_TURN_USER", s->turnUser);
  env_text(L"MKGP2PC_LINK_TURN_PASS", s->turnPass);
  env_text(L"MKGP2PC_LINK_PEERS", s->peers);
  env_text(L"MKGP2PC_LINK_PORT", s->port);
  if (keys_are_default(s)) {
    env_text(L"MKGP2PC_KEYS", NULL);
  } else {
    int n = 0;
    for (int i = 0; i < ACTIONS; i++) {
      n += swprintf(text + n, LEN(text) - n, L"%ls%ls=", i ? L";" : L"", kActions[i].id);
      for (int k = 0, any = 0; k < KEY_SLOTS; k++) {
        if (s->keys[i][k] != 0) {
          n += swprintf(text + n, LEN(text) - n, L"%ls%02d", any ? L"," : L"", s->keys[i][k]);
          any = 1;
        }
      }
    }
    env_text(L"MKGP2PC_KEYS", text);
  }
  if (!s->padOn) {
    env_text(L"MKGP2PC_PAD", L"off");
  } else {
    /* only what differs from the game's defaults; nothing differs: not set */
    int n = 0;
    text[0] = 0;
    if (s->padDevice[0] != 0) {
      n += swprintf(text + n, LEN(text) - n, L"device=%.*ls;", (int)wcscspn(s->padDevice, L";"), s->padDevice);
    }
    if (s->padDeadzone[0] != 0) n += swprintf(text + n, LEN(text) - n, L"deadzone=%d;", _wtoi(s->padDeadzone));
    if (s->padRange[0] != 0) n += swprintf(text + n, LEN(text) - n, L"range=%d;", _wtoi(s->padRange));
    if (_wtoi(s->padPedalRange) > 0) n += swprintf(text + n, LEN(text) - n, L"pedalrange=%d;", _wtoi(s->padPedalRange));
    if (s->padCurve[0] != 0 && _wtof(s->padCurve) > 0) n += swprintf(text + n, LEN(text) - n, L"curve=%.2f;", _wtof(s->padCurve));
    if (s->padPedalCurve[0] != 0 && _wtof(s->padPedalCurve) > 0)
      n += swprintf(text + n, LEN(text) - n, L"pedalcurve=%.2f;", _wtof(s->padPedalCurve));
    if (!s->padRumble) n += swprintf(text + n, LEN(text) - n, L"rumble=0;");
    if (s->padForce > 0) n += swprintf(text + n, LEN(text) - n, L"force=%d;", s->padForce);
    for (int i = 0; i < PAD_ROWS; i++) {
      if (s->pad[i][0] != 0) {
        n += swprintf(text + n, LEN(text) - n, L"%ls=%ls;", pad_id(i), s->pad[i][0] == L'-' ? L"" : s->pad[i]);
      }
    }
    env_text(L"MKGP2PC_PAD", text);
  }
  /* the extra lines last: they win over the settings above */
  for (const wchar_t* p = s->extra; *p != 0;) {
    size_t len = wcscspn(p, L"\r\n");
    if (len != 0 && len < (size_t)LEN(text)) {
      memcpy(text, p, len * sizeof(wchar_t));
      text[len] = 0;
      wchar_t* eq = wcschr(text, L'=');
      if (eq != NULL && eq != text) {
        *eq = 0;
        SetEnvironmentVariableW(text, eq[1] != 0 ? eq + 1 : NULL);
      }
    }
    p += len;
    while (*p == L'\r' || *p == L'\n') p++;
  }
}

static void dir_path(wchar_t* out, const wchar_t* name) {
  wcscpy(out, g_dir);
  wcscat(out, name);
}

static HWND g_wnd; /* the window (defined with the others below) */
static int file_exists(const wchar_t* path) {
  DWORD a = GetFileAttributesW(path);
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* The game's files, before it is started (docs/port/dist_files.md). The
 * build writes mkgp2-files.txt with the size of each file the game needs.
 * A file that is missing is named and the game is not started (Windows could
 * not load it). A file of another size (left from another build, broken
 * while copied, or put back on purpose, such as an older mkgp2-gfx.exe) is
 * named with the question whether to start anyway; a yes is kept in the
 * settings file (files_accepted, a sum of those names and sizes), so that
 * the same files are not asked about again. A folder without the list (a
 * build from before it) is not checked, and MKGP2PC_FILES_CHECK=0 skips it.
 * Only the sizes are read: no time. */
static int files_ok(wchar_t* error, int errorSize) {
  wchar_t list[MAX_PATH], skip[4];
  char buf[4096];
  DWORD got = 0;
  error[0] = 0;
  if (GetEnvironmentVariableW(L"MKGP2PC_FILES_CHECK", skip, LEN(skip)) == 1 && skip[0] == L'0') {
    return 1;
  }
  dir_path(list, L"mkgp2-files.txt");
  HANDLE f = CreateFileW(list, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE) {
    return 1;
  }
  int read = ReadFile(f, buf, sizeof(buf) - 1, &got, NULL);
  CloseHandle(f);
  if (!read) {
    return 1;
  }
  buf[got] = 0;
  wchar_t missing[600] = L"", other[600] = L"";
  uint32_t sum = 2166136261u; /* FNV-1a over "name:size\n" of each file of another size */
  for (char* line = strtok(buf, "\r\n"); line != NULL; line = strtok(NULL, "\r\n")) {
    char* name = strchr(line, ' ');
    if (line[0] == '#' || name == NULL) continue;
    /* the shader list is merged with the one already there when a build is
     * copied (wsl-build.sh): its size changes as it should. Lists of the first
     * builds with a file list still name it. */
    if (strcmp(name + 1, "initial_pipeline_cache.db") == 0) continue;
    unsigned long long want = _strtoui64(line, NULL, 10);
    wchar_t wname[MAX_PATH], path[MAX_PATH];
    if (MultiByteToWideChar(CP_UTF8, 0, name + 1, -1, wname, MAX_PATH) == 0) continue;
    dir_path(path, wname);
    WIN32_FILE_ATTRIBUTE_DATA data;
    wchar_t* to = NULL;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &data) || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
      to = missing;
    } else {
      unsigned long long size = (unsigned long long)data.nFileSizeHigh << 32 | data.nFileSizeLow;
      if (size != want) {
        char part[MAX_PATH + 32];
        snprintf(part, sizeof(part), "%s:%llu\n", name + 1, size);
        for (const char* c = part; *c != 0; c++) sum = (sum ^ (unsigned char)*c) * 16777619u;
        to = other;
      }
    }
    if (to != NULL && wcslen(to) + wcslen(wname) + 4 < 600) {
      if (to[0] != 0) wcscat(to, L"、");
      wcscat(to, wname);
    }
  }
  if (missing[0] == 0 && other[0] == 0) {
    return 1;
  }
  if (missing[0] != 0) {
    swprintf(error, errorSize,
             L"ゲームに要るファイルがありません: %ls\n%ls%ls\n\n"
             L"ビルドでできたフォルダ（dist）の中身を、まとめてもう一度このフォルダにコピーしてください。\n%ls",
             missing, other[0] != 0 ? L"ほかのビルドのものか、壊れたファイルもあります: " : L"", other, g_dir);
    return 0;
  }
  wchar_t mark[16], kept[16] = L"";
  swprintf(mark, LEN(mark), L"%08x", (unsigned)sum);
  GetPrivateProfileStringW(L"settings", L"files_accepted", L"", kept, LEN(kept), g_ini);
  if (wcscmp(mark, kept) == 0) {
    return 1;
  }
  wchar_t ask[1200];
  swprintf(ask, LEN(ask),
           L"ほかのビルドのものか、壊れたファイルがあります: %ls\n\n"
           L"前のビルドの mkgp2-gfx.exe に戻したときなど、わざと入れ替えたのなら、このまま起動できます。"
           L"そうでなければ、ビルドでできたフォルダ（dist）の中身を、まとめてもう一度このフォルダにコピーしてください。\n%ls\n\n"
           L"このまま起動しますか？（同じファイルのままなら、次からは聞きません）",
           other, g_dir);
  if (MessageBoxW(g_wnd, ask, L"mkgp2-pc 設定", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
    return 0;
  }
  if (ini_begin()) { /* if it cannot be kept, the question comes again next time */
    ini_put(L"settings", L"files_accepted", mark);
    ini_end();
  }
  return 1;
}

/* The folder hires when the setting 高解像度のテクスチャ is on. Without it
 * the game runs with the original textures and says so only in its log.
 * 1: start; 0: the player chose not to. */
static int hires_ok(const Settings* s) {
  wchar_t dir[MAX_PATH];
  if (!s->hires) {
    return 1;
  }
  dir_path(dir, L"hires");
  DWORD a = GetFileAttributesW(dir);
  if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) {
    return 1;
  }
  return MessageBoxW(g_wnd,
                     L"「高解像度のテクスチャ」がオンですが、hires フォルダがありません。\n"
                     L"「表示」のページの「作成...」で作れます。\n\n元のテクスチャのまま起動しますか？",
                     L"mkgp2-pc 設定", MB_YESNO | MB_ICONWARNING) == IDYES;
}

/* The disc image, before the game is started (disc_check.h): the header,
 * the file table and the head of main.dol, three small reads. 1: start,
 * with *other set when the player said yes to another version of the game;
 * 0: not, `error` says why (empty when the player said no). Skipped with
 * MKGP2PC_DISC_CHECK=0 in the environment (the tests' made-up images). */
static int read_at(HANDLE f, void* buf, DWORD n, long long at) {
  OVERLAPPED o;
  DWORD got = 0;
  memset(&o, 0, sizeof(o));
  o.Offset = (DWORD)at;
  o.OffsetHigh = (DWORD)(at >> 32);
  return ReadFile(f, buf, n, &got, &o) && got == n;
}
static int disc_ok(const wchar_t* iso, int* other, wchar_t* error, int errorSize) {
  wchar_t skip[4];
  *other = 0;
  if (GetEnvironmentVariableW(L"MKGP2PC_DISC_CHECK", skip, LEN(skip)) == 1 && skip[0] == L'0') {
    return 1;
  }
  HANDLE f = CreateFileW(iso, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
  LARGE_INTEGER size;
  if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &size)) {
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    swprintf(error, errorSize, L"ディスクイメージ（ISO ファイル）を開けません（エラー %lu）。\n%ls\n\n"
             L"外付けのドライブやネットワークのフォルダにあるときは、つながっているか確かめてください。",
             (unsigned long)GetLastError(), iso);
    return 0;
  }
  unsigned char head[DISC_HEAD], dol[DISC_DOL_HEAD];
  unsigned char* fst = NULL;
  uint32_t off = 0, len = 0;
  int dolRead = 0;
  memset(head, 0, sizeof(head));
  long long have = size.QuadPart < DISC_HEAD ? size.QuadPart : DISC_HEAD;
  int headRead = have == 0 || read_at(f, head, (DWORD)have, 0);
  if (headRead && have == DISC_HEAD && disc_fst_place(head, size.QuadPart, &off, &len)) {
    fst = (unsigned char*)malloc(len);
    if (fst != NULL && !read_at(f, fst, len, off)) {
      free(fst);
      fst = NULL;
    }
    dolRead = read_at(f, dol, sizeof(dol), disc_be32(head + 0x420));
  }
  CloseHandle(f);
  int code = headRead ? disc_check(head, have < DISC_HEAD ? have : size.QuadPart, fst, len, dolRead ? dol : NULL)
                      : DISC_NOT_IMAGE;
  free(fst);
  if (code == DISC_OK) {
    return 1;
  }
  wchar_t problem[400], more[120] = L"";
  MultiByteToWideChar(CP_UTF8, 0, disc_problem(code), -1, problem, LEN(problem));
  if (code == DISC_OTHER_GAME) {
    char id[7], name[64];
    wchar_t wname[64];
    disc_game_id(head, id);
    disc_game_name(head, name, sizeof(name));
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, LEN(wname));
    swprintf(more, LEN(more), L"（%hs「%ls」）", id, wname);
  } else if (code == DISC_COMPRESSED) {
    swprintf(more, LEN(more), L"（%hs）", disc_format(head, 8));
  }
  if (code == DISC_OTHER_VERSION) {
    wchar_t ask[700];
    swprintf(ask, LEN(ask), L"%ls\n%ls\n\nそれでも起動しますか？", problem, iso);
    if (MessageBoxW(g_wnd, ask, L"mkgp2-pc 設定", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
      *other = 1;
      return 1;
    }
    error[0] = 0;
    return 0;
  }
  swprintf(error, errorSize, L"%ls%ls\n%ls\n\n「基本」のページの「ISO\u00A0を選ぶ」で、ゲームのディスクイメージを選び直してください。",
           problem, more, iso);
  return 0;
}

/* Starts the game. Returns the process handle, or NULL with a message for
 * the user in `error`. */
/* Room on the folder's disk. With almost none the card, the records and a
 * crash folder cannot be written (the game says so where it can, but a crash
 * folder cut short says nothing): asked before the start. */
#define ROOM_WANTED_MB 64
static int room_ok(void) {
  ULARGE_INTEGER room;
  if (!GetDiskFreeSpaceExW(g_dir, &room, NULL, NULL) || room.QuadPart >= (ULONGLONG)ROOM_WANTED_MB << 20) {
    return 1;
  }
  wchar_t ask[800];
  swprintf(ask, LEN(ask),
           L"このフォルダのディスクの空きが少なくなっています（%.1f MB）。\n%ls\n\n"
           L"空きがなくなると、カード、記録、設定を保存できず、落ちたときの記録も残りません。"
           L"%u MB 以上の空きを作ってから起動するのがおすすめです。\n\nそれでも起動しますか？",
           (double)room.QuadPart / 1048576.0, g_dir, (unsigned)ROOM_WANTED_MB);
  return MessageBoxW(g_wnd, ask, L"mkgp2-pc 設定", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

static HANDLE start_game(const Settings* s, wchar_t* error, int errorSize) {
  wchar_t exe[MAX_PATH], log[MAX_PATH], command[MAX_PATH + 8];
  dir_path(exe, GAME_EXE);
  dir_path(log, LOG_NAME);
  if (!file_exists(exe)) {
    swprintf(error, errorSize,
             L"ゲーム本体が見つかりません。\n%ls\n\n"
             L"このプログラムは、ビルドでできたほかのファイル（mkgp2-gfx.exe と .dll）と"
             L"同じフォルダに置いたまま起動してください。",
             exe);
    return NULL;
  }
  if (s->iso[0] == 0) {
    swprintf(error, errorSize,
             L"ISO ファイルがまだ選ばれていません。\n\n"
             L"「基本」のページの「ISO\u00A0を選ぶ」で、ゲームのディスクイメージ（.iso）を選んでから、"
             L"もう一度「ゲームを起動」を押してください。");
    return NULL;
  }
  if (wcslen(s->iso) >= MAX_PATH - 1) {
    swprintf(error, errorSize,
             L"ISO ファイルの場所が長すぎます（%u 文字）。\n%ls\n\n"
             L"Windows は 260 文字を超える場所のファイルを開けません。短い場所へ移してから、"
             L"「基本」のページの「ISO\u00A0を選ぶ」で選び直してください。",
             (unsigned)wcslen(s->iso), s->iso);
    return NULL;
  }
  if (!file_exists(s->iso)) {
    swprintf(error, errorSize,
             L"ISO ファイルが見つかりません。\n%ls\n\n"
             L"ファイルを動かしたか名前を変えたときは、「基本」のページの「ISO\u00A0を選ぶ」で選び直してください。",
             s->iso);
    return NULL;
  }
  if (!files_ok(error, errorSize)) {
    return NULL;
  }
  int otherVersion;
  if (!disc_ok(s->iso, &otherVersion, error, errorSize)) {
    return NULL;
  }
  if (!hires_ok(s)) {
    error[0] = 0;
    return NULL;
  }
  if (!room_ok()) {
    error[0] = 0;
    return NULL;
  }
  apply_environment(s);
  SetEnvironmentVariableW(L"MKGP2PC_DISC_ANY", otherVersion ? L"1" : NULL);

  SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
  /* Nobody else may write the log while the game has it. A second game
   * started from the same folder (two cabinets on one PC) then finds
   * gfx.log taken and writes gfx.2.log, the third gfx.3.log, ... instead of
   * emptying the log of the first. */
  HANDLE out = INVALID_HANDLE_VALUE;
  int copy;
  for (copy = 1; copy <= 4 && out == INVALID_HANDLE_VALUE; copy++) {
    if (copy == 1) {
      wcscpy(g_logName, LOG_NAME);
    } else {
      swprintf(g_logName, LEN(g_logName), L"gfx.%d.log", copy);
    }
    dir_path(log, g_logName);
    out = CreateFileW(log, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE && GetLastError() != ERROR_SHARING_VIOLATION) {
      break;
    }
  }
  /* The same count says which player this game is: with the controller on
   * 自動, the second game takes the second controller (input_pad.c). The
   * loop's last step counted one past the copy whose log was taken. */
  wchar_t player[8];
  swprintf(player, LEN(player), L"%d", copy - 1);
  SetEnvironmentVariableW(L"MKGP2PC_PAD_PLAYER", player);
  HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
  if (out == INVALID_HANDLE_VALUE) {
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    swprintf(error, errorSize,
             L"このフォルダにログ（gfx.log）を書けません。\n%ls\n\n"
             L"ゲームはこのフォルダにカード、記録、ログを書きます。読み取り専用のフォルダや"
             L"Program Files の下なら、ドキュメントの下など書き込めるフォルダへ、フォルダごと移してください。",
             log);
    return NULL;
  }
  STARTUPINFOW si;
  PROCESS_INFORMATION pi;
  ZeroMemory(&si, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = in;
  si.hStdOutput = out;
  si.hStdError = out;
  swprintf(command, LEN(command), L"\"%ls\"", exe);
  /* The game is a console program: without a console of its own no black
   * window comes up beside the game's. The folder of the program is the
   * current one, as with run-gfx.cmd (card.bin, dumps). */
  BOOL ok = CreateProcessW(exe, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_dir, &si, &pi);
  DWORD code = GetLastError();
  CloseHandle(out);
  if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
  if (!ok) {
    swprintf(error, errorSize, L"ゲームを起動できませんでした（エラー %lu）。\n%ls", (unsigned long)code, exe);
    return NULL;
  }
  CloseHandle(pi.hThread);
  return pi.hProcess;
}

static void log_exit_code(DWORD code) {
  wchar_t log[MAX_PATH];
  char line[64];
  DWORD done;
  dir_path(log, g_logName);
  HANDLE f = CreateFileW(log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE) return;
  if (code >= 0x80000000u) {
    snprintf(line, sizeof(line), "exit code 0x%08lX\r\n", (unsigned long)code);
  } else {
    snprintf(line, sizeof(line), "exit code %lu\r\n", (unsigned long)code);
  }
  WriteFile(f, line, (DWORD)strlen(line), &done, NULL);
  CloseHandle(f);
}

/* ---- window ------------------------------------------------------------- */

enum {
  ID_TAB = 100, ID_SAVE, ID_START, ID_STATUS,
  ID_ISO, ID_ISO_BROWSE, ID_CARD, ID_CARD_FILE, ID_CARD_BROWSE, ID_CLOSE_ON_START, ID_BOOT_SKIP, ID_CAMERA,
  ID_ASPECT, ID_WIDE_HUD, ID_SCALE, ID_BACKEND, ID_RESIZABLE, ID_FULLSCREEN, ID_SHADOW, ID_FAST, ID_ASYNC, ID_GOODS, ID_HIRES, ID_HIRES_MAKE, ID_AA,
  ID_LINK, ID_PCB, ID_PEERS, ID_PORT, ID_ROOM, ID_SERVER,
  ID_KEYS, ID_KEY_SET1, ID_KEY_SET2, ID_KEY_CLEAR1, ID_KEY_CLEAR2, ID_KEY_RESET,
  ID_EXTRA, ID_OPEN_LOG, ID_OPEN_FOLDER, ID_SHARE,
  ID_PAD_ON, ID_PAD_RUMBLE, ID_PAD_DEVICE, ID_PAD_FIND, ID_PADS, ID_PAD_SET, ID_PAD_CLEAR, ID_PAD_DEFAULT, ID_PAD_RESET, ID_PAD_DEADZONE,
  ID_PAD_RANGE, ID_PAD_PEDAL_RANGE, ID_PAD_CURVE, ID_PAD_PEDAL_CURVE,
};
#define TIMER_GAME 1
#define TIMER_HIRES 2
#define HIRES_EXE L"mkgp2-hires.exe"
#define PAGES 6
/* which page a tab shows: the controller page was added last and stands after the keys */
static const int kTabPage[PAGES] = {0, 1, 2, 3, 5, 4};

static HINSTANCE g_inst;
static HWND g_wnd, g_tab;
static HFONT g_font;
static int g_dpi = 96;
static HWND g_pageCtl[PAGES][40];
static int g_pageCount[PAGES];
static HANDLE g_game;

static const wchar_t* const kBackendIds[] = {L"", L"d3d12", L"d3d11", L"vulkan", L"opengl"};
static const wchar_t* const kBackendNames[] = {L"自動", L"Direct3D 12", L"Direct3D 11", L"Vulkan", L"OpenGL"};

static int S(int v) { return MulDiv(v, g_dpi, 96); }

static HWND mk(int page, const wchar_t* cls, const wchar_t* text, DWORD style, DWORD ex, int x, int y, int w, int h, int id) {
  HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | style | (page <= 0 ? WS_VISIBLE : 0), S(x), S(y), S(w), S(h), g_wnd,
                           (HMENU)(INT_PTR)id, g_inst, NULL);
  SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
  if (page >= 0 && g_pageCount[page] < LEN(g_pageCtl[page])) {
    g_pageCtl[page][g_pageCount[page]++] = c;
  }
  return c;
}
static HWND label(int page, const wchar_t* text, int x, int y, int w, int h) {
  return mk(page, L"STATIC", text, SS_LEFT, 0, x, y, w, h, -1);
}
static HWND check(int page, const wchar_t* text, int x, int y, int w, int id) {
  return mk(page, L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, 0, x, y, w, 20, id);
}
static HWND edit(int page, int x, int y, int w, int id) {
  return mk(page, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, x, y, w, 23, id);
}
static HWND button(int page, const wchar_t* text, int x, int y, int w, int id) {
  return mk(page, L"BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, 0, x, y, w, 26, id);
}
static HWND combo(int page, int x, int y, int w, int id) {
  return mk(page, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, x, y, w, 300, id);
}

static void set_status(const wchar_t* text) { SetDlgItemTextW(g_wnd, ID_STATUS, text); }
static int checked(int id) { return IsDlgButtonChecked(g_wnd, id) == BST_CHECKED; }

static void show_page(int page) {
  for (int p = 0; p < PAGES; p++) {
    for (int i = 0; i < g_pageCount[p]; i++) {
      ShowWindow(g_pageCtl[p][i], p == page ? SW_SHOW : SW_HIDE);
    }
  }
}

static void keys_fill(void) {
  HWND list = GetDlgItem(g_wnd, ID_KEYS);
  wchar_t buf[32];
  for (int i = 0; i < ACTIONS; i++) {
    for (int k = 0; k < KEY_SLOTS; k++) {
      LVITEMW item;
      ZeroMemory(&item, sizeof(item));
      item.iSubItem = k + 1;
      item.pszText = (wchar_t*)key_name(g_set.keys[i][k], buf, LEN(buf));
      SendMessageW(list, LVM_SETITEMTEXTW, (WPARAM)i, (LPARAM)&item);
    }
  }
}

/* The sizes on offer follow the aspect. The game makes the window
 * 480 lines times MKGP2PC_SCALE high and as wide as the ratio says (even
 * number); for 16:9 the factors are the ones that give the usual sizes. */
static const int kScales43[] = {100, 200, 300, 400, 500, 600};
static const int kScales169[] = {100, 150, 200, 225, 300, 450};
static const int* scale_list(int wide) { return wide ? kScales169 : kScales43; }
#define SCALE_CHOICES 6

static void scale_fill(int wide, int scale) {
  HWND c = GetDlgItem(g_wnd, ID_SCALE);
  const int* list = scale_list(wide);
  int best = 0;
  SendMessageW(c, CB_RESETCONTENT, 0, 0);
  for (int i = 0; i < SCALE_CHOICES; i++) {
    wchar_t text[48];
    int height = 480 * list[i] / 100;
    int width = wide ? (height * 16 / 9 + 1) & ~1 : height * 4 / 3;
    swprintf(text, LEN(text), L"%d x %d", width, height);
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)text);
    if (abs(list[i] - scale) < abs(list[best] - scale)) best = i;
  }
  SendMessageW(c, CB_SETCURSEL, (WPARAM)best, 0);
}
static int scale_selected(void) {
  int wide = SendDlgItemMessageW(g_wnd, ID_ASPECT, CB_GETCURSEL, 0, 0) == 1;
  int i = (int)SendDlgItemMessageW(g_wnd, ID_SCALE, CB_GETCURSEL, 0, 0);
  return scale_list(wide)[i < 0 || i >= SCALE_CHOICES ? 0 : i];
}

static void pad_devices_fill(int how); /* the controller page, further down */
static void pads_fill(void);
static void pad_change(int ask);

static void create_controls(void) {
  const int X = 24, W = 512; /* inside the tab control */
  int y;
  RECT rc;
  GetClientRect(g_wnd, &rc);

  g_tab = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP, S(8), S(8), S(544), S(404),
                          g_wnd, (HMENU)ID_TAB, g_inst, NULL);
  SendMessageW(g_tab, WM_SETFONT, (WPARAM)g_font, TRUE);
  static const wchar_t* const tabs[PAGES] = {L"基本", L"表示", L"通信", L"キー", L"コントローラ", L"その他"};
  for (int i = 0; i < PAGES; i++) {
    TCITEMW item;
    ZeroMemory(&item, sizeof(item));
    item.mask = TCIF_TEXT;
    item.pszText = (wchar_t*)tabs[i];
    SendMessageW(g_tab, TCM_INSERTITEMW, (WPARAM)i, (LPARAM)&item);
  }

  /* 基本 */
  y = 48;
  label(0, L"ISO ファイル", X, y, W, 18);
  edit(0, X, y + 20, W - 88, ID_ISO);
  button(0, L"ISO を選ぶ", X + W - 80, y + 19, 80, ID_ISO_BROWSE);
  y += 64;
  check(0, L"カードを使う", X, y, W, ID_CARD);
  label(0, L"カードのファイル", X, y + 28, W, 18);
  {
    /* the empty field shows where the card is then taken from */
    HWND e = edit(0, X, y + 48, W - 88, ID_CARD_FILE);
    SendMessageW(e, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)L"card.bin");
  }
  button(0, L"カードを選ぶ", X + W - 80, y + 47, 80, ID_CARD_BROWSE);
  y += 92;
  check(0, L"デバイスチェックと NOTICE を飛ばす", X, y, W, ID_BOOT_SKIP);
  y += 28;
  check(0, L"起動後に閉じる", X, y, W, ID_CLOSE_ON_START);
  y += 34;
  label(0, L"カメラ", X, y + 3, 110, 18);
  combo(0, X + 116, y, 300, ID_CAMERA);
  label(0, L"カメラを選ぶと、通信対戦では撮った写真が相手にも送られます。", X + 116, y + 30, W - 116, 18);

  /* 表示 */
  y = 48;
  label(1, L"画面の比率", X, y + 3, 110, 18);
  HWND c = combo(1, X + 116, y, 220, ID_ASPECT);
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"4:3");
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"16:9");
  c = combo(1, X + 344, y, W - 344, ID_WIDE_HUD);
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"UI は中央");
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"UI は両端");
  y += 34;
  label(1, L"窓の大きさ", X, y + 3, 110, 18);
  combo(1, X + 116, y, 220, ID_SCALE);
  /* the picture keeps the window's size, scaled up to the screen; the game
   * switches with Alt+Enter and keeps its choice here */
  check(1, L"全画面 (Alt+Enter)", X + 344, y + 2, W - 344, ID_FULLSCREEN);
  y += 34;
  label(1, L"描画方式", X, y + 3, 110, 18);
  c = combo(1, X + 116, y, 220, ID_BACKEND);
  for (int i = 0; i < LEN(kBackendNames); i++) {
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)kBackendNames[i]);
  }
  y += 34;
  label(1, L"アンチエイリアス", X, y + 3, 110, 18);
  c = combo(1, X + 116, y, 220, ID_AA);
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"なし");
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"MSAA 4x");
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"SSAA 2x");
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"MSAA 4x + SSAA 2x");
  y += 40;
  check(1, L"影をなめらかにする", X, y, W, ID_SHADOW);
  y += 28;
  check(1, L"高解像度のテクスチャ", X, y, 240, ID_HIRES);
  button(1, L"作成...", X + 248, y - 3, 88, ID_HIRES_MAKE);
  y += 28;
  check(1, L"全速で開始", X, y, W, ID_FAST);
  y += 28;
  check(1, L"コイン集計を英語で表示", X, y, W, ID_GOODS);
  y += 28;
  check(1, L"描画の準備を待たない", X, y, W, ID_ASYNC);
  y += 28;
  check(1, L"窓のサイズ変更を許可 (不安定)", X, y, W, ID_RESIZABLE);

  /* 通信 */
  y = 48;
  label(2, L"通信", X, y + 3, 130, 18);
  c = combo(2, X + 136, y, 220, ID_LINK);
  for (int i = 0; i < LEN(kLinkModeNames); i++) {
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)kLinkModeNames[i]);
  }
  y += 34;
  label(2, L"PCB ID", X, y + 3, 130, 18);
  c = combo(2, X + 136, y, 80, ID_PCB);
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"自動");
  for (int i = 1; i <= 4; i++) {
    wchar_t text[8];
    swprintf(text, LEN(text), L"%d", i);
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)text);
  }
  y += 40;
  label(2, L"接続先", X, y, W, 18);
  SendMessageW(edit(2, X, y + 20, W, ID_PEERS), 0x1501, TRUE, (LPARAM)L"2=192.168.1.20,3=pc3");
  y += 58;
  label(2, L"ポート", X, y + 3, 130, 18);
  SendMessageW(edit(2, X + 136, y, 80, ID_PORT), 0x1501, TRUE, (LPARAM)L"29500");
  y += 40;
  label(2, L"合言葉", X, y + 3, 130, 18);
  edit(2, X + 136, y, W - 136, ID_ROOM);
  y += 34;
  label(2, L"仲介サーバー", X, y + 3, 130, 18);
  SendMessageW(edit(2, X + 136, y, W - 136, ID_SERVER), 0x1501, TRUE, (LPARAM)L"https://...workers.dev");
  y += 40;

  /* キー */
  HWND list = mk(3, WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | WS_TABSTOP, WS_EX_CLIENTEDGE,
                 X, 44, W, 286, ID_KEYS);
  SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
  static const wchar_t* const columns[] = {L"操作", L"キー 1", L"キー 2"};
  static const int widths[] = {236, 126, 126};
  for (int i = 0; i < 3; i++) {
    LVCOLUMNW col;
    ZeroMemory(&col, sizeof(col));
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    col.pszText = (wchar_t*)columns[i];
    col.cx = S(widths[i]);
    col.iSubItem = i;
    SendMessageW(list, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&col);
  }
  for (int i = 0; i < ACTIONS; i++) {
    LVITEMW item;
    ZeroMemory(&item, sizeof(item));
    item.mask = LVIF_TEXT;
    item.iItem = i;
    item.pszText = (wchar_t*)kActions[i].label;
    SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
  }
  button(3, L"キー 1 を変更", X, 338, 100, ID_KEY_SET1);
  button(3, L"キー 2 を変更", X + 104, 338, 100, ID_KEY_SET2);
  button(3, L"キー 1 を外す", X + 208, 338, 92, ID_KEY_CLEAR1);
  button(3, L"キー 2 を外す", X + 304, 338, 92, ID_KEY_CLEAR2);
  button(3, L"キーを初期化", X + 400, 338, 112, ID_KEY_RESET);

  /* コントローラ */
  y = 44;
  check(5, L"コントローラを使う", X, y, 200, ID_PAD_ON);
  check(5, L"縁石や衝突で振動させる", X + 250, y, W - 250, ID_PAD_RUMBLE);
  y += 28;
  label(5, L"デバイス", X, y + 3, 70, 18);
  combo(5, X + 76, y, W - 76 - 88, ID_PAD_DEVICE);
  button(5, L"再検索", X + W - 80, y - 1, 80, ID_PAD_FIND);
  y += 32;
  list = mk(5, WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | WS_TABSTOP, WS_EX_CLIENTEDGE, X,
            y, W, 166, ID_PADS);
  SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
  {
    static const wchar_t* const padColumns[] = {L"操作", L"割り当て"};
    static const int padWidths[] = {236, 252};
    for (int i = 0; i < 2; i++) {
      LVCOLUMNW col;
      ZeroMemory(&col, sizeof(col));
      col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
      col.pszText = (wchar_t*)padColumns[i];
      col.cx = S(padWidths[i]);
      col.iSubItem = i;
      SendMessageW(list, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&col);
    }
    for (int i = 0; i < PAD_ROWS; i++) {
      LVITEMW item;
      ZeroMemory(&item, sizeof(item));
      item.mask = LVIF_TEXT;
      item.iItem = i;
      item.pszText = (wchar_t*)pad_label(i);
      SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
    }
  }
  y += 172;
  button(5, L"変更", X, y, 80, ID_PAD_SET);
  button(5, L"外す", X + 84, y, 80, ID_PAD_CLEAR);
  button(5, L"既定に戻す", X + 168, y, 100, ID_PAD_DEFAULT);
  button(5, L"すべて既定に戻す", X + 372, y, 140, ID_PAD_RESET);
  y += 34;
  label(5, L"ハンドルの遊び (%)", X, y + 3, 130, 18);
  SendMessageW(edit(5, X + 134, y, 60, ID_PAD_DEADZONE), 0x1501, TRUE, (LPARAM)L"自動");
  label(5, L"ハンドルの切れ幅 (%)", X + 250, y + 3, 140, 18);
  SendMessageW(edit(5, X + 394, y, 60, ID_PAD_RANGE), 0x1501, TRUE, (LPARAM)L"100");
  y += 30; /* a pedal that does not reach the end of its axis (controller.md) */
  label(5, L"ペダルの踏み幅 (%)", X + 250, y + 3, 140, 18);
  SendMessageW(edit(5, X + 394, y, 60, ID_PAD_PEDAL_RANGE), 0x1501, TRUE, (LPARAM)L"100");
  y += 30; /* 1 straight, 2 finer around the centre (controller.md) */
  label(5, L"ハンドルの曲線", X, y + 3, 130, 18);
  SendMessageW(edit(5, X + 134, y, 60, ID_PAD_CURVE), 0x1501, TRUE, (LPARAM)L"1");
  label(5, L"ペダルの曲線", X + 250, y + 3, 140, 18);
  SendMessageW(edit(5, X + 394, y, 60, ID_PAD_PEDAL_CURVE), 0x1501, TRUE, (LPARAM)L"1");

  /* その他 */
  y = 48;
  label(4, L"追加の環境変数 (名前=値)", X, y, W, 18);
  mk(4, L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, X, y + 22,
     W, 200, ID_EXTRA);
  button(4, L"ログを開く", X, y + 262, 120, ID_OPEN_LOG);
  button(4, L"フォルダを開く", X + 128, y + 262, 140, ID_OPEN_FOLDER);
  button(4, L"記録の控えを作る...", X + 276, y + 262, 160, ID_SHARE);

  /* below the tabs */
  mk(-1, L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS | WS_VISIBLE, 0, 12, 426, 300, 20, ID_STATUS);
  mk(-1, L"BUTTON", L"保存", BS_PUSHBUTTON | WS_TABSTOP | WS_VISIBLE, 0, 320, 420, 90, 30, ID_SAVE);
  mk(-1, L"BUTTON", L"ゲームを起動", BS_DEFPUSHBUTTON | WS_TABSTOP | WS_VISIBLE, 0, 416, 420, 136, 30, ID_START);
  /* Children are made front to back; the tab control has to be behind
   * what stands on it (it clips them out of its own drawing). */
  SetWindowPos(g_tab, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

/* ---- the camera list ----------------------------------------------------------
 *
 * The first entry is "no camera", then the video capture devices by name.
 * The game takes the name (MKGP2PC_CAMERA, port/platform/camera/camera_mf.c).
 * A saved value that is no device connected now (an unplugged camera,
 * "test", "file:...") stays in the list. Media Foundation is loaded only
 * when the list is opened and only if it is there. */
#define CAMERA_NONE L"なし"

static const GUID kMfSourceType = {0xc60ac5fe, 0x252a, 0x478f, {0xa0, 0xef, 0xbc, 0x8f, 0xa5, 0xf7, 0xca, 0xd3}};
static const GUID kMfSourceTypeVideo = {0x8ac3587a, 0x4ae7, 0x42d8, {0x99, 0xe0, 0x0a, 0x60, 0x13, 0xee, 0xf9, 0x0f}};
static const GUID kMfFriendlyName = {0x60d0e559, 0x52f8, 0x4fa2, {0xbb, 0xce, 0xac, 0xdb, 0x34, 0xa8, 0xec, 0x01}};

static void camera_devices(HWND list) {
  HMODULE ole = LoadLibraryW(L"ole32.dll"), plat = LoadLibraryW(L"mfplat.dll"), mf = LoadLibraryW(L"mf.dll");
  HRESULT(WINAPI * coInit)(LPVOID, DWORD);
  void(WINAPI * coFree)(LPVOID);
  HRESULT(WINAPI * startup)(ULONG, DWORD);
  HRESULT(WINAPI * shutdown)(void);
  HRESULT(WINAPI * createAttributes)(IMFAttributes**, UINT32);
  HRESULT(WINAPI * enumDevices)(IMFAttributes*, IMFActivate***, UINT32*);
  IMFAttributes* attributes = NULL;
  IMFActivate** devices = NULL;
  UINT32 count = 0;
  if (ole == NULL || plat == NULL || mf == NULL) return;
  coInit = (void*)GetProcAddress(ole, "CoInitializeEx");
  coFree = (void*)GetProcAddress(ole, "CoTaskMemFree");
  startup = (void*)GetProcAddress(plat, "MFStartup");
  shutdown = (void*)GetProcAddress(plat, "MFShutdown");
  createAttributes = (void*)GetProcAddress(plat, "MFCreateAttributes");
  enumDevices = (void*)GetProcAddress(mf, "MFEnumDeviceSources");
  if (!coInit || !coFree || !startup || !shutdown || !createAttributes || !enumDevices) return;
  coInit(NULL, COINIT_APARTMENTTHREADED); /* stays for the life of the program */
  if (FAILED(startup(0x00020070, 1 /* MFSTARTUP_LITE */))) return;
  if (SUCCEEDED(createAttributes(&attributes, 1)) && SUCCEEDED(IMFAttributes_SetGUID(attributes, &kMfSourceType, &kMfSourceTypeVideo)) &&
      SUCCEEDED(enumDevices(attributes, &devices, &count))) {
    for (UINT32 i = 0; i < count; i++) {
      wchar_t* name = NULL;
      UINT32 length = 0;
      if (SUCCEEDED(IMFActivate_GetAllocatedString(devices[i], &kMfFriendlyName, &name, &length)) && name != NULL) {
        if (name[0] != 0 && SendMessageW(list, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)name) == CB_ERR) {
          SendMessageW(list, CB_ADDSTRING, 0, (LPARAM)name);
        }
        coFree(name);
      }
      IMFActivate_Release(devices[i]);
    }
    coFree(devices);
  }
  if (attributes != NULL) IMFAttributes_Release(attributes);
  shutdown();
}

static void camera_fill(const wchar_t* current, int lookUp) {
  HWND list = GetDlgItem(g_wnd, ID_CAMERA);
  LRESULT at = 0;
  SendMessageW(list, CB_RESETCONTENT, 0, 0);
  SendMessageW(list, CB_ADDSTRING, 0, (LPARAM)CAMERA_NONE);
  if (lookUp) camera_devices(list);
  if (current[0] != 0) {
    at = SendMessageW(list, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)current);
    if (at == CB_ERR) at = SendMessageW(list, CB_ADDSTRING, 0, (LPARAM)current);
  }
  SendMessageW(list, CB_SETCURSEL, (WPARAM)at, 0);
}

static void camera_selected(wchar_t* out, int size) {
  HWND list = GetDlgItem(g_wnd, ID_CAMERA);
  LRESULT at = SendMessageW(list, CB_GETCURSEL, 0, 0);
  out[0] = 0;
  if (at > 0 && SendMessageW(list, CB_GETLBTEXTLEN, (WPARAM)at, 0) < size) {
    SendMessageW(list, CB_GETLBTEXT, (WPARAM)at, (LPARAM)out);
  }
}

static void settings_to_window(void) {
  SetDlgItemTextW(g_wnd, ID_ISO, g_set.iso);
  CheckDlgButton(g_wnd, ID_CARD, g_set.card);
  SetDlgItemTextW(g_wnd, ID_CARD_FILE, g_set.cardFile);
  CheckDlgButton(g_wnd, ID_CLOSE_ON_START, g_set.closeOnStart);
  CheckDlgButton(g_wnd, ID_BOOT_SKIP, g_set.bootSkip);
  camera_fill(g_set.camera, 0);
  SendDlgItemMessageW(g_wnd, ID_ASPECT, CB_SETCURSEL, (WPARAM)g_set.wide, 0);
  SendDlgItemMessageW(g_wnd, ID_WIDE_HUD, CB_SETCURSEL, (WPARAM)g_set.wideHudEdge, 0);
  EnableWindow(GetDlgItem(g_wnd, ID_WIDE_HUD), g_set.wide);
  scale_fill(g_set.wide, g_set.scale);
  int backend = 0;
  for (int i = 0; i < LEN(kBackendIds); i++) {
    if (wcscmp(kBackendIds[i], g_set.backend) == 0) backend = i;
  }
  SendDlgItemMessageW(g_wnd, ID_BACKEND, CB_SETCURSEL, (WPARAM)backend, 0);
  CheckDlgButton(g_wnd, ID_RESIZABLE, g_set.resizable);
  CheckDlgButton(g_wnd, ID_FULLSCREEN, g_set.fullscreen);
  CheckDlgButton(g_wnd, ID_SHADOW, g_set.shadowSmooth);
  CheckDlgButton(g_wnd, ID_FAST, g_set.fast);
  CheckDlgButton(g_wnd, ID_ASYNC, g_set.asyncPipelines);
  CheckDlgButton(g_wnd, ID_GOODS, g_set.goodsDisc);
  CheckDlgButton(g_wnd, ID_HIRES, g_set.hires);
  SendDlgItemMessageW(g_wnd, ID_AA, CB_SETCURSEL, (WPARAM)g_set.aa, 0);
  SendDlgItemMessageW(g_wnd, ID_LINK, CB_SETCURSEL, (WPARAM)g_set.linkMode, 0);
  SendDlgItemMessageW(g_wnd, ID_PCB, CB_SETCURSEL, (WPARAM)g_set.pcbId, 0);
  SetDlgItemTextW(g_wnd, ID_ROOM, g_set.room);
  SetDlgItemTextW(g_wnd, ID_SERVER, g_set.server);
  SetDlgItemTextW(g_wnd, ID_PEERS, g_set.peers);
  SetDlgItemTextW(g_wnd, ID_PORT, g_set.port);
  SetDlgItemTextW(g_wnd, ID_EXTRA, g_set.extra);
  CheckDlgButton(g_wnd, ID_PAD_ON, g_set.padOn);
  CheckDlgButton(g_wnd, ID_PAD_RUMBLE, g_set.padRumble);
  SetDlgItemTextW(g_wnd, ID_PAD_DEADZONE, g_set.padDeadzone);
  SetDlgItemTextW(g_wnd, ID_PAD_RANGE, g_set.padRange);
  SetDlgItemTextW(g_wnd, ID_PAD_PEDAL_RANGE, g_set.padPedalRange);
  SetDlgItemTextW(g_wnd, ID_PAD_CURVE, g_set.padCurve);
  SetDlgItemTextW(g_wnd, ID_PAD_PEDAL_CURVE, g_set.padPedalCurve);
  pad_devices_fill(-1);
  pads_fill();
  keys_fill();
}

static void window_to_settings(void) {
  GetDlgItemTextW(g_wnd, ID_ISO, g_set.iso, LEN(g_set.iso));
  g_set.card = checked(ID_CARD);
  GetDlgItemTextW(g_wnd, ID_CARD_FILE, g_set.cardFile, LEN(g_set.cardFile));
  g_set.closeOnStart = checked(ID_CLOSE_ON_START);
  g_set.bootSkip = checked(ID_BOOT_SKIP);
  camera_selected(g_set.camera, LEN(g_set.camera));
  g_set.scale = scale_selected();
  g_set.wide = SendDlgItemMessageW(g_wnd, ID_ASPECT, CB_GETCURSEL, 0, 0) == 1;
  g_set.wideHudEdge = SendDlgItemMessageW(g_wnd, ID_WIDE_HUD, CB_GETCURSEL, 0, 0) == 1;
  int backend = (int)SendDlgItemMessageW(g_wnd, ID_BACKEND, CB_GETCURSEL, 0, 0);
  wcscpy(g_set.backend, kBackendIds[backend < 0 || backend >= LEN(kBackendIds) ? 0 : backend]);
  g_set.resizable = checked(ID_RESIZABLE);
  g_set.fullscreen = checked(ID_FULLSCREEN);
  g_set.shadowSmooth = checked(ID_SHADOW);
  g_set.fast = checked(ID_FAST);
  g_set.asyncPipelines = checked(ID_ASYNC);
  g_set.goodsDisc = checked(ID_GOODS);
  g_set.hires = checked(ID_HIRES);
  g_set.aa = clampi((int)SendDlgItemMessageW(g_wnd, ID_AA, CB_GETCURSEL, 0, 0), 0, 3, 0);
  g_set.linkMode = (int)SendDlgItemMessageW(g_wnd, ID_LINK, CB_GETCURSEL, 0, 0);
  if (g_set.linkMode < 0 || g_set.linkMode >= LEN(kLinkModes)) g_set.linkMode = 0;
  g_set.pcbId = (int)SendDlgItemMessageW(g_wnd, ID_PCB, CB_GETCURSEL, 0, 0);
  GetDlgItemTextW(g_wnd, ID_ROOM, g_set.room, LEN(g_set.room));
  GetDlgItemTextW(g_wnd, ID_SERVER, g_set.server, LEN(g_set.server));
  GetDlgItemTextW(g_wnd, ID_PEERS, g_set.peers, LEN(g_set.peers));
  GetDlgItemTextW(g_wnd, ID_PORT, g_set.port, LEN(g_set.port));
  GetDlgItemTextW(g_wnd, ID_EXTRA, g_set.extra, LEN(g_set.extra));
  if (g_set.pcbId < 0) g_set.pcbId = 0;
  g_set.padOn = checked(ID_PAD_ON);
  g_set.padRumble = checked(ID_PAD_RUMBLE);
  GetDlgItemTextW(g_wnd, ID_PAD_DEADZONE, g_set.padDeadzone, LEN(g_set.padDeadzone));
  GetDlgItemTextW(g_wnd, ID_PAD_RANGE, g_set.padRange, LEN(g_set.padRange));
  GetDlgItemTextW(g_wnd, ID_PAD_PEDAL_RANGE, g_set.padPedalRange, LEN(g_set.padPedalRange));
  GetDlgItemTextW(g_wnd, ID_PAD_CURVE, g_set.padCurve, LEN(g_set.padCurve));
  GetDlgItemTextW(g_wnd, ID_PAD_PEDAL_CURVE, g_set.padPedalCurve, LEN(g_set.padPedalCurve));
  {
    int sel = (int)SendDlgItemMessageW(g_wnd, ID_PAD_DEVICE, CB_GETCURSEL, 0, 0);
    g_set.padDevice[0] = 0;
    if (sel > 0 && SendDlgItemMessageW(g_wnd, ID_PAD_DEVICE, CB_GETLBTEXTLEN, (WPARAM)sel, 0) < LEN(g_set.padDevice)) {
      SendDlgItemMessageW(g_wnd, ID_PAD_DEVICE, CB_GETLBTEXT, (WPARAM)sel, (LPARAM)g_set.padDevice);
    }
  }
}

static int save_from_window(void) {
  window_to_settings();
  if (!save_settings(&g_set)) {
    wchar_t why[900], box[1000];
    ini_problem(why, LEN(why));
    swprintf(box, LEN(box), L"設定を保存できませんでした（" INI_NAME L"）。前の設定のまま残っています。\n\n%ls", why);
    MessageBoxW(g_wnd, box, L"mkgp2-pc 設定", MB_ICONWARNING);
    set_status(L"保存できませんでした");
    return 0;
  }
  set_status(L"保存しました");
  return 1;
}

static void browse(int editId, const wchar_t* title, const wchar_t* filter) {
  wchar_t path[MAX_PATH];
  OPENFILENAMEW ofn;
  GetDlgItemTextW(g_wnd, editId, path, LEN(path));
  if (!file_exists(path)) path[0] = 0; /* a stale name makes the dialog fail */
  ZeroMemory(&ofn, sizeof(ofn));
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = g_wnd;
  ofn.lpstrFilter = filter;
  ofn.lpstrFile = path;
  ofn.nMaxFile = LEN(path);
  ofn.lpstrTitle = title;
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
  if (GetOpenFileNameW(&ofn)) {
    SetDlgItemTextW(g_wnd, editId, path);
  }
}

/* ---- asking for a key --------------------------------------------------- */

static int g_captured; /* usage, 0 = given up */
static int g_captureDone;

static LRESULT CALLBACK capture_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
  case WM_KEYDOWN:
  case WM_SYSKEYDOWN: {
    int scan = (int)((lp >> 16) & 0xFF), ext = (int)((lp >> 24) & 1);
    int usage = scan < 0x80 ? kScanToUsage[ext][scan] : 0;
    if (wp == VK_ESCAPE) {
      g_captureDone = 1;
    } else if (usage != 0) {
      g_captured = usage;
      g_captureDone = 1;
    } else {
      SetWindowTextW(GetDlgItem(wnd, 1), L"そのキーは使えません");
    }
    return 0;
  }
  case WM_SYSCHAR:
  case WM_SYSKEYUP:
    return 0; /* Alt and F10 must not open the menu */
  case WM_CTLCOLORSTATIC:
    SetBkMode((HDC)wp, TRANSPARENT);
    return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
  case WM_KILLFOCUS:
  case WM_CLOSE:
    g_captureDone = 1;
    return 0;
  }
  return DefWindowProcW(wnd, msg, wp, lp);
}

static int capture_key(const wchar_t* what) {
  wchar_t text[160];
  RECT rc;
  GetWindowRect(g_wnd, &rc);
  int w = S(360), h = S(130);
  HWND wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"Mkgp2KeyCapture", L"キーの割り当て", WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             (rc.left + rc.right - w) / 2, (rc.top + rc.bottom - h) / 2, w, h, g_wnd, NULL, g_inst, NULL);
  swprintf(text, LEN(text), L"%ls のキーを押す", what);
  HWND st = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_CENTER, S(10), S(24), w - S(36), S(60), wnd, (HMENU)1,
                            g_inst, NULL);
  SendMessageW(st, WM_SETFONT, (WPARAM)g_font, TRUE);
  g_captured = 0;
  g_captureDone = 0;
  EnableWindow(g_wnd, FALSE);
  ShowWindow(wnd, SW_SHOW);
  SetFocus(wnd);
  MSG msg;
  while (!g_captureDone && GetMessageW(&msg, NULL, 0, 0) > 0) {
    /* no TranslateMessage: the input method must not take the key */
    DispatchMessageW(&msg);
  }
  EnableWindow(g_wnd, TRUE);
  DestroyWindow(wnd);
  SetForegroundWindow(g_wnd);
  SetFocus(GetDlgItem(g_wnd, ID_KEYS));
  return g_captured;
}

static int selected_action(void) {
  return (int)SendDlgItemMessageW(g_wnd, ID_KEYS, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
}

static void key_change(int slot, int ask) {
  int action = selected_action();
  if (action < 0 || action >= ACTIONS) {
    set_status(L"操作を選んでください");
    return;
  }
  int usage = 0;
  if (ask) {
    usage = capture_key(kActions[action].label);
    if (usage == 0) return;
    /* one key, one action: it leaves wherever else it was */
    for (int i = 0; i < ACTIONS; i++) {
      for (int k = 0; k < KEY_SLOTS; k++) {
        if (g_set.keys[i][k] == usage) g_set.keys[i][k] = 0;
      }
    }
  }
  g_set.keys[action][slot] = usage;
  keys_fill();
  set_status(L"");
}


/* ---- the controller page -------------------------------------------------- */

/* Axis and button numbers have to be the game's, and the game gets them
 * from SDL. So the controllers are read here through the SDL3.dll that
 * lies next to the game program, loaded only when this page asks for it
 * (the program still builds and runs without any library of the port). */
typedef unsigned int SdlJoystickId;
static struct {
  int state; /* 0 not tried, 1 ready, -1 not there */
  bool (__cdecl* SetHint)(const char*, const char*);
  bool (__cdecl* InitSubSystem)(unsigned);
  SdlJoystickId* (__cdecl* GetJoysticks)(int*);
  const char* (__cdecl* GetJoystickNameForID)(SdlJoystickId);
  void* (__cdecl* OpenJoystick)(SdlJoystickId);
  void (__cdecl* CloseJoystick)(void*);
  void (__cdecl* UpdateJoysticks)(void);
  int (__cdecl* GetNumJoystickAxes)(void*);
  short (__cdecl* GetJoystickAxis)(void*, int);
  int (__cdecl* GetNumJoystickButtons)(void*);
  bool (__cdecl* GetJoystickButton)(void*, int);
  int (__cdecl* GetNumJoystickHats)(void*);
  unsigned char (__cdecl* GetJoystickHat)(void*, int);
  void (__cdecl* free)(void*);
  SdlJoystickId (__cdecl* AttachVirtualJoystick)(const void*);
  bool (__cdecl* SetJoystickVirtualAxis)(void*, int, short);
  bool (__cdecl* SetJoystickVirtualButton)(void*, int, bool);
} g_sdl;

/* MKGP2PC_PAD_TEST=<axis>,<from>,<to> or b<button>: a controller made of
 * nothing (SDL virtual joystick, 4 axes, 12 buttons) whose axis goes from
 * one value to the other, or whose button goes down, a second after the
 * question for a source opens. For trying this page where no controller
 * can be attached (Wine in a container). */
static void* g_padTest;
static int g_padTestAxis = -1, g_padTestTo, g_padTestButton = -1;

static void pad_test_device(void) {
  struct { /* SDL_VirtualJoystickDesc of SDL 3.2 and later */
    unsigned version;
    unsigned short type, padding, vendor, product, naxes, nbuttons, nballs, nhats, ntouchpads, nsensors, padding2[2];
    unsigned buttonMask, axisMask;
    const char* name;
    const void *touchpads, *sensors;
    void* userdata;
    void* callbacks[8];
  } desc;
  wchar_t text[64];
  if (GetEnvironmentVariableW(L"MKGP2PC_PAD_TEST", text, LEN(text)) == 0 || g_sdl.AttachVirtualJoystick == NULL) return;
  ZeroMemory(&desc, sizeof(desc));
  desc.version = sizeof(desc);
  desc.type = 2; /* SDL_JOYSTICK_TYPE_WHEEL */
  desc.naxes = 4;
  desc.nbuttons = 12;
  desc.name = "mkgp2pc test wheel";
  SdlJoystickId id = g_sdl.AttachVirtualJoystick(&desc);
  g_padTest = id != 0 ? g_sdl.OpenJoystick(id) : NULL;
  if (g_padTest == NULL) return;
  if (text[0] == L'b') {
    g_padTestButton = _wtoi(text + 1);
  } else {
    int from = 0;
    swscanf(text, L"%d,%d,%d", &g_padTestAxis, &from, &g_padTestTo);
    g_sdl.SetJoystickVirtualAxis(g_padTest, g_padTestAxis, (short)from);
  }
}

static int sdl_ready(void) {
  static const struct { const char* name; size_t at; } kFunctions[] = {
#define F(n) {"SDL_" #n, offsetof(__typeof__(g_sdl), n)}
      F(SetHint), F(InitSubSystem), F(GetJoysticks), F(GetJoystickNameForID), F(OpenJoystick), F(CloseJoystick),
      F(UpdateJoysticks), F(GetNumJoystickAxes), F(GetJoystickAxis), F(GetNumJoystickButtons), F(GetJoystickButton),
      F(GetNumJoystickHats), F(GetJoystickHat), F(free), F(AttachVirtualJoystick), F(SetJoystickVirtualAxis),
      F(SetJoystickVirtualButton),
#undef F
  };
  if (g_sdl.state != 0) return g_sdl.state > 0;
  g_sdl.state = -1;
  wchar_t path[MAX_PATH];
  dir_path(path, L"SDL3.dll");
  HMODULE dll = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (dll == NULL) return 0;
  for (int i = 0; i < LEN(kFunctions); i++) {
    FARPROC f = GetProcAddress(dll, kFunctions[i].name);
    if (f == NULL) return 0;
    memcpy((char*)&g_sdl + kFunctions[i].at, &f, sizeof(f));
  }
  /* this program has no SDL window that could have the focus */
  g_sdl.SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
  if (!g_sdl.InitSubSystem(0x200 /* SDL_INIT_JOYSTICK */)) return 0;
  g_sdl.state = 1;
  pad_test_device();
  return 1;
}

#define PAD_DEVICES 8
static void* g_padJoy[PAD_DEVICES];
static wchar_t g_padName[PAD_DEVICES][128];
static int g_padCount;

static void pad_devices_close(void) {
  for (int i = 0; i < g_padCount; i++) {
    if (g_padJoy[i] != NULL) g_sdl.CloseJoystick(g_padJoy[i]);
  }
  g_padCount = 0;
}

static void pad_devices_open(void) {
  int count = 0;
  pad_devices_close();
  g_sdl.UpdateJoysticks();
  SdlJoystickId* ids = g_sdl.GetJoysticks(&count);
  for (int i = 0; ids != NULL && i < count && g_padCount < PAD_DEVICES; i++) {
    const char* name = g_sdl.GetJoystickNameForID(ids[i]);
    void* joy = g_sdl.OpenJoystick(ids[i]);
    if (joy == NULL) continue;
    g_padJoy[g_padCount] = joy;
    MultiByteToWideChar(CP_UTF8, 0, name != NULL ? name : "?", -1, g_padName[g_padCount], LEN(g_padName[0]));
    g_padName[g_padCount][LEN(g_padName[0]) - 1] = 0;
    g_padCount++;
  }
  g_sdl.free(ids);
}

/* The list of controllers: 自動, the saved one, the ones attached now.
 * how: -1 from the settings, without looking for controllers; 0 look once
 * (the page is shown for the first time); 1 look again (再検索). */
static void pad_devices_fill(int how) {
  static int looked;
  HWND box = GetDlgItem(g_wnd, ID_PAD_DEVICE);
  wchar_t chosen[128];
  int sel = (int)SendMessageW(box, CB_GETCURSEL, 0, 0);
  if (how == 0 && looked) return;
  wcscpy(chosen, g_set.padDevice);
  if (how >= 0) {
    chosen[0] = 0;
    if (sel > 0 && SendMessageW(box, CB_GETLBTEXTLEN, (WPARAM)sel, 0) < LEN(chosen)) {
      SendMessageW(box, CB_GETLBTEXT, (WPARAM)sel, (LPARAM)chosen);
    }
    looked = 1;
    if (sdl_ready()) {
      pad_devices_open();
      if (how == 1) {
        wchar_t text[64];
        swprintf(text, LEN(text), L"コントローラ: %d 台", g_padCount);
        set_status(text);
      }
    } else if (how == 1) {
      set_status(L"SDL3.dll を読み込めません");
    }
  }
  SendMessageW(box, CB_RESETCONTENT, 0, 0);
  SendMessageW(box, CB_ADDSTRING, 0, (LPARAM)L"自動");
  sel = 0;
  for (int i = 0; i < g_padCount; i++) {
    if (SendMessageW(box, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)g_padName[i]) == CB_ERR) {
      SendMessageW(box, CB_ADDSTRING, 0, (LPARAM)g_padName[i]);
    }
  }
  if (chosen[0] != 0) {
    sel = (int)SendMessageW(box, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)chosen);
    if (sel == CB_ERR) sel = (int)SendMessageW(box, CB_ADDSTRING, 0, (LPARAM)chosen); /* not attached now */
  }
  SendMessageW(box, CB_SETCURSEL, (WPARAM)sel, 0);
}

/* "a2~" as 軸 2 (逆) */
static const wchar_t* pad_name(const wchar_t* src, wchar_t* buf, int size) {
  wchar_t* end;
  if (src[0] == 0) return L"(既定)";
  if (src[0] == L'-' && src[1] == 0) return L"なし";
  long n = wcstol(src + 1, &end, 10);
  if (end == src + 1) return src;
  if (src[0] == L'a' && (*end == 0 || end[1] == 0)) {
    swprintf(buf, size, L"軸 %ld%ls", n, *end == L'~' ? L" (逆)" : *end == L'+' ? L" (+ 側)" : *end == L'-' ? L" (- 側)" : L"");
  } else if (src[0] == L'b' && *end == 0) {
    swprintf(buf, size, L"ボタン %ld", n);
  } else if (src[0] == L'h' && *end != 0 && end[1] == 0) {
    swprintf(buf, size, L"ハット %ld %ls", n, *end == L'u' ? L"上" : *end == L'd' ? L"下" : *end == L'l' ? L"左" : L"右");
  } else {
    return src;
  }
  return buf;
}

static void pads_fill(void) {
  HWND list = GetDlgItem(g_wnd, ID_PADS);
  wchar_t buf[48];
  for (int i = 0; i < PAD_ROWS; i++) {
    LVITEMW item;
    ZeroMemory(&item, sizeof(item));
    item.iSubItem = 1;
    item.pszText = (wchar_t*)pad_name(g_set.pad[i], buf, LEN(buf));
    SendMessageW(list, LVM_SETITEMTEXTW, (WPARAM)i, (LPARAM)&item);
  }
}

/* Asking for a source: the first button or hat direction that goes down, or
 * the first axis that moves by a quarter of its travel. */
static wchar_t g_padGot[24];
static int g_padGotDevice, g_padCapDone, g_padCapTicks, g_padCapRow;
static int g_padCapOnly; /* the controller chosen in the list, -1: any */
static short g_padBaseAxis[PAD_DEVICES][32];
static unsigned char g_padBaseHat[PAD_DEVICES][4];
static bool g_padBaseButton[PAD_DEVICES][64];

static void padcap_tick(void) {
  enum { SETTLE = 8, MOVED = 16000, AT_END = 20000 };
  g_sdl.UpdateJoysticks();
  g_padCapTicks++;
  if (g_padTest != NULL && g_padCapTicks == 30) {
    if (g_padTestAxis >= 0) g_sdl.SetJoystickVirtualAxis(g_padTest, g_padTestAxis, (short)g_padTestTo);
    if (g_padTestButton >= 0) g_sdl.SetJoystickVirtualButton(g_padTest, g_padTestButton, true);
  }
  for (int d = 0; d < g_padCount; d++) {
    void* joy = g_padJoy[d];
    if (g_padCapOnly >= 0 && d != g_padCapOnly) continue;
    int axes = g_sdl.GetNumJoystickAxes(joy), buttons = g_sdl.GetNumJoystickButtons(joy), hats = g_sdl.GetNumJoystickHats(joy);
    for (int i = 0; i < axes && i < 32; i++) {
      int v = g_sdl.GetJoystickAxis(joy, i), base = g_padBaseAxis[d][i];
      if (g_padCapTicks <= SETTLE) {
        g_padBaseAxis[d][i] = (short)v; /* the first readings may not be the device's yet */
      } else if (v - base > MOVED || base - v > MOVED) {
        const wchar_t* way;
        if (g_padCapRow == 0) {
          way = v > base ? L"" : L"~"; /* asked to turn right */
        } else {
          way = base < -AT_END ? L"" : base > AT_END ? L"~" : v > base ? L"+" : L"-";
        }
        swprintf(g_padGot, LEN(g_padGot), L"a%d%ls", i, way);
        g_padGotDevice = d;
        g_padCapDone = 1;
        return;
      }
    }
    for (int i = 0; i < buttons && i < 64 && g_padCapRow != 0; i++) {
      bool v = g_sdl.GetJoystickButton(joy, i);
      if (g_padCapTicks <= SETTLE) {
        g_padBaseButton[d][i] = v;
      } else if (v && !g_padBaseButton[d][i]) {
        swprintf(g_padGot, LEN(g_padGot), L"b%d", i);
        g_padGotDevice = d;
        g_padCapDone = 1;
        return;
      } else if (!v) {
        g_padBaseButton[d][i] = false;
      }
    }
    for (int i = 0; i < hats && i < 4 && g_padCapRow != 0; i++) {
      unsigned char v = g_sdl.GetJoystickHat(joy, i), fresh = v & (unsigned char)~g_padBaseHat[d][i];
      if (g_padCapTicks <= SETTLE) {
        g_padBaseHat[d][i] = v;
      } else if (fresh != 0) {
        swprintf(g_padGot, LEN(g_padGot), L"h%d%lc", i, fresh & 1 ? L'u' : fresh & 2 ? L'r' : fresh & 4 ? L'd' : L'l');
        g_padGotDevice = d;
        g_padCapDone = 1;
        return;
      } else {
        g_padBaseHat[d][i] = v;
      }
    }
  }
}

static LRESULT CALLBACK padcap_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
  case WM_TIMER:
    padcap_tick();
    return 0;
  case WM_KEYDOWN:
    if (wp == VK_ESCAPE) g_padCapDone = 1;
    return 0;
  case WM_CTLCOLORSTATIC:
    SetBkMode((HDC)wp, TRANSPARENT);
    return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
  case WM_KILLFOCUS:
  case WM_CLOSE:
    g_padCapDone = 1;
    return 0;
  }
  return DefWindowProcW(wnd, msg, wp, lp);
}

/* ask: 1 ask for a source, 0 none, -1 the game's default */
static void pad_change(int ask) {
  int row = (int)SendDlgItemMessageW(g_wnd, ID_PADS, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
  if (row < 0 || row >= PAD_ROWS) {
    set_status(L"操作を選んでください");
    return;
  }
  set_status(L"");
  if (ask <= 0) {
    wcscpy(g_set.pad[row], ask == 0 ? L"-" : L"");
    pads_fill();
    return;
  }
  if (!sdl_ready()) {
    set_status(L"SDL3.dll を読み込めません");
    return;
  }
  pad_devices_fill(1);
  if (g_padCount == 0) {
    set_status(L"コントローラが見つかりません");
    return;
  }
  wchar_t text[160];
  RECT rc;
  GetWindowRect(g_wnd, &rc);
  int w = S(360), h = S(130);
  HWND wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"Mkgp2PadCapture", L"コントローラの割り当て", WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             (rc.left + rc.right - w) / 2, (rc.top + rc.bottom - h) / 2, w, h, g_wnd, NULL, g_inst, NULL);
  if (row == 0) {
    wcscpy(text, L"ハンドルを右に切る");
  } else if (wcscmp(pad_id(row), L"accel") == 0 || wcscmp(pad_id(row), L"brake") == 0) {
    swprintf(text, LEN(text), L"%ls のペダルを踏む (ボタンでも可)", pad_label(row));
  } else {
    swprintf(text, LEN(text), L"%ls のボタンを押す", pad_label(row));
  }
  HWND st = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_CENTER, S(10), S(24), w - S(36), S(60), wnd, (HMENU)1,
                            g_inst, NULL);
  SendMessageW(st, WM_SETFONT, (WPARAM)g_font, TRUE);
  g_padGot[0] = 0;
  g_padCapDone = 0;
  g_padCapTicks = 0;
  g_padCapRow = row;
  g_padCapOnly = -1;
  {
    wchar_t chosen[128];
    int sel = (int)SendDlgItemMessageW(g_wnd, ID_PAD_DEVICE, CB_GETCURSEL, 0, 0);
    if (sel > 0 && SendDlgItemMessageW(g_wnd, ID_PAD_DEVICE, CB_GETLBTEXTLEN, (WPARAM)sel, 0) < LEN(chosen)) {
      SendDlgItemMessageW(g_wnd, ID_PAD_DEVICE, CB_GETLBTEXT, (WPARAM)sel, (LPARAM)chosen);
      for (int d = g_padCount - 1; d >= 0; d--) {
        if (wcscmp(g_padName[d], chosen) == 0) g_padCapOnly = d;
      }
      if (g_padCapOnly < 0) {
        set_status(L"選んだコントローラが見つかりません");
        DestroyWindow(wnd);
        return;
      }
    }
  }
  EnableWindow(g_wnd, FALSE);
  ShowWindow(wnd, SW_SHOW);
  SetFocus(wnd);
  SetTimer(wnd, 1, 30, NULL);
  MSG msg;
  while (!g_padCapDone && GetMessageW(&msg, NULL, 0, 0) > 0) {
    DispatchMessageW(&msg);
  }
  KillTimer(wnd, 1);
  EnableWindow(g_wnd, TRUE);
  DestroyWindow(wnd);
  SetForegroundWindow(g_wnd);
  SetFocus(GetDlgItem(g_wnd, ID_PADS));
  if (g_padGot[0] == 0) return;
  /* one source, one action: it leaves wherever else it was (a pedal axis
   * may still be shared by its two halves, those are different sources) */
  for (int i = 0; i < PAD_ROWS; i++) {
    if (wcscmp(g_set.pad[i], g_padGot) == 0) wcscpy(g_set.pad[i], L"-");
  }
  wcscpy(g_set.pad[row], g_padGot);
  pads_fill();
  /* the numbers belong to the controller they were read from */
  if (g_padCount > 1 && SendDlgItemMessageW(g_wnd, ID_PAD_DEVICE, CB_GETCURSEL, 0, 0) <= 0) {
    int at = (int)SendDlgItemMessageW(g_wnd, ID_PAD_DEVICE, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)g_padName[g_padGotDevice]);
    if (at != CB_ERR) SendDlgItemMessageW(g_wnd, ID_PAD_DEVICE, CB_SETCURSEL, (WPARAM)at, 0);
  }
}

/* ---- making the high-resolution textures --------------------------------- */

/* mkgp2-hires.exe (port/hires/mkgp2_hires.cpp) makes the folder "hires" from
 * the disc image; this window starts it, shows the lines it prints ("stage",
 * "progress", "error", "done") as a bar and can stop it. The program runs in
 * a job object, so that stopping it also stops the enlarger it may have
 * started. */

enum { HR_METHOD = 1, HR_SCALE, HR_MODELS, HR_BAR, HR_TEXT, HR_START, HR_CLOSE };

static HWND g_hr;
static HANDLE g_hrProc, g_hrJob, g_hrPipe;
static char g_hrLine[1024];
static int g_hrLen, g_hrDone, g_hrClosed, g_hrPercent;
static wchar_t g_hrStage[64], g_hrError[400];

static const struct { const char* id; const wchar_t* text; } kHiresStages[] = {
    {"read", L"読み込み"},        {"fonts", L"フォント"},          {"sprites", L"スプライト"},
    {"export", L"書き出し"},      {"download", L"ダウンロード"},   {"enlarge-rgb", L"AI 拡大 (色)"},
    {"enlarge-alpha", L"AI 拡大 (透明度)"}, {"import", L"取り込み"}, {"models", L"3D のテクスチャ"},
    {"import-models", L"取り込み (3D)"}, {"enlarge-models-rgb", L"AI 拡大 (3D、色)"},
    {"enlarge-models-alpha", L"AI 拡大 (3D、透明度)"},
};

static void hires_text(void) {
  wchar_t text[128];
  swprintf(text, LEN(text), L"%ls  %d%%", g_hrStage, g_hrPercent);
  SetDlgItemTextW(g_hr, HR_TEXT, text);
  SendDlgItemMessageW(g_hr, HR_BAR, PBM_SETPOS, (WPARAM)g_hrPercent, 0);
}

static void hires_line(const char* line) {
  if (strncmp(line, "stage ", 6) == 0) {
    MultiByteToWideChar(CP_UTF8, 0, line + 6, -1, g_hrStage, LEN(g_hrStage));
    for (int i = 0; i < LEN(kHiresStages); i++) {
      if (strcmp(line + 6, kHiresStages[i].id) == 0) wcscpy(g_hrStage, kHiresStages[i].text);
    }
    g_hrPercent = 0;
    hires_text();
  } else if (strncmp(line, "progress ", 9) == 0) {
    g_hrPercent = clampi(atoi(line + 9), 0, 100, 0);
    hires_text();
  } else if (strncmp(line, "error ", 6) == 0) {
    MultiByteToWideChar(CP_UTF8, 0, line + 6, -1, g_hrError, LEN(g_hrError));
  } else if (strncmp(line, "done ", 5) == 0) {
    g_hrDone = 1;
  }
}

static void hires_running(int running) {
  EnableWindow(GetDlgItem(g_hr, HR_METHOD), !running);
  EnableWindow(GetDlgItem(g_hr, HR_SCALE), !running);
  EnableWindow(GetDlgItem(g_hr, HR_MODELS), !running);
  EnableWindow(GetDlgItem(g_hr, HR_START), !running);
  SetDlgItemTextW(g_hr, HR_CLOSE, running ? L"中止" : L"閉じる");
}

static void hires_stop(void) {
  if (g_hrJob != NULL) TerminateJobObject(g_hrJob, 1);
}

static void hires_poll(void) {
  if (g_hrProc == NULL) return;
  for (;;) {
    char buf[512];
    DWORD avail = 0, got = 0;
    if (!PeekNamedPipe(g_hrPipe, NULL, 0, NULL, &avail, NULL) || avail == 0) break;
    if (!ReadFile(g_hrPipe, buf, avail < sizeof(buf) ? avail : sizeof(buf), &got, NULL) || got == 0) break;
    for (DWORD i = 0; i < got; i++) {
      if (buf[i] == '\n') {
        g_hrLine[g_hrLen] = 0;
        hires_line(g_hrLine);
        g_hrLen = 0;
      } else if (buf[i] != '\r' && g_hrLen < (int)sizeof(g_hrLine) - 1) {
        g_hrLine[g_hrLen++] = buf[i];
      }
    }
  }
  if (WaitForSingleObject(g_hrProc, 0) != WAIT_OBJECT_0) return;
  DWORD avail = 0;
  if (PeekNamedPipe(g_hrPipe, NULL, 0, NULL, &avail, NULL) && avail != 0) return; /* the last lines first */
  KillTimer(g_hr, TIMER_HIRES);
  CloseHandle(g_hrProc);
  CloseHandle(g_hrPipe);
  CloseHandle(g_hrJob);
  g_hrProc = g_hrPipe = g_hrJob = NULL;
  hires_running(0);
  if (g_hrDone) {
    SendDlgItemMessageW(g_hr, HR_BAR, PBM_SETPOS, 100, 0);
    SetDlgItemTextW(g_hr, HR_TEXT, L"完了");
  } else {
    SendDlgItemMessageW(g_hr, HR_BAR, PBM_SETPOS, 0, 0);
    SetDlgItemTextW(g_hr, HR_TEXT, g_hrError[0] ? g_hrError : L"中止しました");
  }
}

static void hires_start(void) {
  static const wchar_t* const models[] = {NULL, L"realesrgan-x4plus-anime", L"realesrgan-x4plus"};
  wchar_t exe[MAX_PATH], out[MAX_PATH], work[MAX_PATH], tool[MAX_PATH], cmd[2600], iso[MAX_PATH];
  int method = (int)SendDlgItemMessageW(g_hr, HR_METHOD, CB_GETCURSEL, 0, 0);
  int scale = SendDlgItemMessageW(g_hr, HR_SCALE, CB_GETCURSEL, 0, 0) == 1 ? 4 : 2;
  GetDlgItemTextW(g_wnd, ID_ISO, iso, LEN(iso));
  dir_path(exe, HIRES_EXE);
  dir_path(out, L"hires");
  dir_path(work, L"hires-ai");
  dir_path(tool, L"hires-ai\\tool");
  if (!file_exists(exe)) {
    SetDlgItemTextW(g_hr, HR_TEXT, HIRES_EXE L" がありません");
    return;
  }
  if (!file_exists(iso)) {
    SetDlgItemTextW(g_hr, HR_TEXT, L"ISO ファイルがありません");
    return;
  }
  if (g_game != NULL) {
    SetDlgItemTextW(g_hr, HR_TEXT, L"ゲームの終了後に実行してください");
    return;
  }
  if (method < 0 || method > 2) method = 0;
  int models3d = IsDlgButtonChecked(g_hr, HR_MODELS) == BST_CHECKED;
  int n = swprintf(cmd, LEN(cmd), L"\"%ls\" --iso \"%ls\" --out \"%ls\" --scale %d%ls", exe, iso, out, scale,
                   models3d ? L" --models" : L"");
  if (method != 0) {
    if (GetFileAttributesW(tool) == INVALID_FILE_ATTRIBUTES) {
      /* the one place with a sentence: fetching a program needs a yes */
      wchar_t ask[900];
      swprintf(ask, LEN(ask),
               L"AI 拡大には Real-ESRGAN (realesrgan-ncnn-vulkan) が必要です。\n"
               L"次の場所からダウンロードして %ls に置きます。\n\n"
               L"https://github.com/xinntao/Real-ESRGAN/releases/tag/v0.2.5.0\n\n"
               L"ダウンロードしますか？",
               tool);
      if (MessageBoxW(g_hr, ask, L"高解像度テクスチャの作成", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
    }
    /* the 3D models' textures are rendered and painted pictures: always the general model */
    swprintf(cmd + n, LEN(cmd) - n, L" --ai %ls%ls --work \"%ls\" --download", models[method],
             models3d ? L" --ai-models realesrgan-x4plus" : L"", work);
  }

  SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
  HANDLE rd = NULL, wr = NULL;
  if (!CreatePipe(&rd, &wr, &sa, 0)) return;
  SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
  HANDLE job = CreateJobObjectW(NULL, NULL);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
  ZeroMemory(&info, sizeof(info));
  info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
  STARTUPINFOW si;
  PROCESS_INFORMATION pi;
  ZeroMemory(&si, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = si.hStdError = wr;
  si.hStdInput = INVALID_HANDLE_VALUE;
  BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, g_dir, &si, &pi);
  CloseHandle(wr);
  if (!ok) {
    CloseHandle(rd);
    CloseHandle(job);
    SetDlgItemTextW(g_hr, HR_TEXT, L"開始できませんでした");
    return;
  }
  AssignProcessToJobObject(job, pi.hProcess);
  ResumeThread(pi.hThread);
  CloseHandle(pi.hThread);
  g_hrProc = pi.hProcess;
  g_hrJob = job;
  g_hrPipe = rd;
  g_hrLen = g_hrDone = g_hrPercent = 0;
  g_hrError[0] = 0;
  wcscpy(g_hrStage, L"開始");
  hires_text();
  hires_running(1);
  SetTimer(g_hr, TIMER_HIRES, 200, NULL);
}

static LRESULT CALLBACK hires_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
  case WM_COMMAND:
    if (LOWORD(wp) == HR_START && g_hrProc == NULL) {
      hires_start();
    } else if (LOWORD(wp) == HR_CLOSE || LOWORD(wp) == IDCANCEL) {
      if (g_hrProc != NULL) {
        hires_stop();
      } else {
        g_hrClosed = 1;
      }
    }
    return 0;
  case WM_TIMER:
    if (wp == TIMER_HIRES) hires_poll();
    return 0;
  case WM_CTLCOLORSTATIC:
    SetBkMode((HDC)wp, TRANSPARENT);
    return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
  case WM_CLOSE:
    if (g_hrProc != NULL) {
      hires_stop();
    } else {
      g_hrClosed = 1;
    }
    return 0;
  }
  return DefWindowProcW(wnd, msg, wp, lp);
}

static HWND hires_ctl(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
  HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), g_hr, (HMENU)(INT_PTR)id, g_inst,
                           NULL);
  SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
  return c;
}

static void hires_window(void) {
  RECT rc, need = {0, 0, S(400), S(190)};
  DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
  AdjustWindowRectEx(&need, style, FALSE, WS_EX_DLGMODALFRAME);
  int w = need.right - need.left, h = need.bottom - need.top;
  GetWindowRect(g_wnd, &rc);
  g_hr = CreateWindowExW(WS_EX_DLGMODALFRAME, L"Mkgp2Hires", L"高解像度テクスチャの作成", style, (rc.left + rc.right - w) / 2,
                         (rc.top + rc.bottom - h) / 2, w, h, g_wnd, NULL, g_inst, NULL);
  hires_ctl(L"STATIC", L"方式", SS_LEFT, 16, 20, 60, 20, -1);
  HWND c = hires_ctl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 84, 16, 300, 200, HR_METHOD);
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"内蔵フィルタ");
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"AI (Real-ESRGAN、イラスト向け)");
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"AI (Real-ESRGAN、汎用)");
  SendMessageW(c, CB_SETCURSEL, 0, 0);
  hires_ctl(L"STATIC", L"倍率", SS_LEFT, 16, 54, 60, 20, -1);
  c = hires_ctl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 84, 50, 120, 200, HR_SCALE);
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"2 倍");
  SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)L"4 倍");
  SendMessageW(c, CB_SETCURSEL, 0, 0);
  hires_ctl(L"BUTTON", L"3D のテクスチャも", BS_AUTOCHECKBOX | WS_TABSTOP, 220, 52, 164, 20, HR_MODELS);
  c = hires_ctl(PROGRESS_CLASSW, L"", 0, 16, 90, 368, 18, HR_BAR);
  SendMessageW(c, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
  hires_ctl(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, 16, 114, 368, 20, HR_TEXT);
  hires_ctl(L"BUTTON", L"開始", BS_DEFPUSHBUTTON | WS_TABSTOP, 196, 148, 90, 28, HR_START);
  hires_ctl(L"BUTTON", L"閉じる", BS_PUSHBUTTON | WS_TABSTOP, 294, 148, 90, 28, HR_CLOSE);

  g_hrClosed = 0;
  EnableWindow(g_wnd, FALSE);
  ShowWindow(g_hr, SW_SHOW);
  MSG msg;
  while (!g_hrClosed && GetMessageW(&msg, NULL, 0, 0) > 0) {
    if (!IsDialogMessageW(g_hr, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  EnableWindow(g_wnd, TRUE);
  DestroyWindow(g_hr);
  g_hr = NULL;
  SetForegroundWindow(g_wnd);
}

/* ---- main window -------------------------------------------------------- */

/* The game's menu changes the settings file while the game runs (設定 in the
 * Esc menu). When the game has ended and the file is not the one this
 * program wrote before the start, it is read again, so that the window
 * shows those changes and the next start does not write the old values
 * back. What was changed in this window meanwhile and not saved is lost
 * then. */
static FILETIME g_iniTime;
static FILETIME ini_time(void) {
  WIN32_FILE_ATTRIBUTE_DATA data;
  ZeroMemory(&data, sizeof(data));
  GetFileAttributesExW(g_ini, GetFileExInfoStandard, &data);
  return data.ftLastWriteTime;
}

/* ---- the game's dump folders and their copies to hand on -----------------------
 *
 * A crash (dumps\crash_...) or a hang (dumps\hang_f...) leaves a folder with
 * the game's memory, the screen, the card, the cabinet's records and, in a
 * linked game, what the other cabinets sent: their photos and names among
 * it. mkgp2-gfx.exe --share <folder> writes <folder>_share without them
 * (port/platform/debug/share_copy.c, docs/port/crash_trail.md). */
static void open_path(const wchar_t* name);
static wchar_t g_newestDump[MAX_PATH]; /* "crash_..." before the game started */

/* The crash or hang folder written last, "" none. */
static void newest_dump(wchar_t* name, int size) {
  static const wchar_t* const patterns[] = {L"dumps\\crash_*", L"dumps\\hang_*"};
  FILETIME best = {0, 0};
  name[0] = 0;
  for (int i = 0; i < 2; i++) {
    wchar_t pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    dir_path(pattern, patterns[i]);
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && wcsstr(fd.cFileName, L"_share") == NULL &&
          CompareFileTime(&fd.ftCreationTime, &best) > 0) {
        best = fd.ftCreationTime;
        swprintf(name, size, L"%ls", fd.cFileName);
      }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
}

/* Makes <folder>_share (folder relative to this one, or whole) and opens it. */
static void share_folder(const wchar_t* folder) {
  wchar_t exe[MAX_PATH], command[2 * MAX_PATH], out[2 * MAX_PATH];
  dir_path(exe, GAME_EXE);
  size_t n = wcslen(g_dir);
  if (_wcsnicmp(folder, g_dir, n) == 0) {
    folder += n; /* relative: the game reads its arguments in the system's code page */
  }
  swprintf(command, LEN(command), L"\"%ls\" --share \"%ls\"", exe, folder);
  STARTUPINFOW si;
  PROCESS_INFORMATION pi;
  ZeroMemory(&si, sizeof(si));
  si.cb = sizeof(si);
  set_status(L"控えを作っています...");
  if (!CreateProcessW(exe, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, g_dir, &si, &pi)) {
    set_status(L"控えを作れませんでした（ゲーム本体が起動できません）");
    return;
  }
  DWORD code = 1;
  WaitForSingleObject(pi.hProcess, 120000);
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  if (folder[0] != 0 && folder[1] == L':') {
    swprintf(out, LEN(out), L"%ls_share", folder);
  } else {
    swprintf(out, LEN(out), L"%ls%ls_share", g_dir, folder);
  }
  if (GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) {
    set_status(L"控えを作れませんでした");
    return;
  }
  set_status(code == 0 ? L"控えを作りました（写真と名前を抜いたもの）" : L"控えを作りました（trail.bin は読めず、入っていません）");
  ShellExecuteW(g_wnd, L"open", out, NULL, g_dir, SW_SHOWNORMAL);
}

static int CALLBACK share_pick_start(HWND wnd, UINT msg, LPARAM lp, LPARAM data) {
  (void)lp;
  if (msg == BFFM_INITIALIZED) SendMessageW(wnd, BFFM_SETSELECTIONW, TRUE, data);
  return 0;
}
/* 記録の控えを作る...: a dump folder chosen by the player. */
static void share_pick(void) {
  wchar_t start[MAX_PATH], path[MAX_PATH];
  dir_path(start, L"dumps");
  BROWSEINFOW bi;
  ZeroMemory(&bi, sizeof(bi));
  bi.hwndOwner = g_wnd;
  bi.lpszTitle = L"控えを作る記録のフォルダ（dumps の中の crash_... や hang_...）を選んでください。"
                 L"写真と名前を抜いた控えが、その隣に「_share」を付けた名前でできます。";
  bi.ulFlags = BIF_RETURNONLYFSDIRS;
  bi.lpfn = share_pick_start;
  bi.lParam = (LPARAM)start;
  PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi);
  if (id == NULL) return;
  const BOOL ok = SHGetPathFromIDListW(id, path);
  ILFree(id);
  if (ok) share_folder(path);
}

/* After the game: a crash or hang folder it wrote is named, with what it
 * holds and the offer of a copy to hand on. */
/* Whether the end of the game's log holds `word` (the game's lines are
 * ASCII): "INCOMPLETE" or "NOT written" after a crash folder that was cut
 * short or could not be made (diag.c, mkgp2pc_dump_verify). */
static int log_has(const char* word) {
  wchar_t path[MAX_PATH];
  static char tail[65536 + 1];
  dir_path(path, g_logName);
  HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE) return 0;
  LARGE_INTEGER size, at;
  DWORD got = 0;
  GetFileSizeEx(f, &size);
  at.QuadPart = size.QuadPart > 65536 ? size.QuadPart - 65536 : 0;
  SetFilePointerEx(f, at, NULL, FILE_BEGIN);
  ReadFile(f, tail, 65536, &got, NULL);
  CloseHandle(f);
  tail[got] = 0;
  for (DWORD i = 0; i < got; i++) {
    if (tail[i] == 0) tail[i] = ' ';
  }
  return strstr(tail, word) != NULL;
}
static int disk_full(void) {
  ULARGE_INTEGER room;
  return GetDiskFreeSpaceExW(g_dir, &room, NULL, NULL) && room.QuadPart < (1u << 20);
}

static void dump_notice(DWORD code) {
  wchar_t name[MAX_PATH], box[1800], folder[MAX_PATH];
  newest_dump(name, LEN(name));
  if (name[0] == 0 || wcscmp(name, g_newestDump) == 0) {
    /* a crash, and no folder: say why there is none */
    if (code >= 0x80000000u && (disk_full() || log_has("NOT written"))) {
      swprintf(box, LEN(box),
               L"ゲームが落ちましたが、記録のフォルダ（dumps）を残せませんでした。\n%ls\n\n%ls\n\n"
               L"gfx.log には、落ちた場所が書いてあります。",
               g_dir,
               disk_full() ? L"ディスクの空きがありません。空きを作ってください。カード、記録、設定も保存できていないかもしれません。"
                           : L"このフォルダ（または dumps）に書き込めませんでした。ドキュメントの下など、書き込めるフォルダへ、フォルダごと移してください。");
      MessageBoxW(g_wnd, box, L"mkgp2-pc 設定", MB_OK | MB_ICONWARNING);
    }
    return;
  }
  wcscpy(g_newestDump, name);
  swprintf(folder, LEN(folder), L"dumps\\%ls", name);
  const int cut = disk_full() || log_has("INCOMPLETE");
  swprintf(box, LEN(box),
           L"%lsゲームが%lsときの記録を残しました。\n%ls%ls\n\n"
           L"原因を調べるには、このフォルダと gfx.log を開発者に渡してください。\n\n"
           L"このフォルダには、ゲームのメモリと画面、カードと筐体の記録（名前やタイムアタックの記録）、"
           L"操作の記録が入っています。通信対戦では、相手から届いたもの"
           L"（顔写真、名前、カート、走り）も入ります。カメラを使っていれば、自分の顔写真も入ります。\n\n"
           L"知らない人に渡すときは、写真と名前を抜いた「控え」を作れます。控えでも、どこで止まったかと、"
           L"一人プレイの流し直しはできます。通信対戦の流し直しはできません。\n\n"
           L"はい: 控えを作って開く　　いいえ: 記録のフォルダを開く　　キャンセル: 閉じる",
           cut ? L"（ディスクの空きがないか書き込めなかったため、記録は途中までしか書けていません。）\n\n" : L"",
           wcsncmp(name, L"hang_", 5) == 0 ? L"止まった" : L"落ちた", g_dir, folder);
  switch (MessageBoxW(g_wnd, box, L"mkgp2-pc 設定", MB_YESNOCANCEL | MB_ICONINFORMATION | MB_DEFBUTTON3)) {
  case IDYES: share_folder(folder); break;
  case IDNO: open_path(folder); break;
  default: break;
  }
}

static void game_started(void) {
  newest_dump(g_newestDump, LEN(g_newestDump));
  g_iniTime = ini_time();
  EnableWindow(GetDlgItem(g_wnd, ID_START), FALSE);
  set_status(L"実行中");
  SetTimer(g_wnd, TIMER_GAME, 500, NULL);
}


/* Codes with which Windows ends a program whose DLLs it could not load,
 * before any of the game has run: Windows' own window (if any) names the
 * file, in words the player may not connect with this folder. */
static const wchar_t* load_failure(DWORD code) {
  switch (code) {
  case 0xC0000135: return L"ゲームに要る .dll ファイルが見つかりませんでした。";
  case 0xC0000138:
  case 0xC0000139: return L"ゲームの .dll ファイルが、ゲーム本体（mkgp2-gfx.exe）とは別のビルドのものです。";
  case 0xC000007B: return L"ゲームの .dll ファイルが壊れているか、別の種類（64 ビット用など）のものです。";
  case 0xC0000142: return L"ゲームの .dll ファイルを読み込めませんでした。";
  default: return NULL;
  }
}

/* The number of high-resolution pictures the game could not read, from the
 * last such line in its log (gx_shim.cpp, mkgp2pc_space_report); 0 if none. */
static unsigned hires_unread(void) {
  wchar_t log[MAX_PATH];
  static char tail[65536];
  const char* key = " pictures could not be read";
  unsigned n = 0;
  dir_path(log, g_logName);
  HANDLE f = CreateFileW(log, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE) return 0;
  LARGE_INTEGER size;
  DWORD got = 0;
  if (GetFileSizeEx(f, &size)) {
    LARGE_INTEGER at;
    at.QuadPart = size.QuadPart > (LONGLONG)sizeof(tail) - 1 ? size.QuadPart - (LONGLONG)sizeof(tail) + 1 : 0;
    SetFilePointerEx(f, at, NULL, FILE_BEGIN);
    if (!ReadFile(f, tail, sizeof(tail) - 1, &got, NULL)) got = 0;
  }
  CloseHandle(f);
  tail[got] = 0;
  for (char* p = tail; (p = strstr(p, key)) != NULL; p += strlen(key)) {
    char* q = p;
    while (q > tail && q[-1] >= '0' && q[-1] <= '9') q--;
    if (q != p && q - tail >= 7 && memcmp(q - 7, "hires: ", 7) == 0) n = (unsigned)strtoul(q, NULL, 10);
  }
  return n;
}

static void game_poll(void) {
  DWORD code = 0;
  if (g_game == NULL || WaitForSingleObject(g_game, 0) != WAIT_OBJECT_0) return;
  GetExitCodeProcess(g_game, &code);
  CloseHandle(g_game);
  g_game = NULL;
  KillTimer(g_wnd, TIMER_GAME);
  log_exit_code(code);
  wchar_t text[160];
  if (code >= 0x80000000u) {
    swprintf(text, LEN(text), L"異常終了 (0x%08lX)", (unsigned long)code);
  } else {
    swprintf(text, LEN(text), L"終了 (コード %lu)", (unsigned long)code);
  }
  unsigned unread = hires_unread();
  if (unread > 0) { /* first, or the narrow status line cuts it off */
    wchar_t end[96];
    wcscpy(end, text);
    swprintf(text, LEN(text), L"hires の画像 %u 枚が読めませんでした。「作成...」で作り直せます（%ls）", unread, end);
  }
  FILETIME now = ini_time();
  if (CompareFileTime(&now, &g_iniTime) != 0) {
    load_settings(&g_set);
    settings_to_window();
  }
  set_status(text);
  EnableWindow(GetDlgItem(g_wnd, ID_START), TRUE);
  const wchar_t* why = load_failure(code);
  if (why != NULL) {
    wchar_t box[900];
    swprintf(box, LEN(box),
             L"ゲームを始められませんでした（0x%08lX）。\n%ls\n\n"
             L"ビルドでできたフォルダ（dist）の中身を、まとめてもう一度このフォルダにコピーしてください。\n%ls",
             (unsigned long)code, why, g_dir);
    MessageBoxW(g_wnd, box, L"mkgp2-pc 設定", MB_OK | MB_ICONERROR);
  } else {
    dump_notice(code);
  }
}

static void open_path(const wchar_t* name) {
  wchar_t path[MAX_PATH];
  dir_path(path, name);
  if ((INT_PTR)ShellExecuteW(g_wnd, L"open", path, NULL, g_dir, SW_SHOWNORMAL) <= 32) {
    set_status(L"開けませんでした");
  }
}

/* The colour of the tab control's page. With the Windows 11 theme it is a
 * light grey (249,249,249), not the window colour, and labels and check
 * boxes painted in the window colour stood on it as white bands (seen
 * 2026-11-12). No system colour names it, so the tab control is asked to
 * draw itself into a bitmap and one point of the page is read. */
static HBRUSH g_pageBrush;
static void page_color_update(void) {
  RECT rc, page;
  COLORREF color = GetSysColor(COLOR_WINDOW);
  if (g_tab == NULL) return;
  GetClientRect(g_tab, &rc);
  page = rc;
  SendMessageW(g_tab, TCM_ADJUSTRECT, FALSE, (LPARAM)&page);
  HDC screen = GetDC(g_tab);
  HDC dc = CreateCompatibleDC(screen);
  HBITMAP bitmap = CreateCompatibleBitmap(screen, rc.right, rc.bottom);
  if (dc != NULL && bitmap != NULL) {
    HGDIOBJ old = SelectObject(dc, bitmap);
    HBRUSH fill = CreateSolidBrush(color);
    FillRect(dc, &rc, fill);
    DeleteObject(fill);
    SendMessageW(g_tab, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT | PRF_ERASEBKGND);
    COLORREF got = GetPixel(dc, (page.left + page.right) / 2, (page.top + page.bottom) / 2);
    if (got != CLR_INVALID) color = got;
    SelectObject(dc, old);
  }
  if (bitmap != NULL) DeleteObject(bitmap);
  if (dc != NULL) DeleteDC(dc);
  ReleaseDC(g_tab, screen);
  if (g_pageBrush != NULL) DeleteObject(g_pageBrush);
  g_pageBrush = CreateSolidBrush(color);
}

static LRESULT CALLBACK main_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
  case WM_COMMAND:
    switch (LOWORD(wp)) {
    case ID_ISO_BROWSE:
      browse(ID_ISO, L"ISO ファイルを選ぶ", L"ディスクイメージ (*.iso;*.gcm)\0*.iso;*.gcm\0すべてのファイル\0*.*\0");
      break;
    case ID_CARD_BROWSE:
      browse(ID_CARD_FILE, L"カードのファイルを選ぶ", L"カード (*.bin)\0*.bin\0すべてのファイル\0*.*\0");
      break;
    case ID_ASPECT:
      if (HIWORD(wp) == CBN_SELCHANGE) {
        /* the list still shows the other ratio's sizes: read with that one */
        int wide = SendDlgItemMessageW(wnd, ID_ASPECT, CB_GETCURSEL, 0, 0) == 1;
        EnableWindow(GetDlgItem(wnd, ID_WIDE_HUD), wide);
        int i = (int)SendDlgItemMessageW(wnd, ID_SCALE, CB_GETCURSEL, 0, 0);
        scale_fill(wide, scale_list(!wide)[i < 0 || i >= SCALE_CHOICES ? 0 : i]);
      }
      break;
    case ID_HIRES_MAKE: hires_window(); break;
    case ID_CAMERA:
      if (HIWORD(wp) == CBN_DROPDOWN) {
        /* the cameras connected now; looked up here, not at start-up */
        wchar_t now[256];
        camera_selected(now, LEN(now));
        camera_fill(now, 1);
      }
      break;
    case ID_SAVE: save_from_window(); break;
    case ID_START:
      if (g_game == NULL && save_from_window()) {
        wchar_t error[600];
        g_game = start_game(&g_set, error, LEN(error));
        if (g_game == NULL) {
          if (error[0] != 0) MessageBoxW(wnd, error, L"mkgp2-pc 設定", MB_ICONWARNING);
        } else if (g_set.closeOnStart) {
          DestroyWindow(wnd);
        } else {
          game_started();
        }
      }
      break;
    case ID_KEY_SET1: key_change(0, 1); break;
    case ID_KEY_SET2: key_change(1, 1); break;
    case ID_KEY_CLEAR1: key_change(0, 0); break;
    case ID_KEY_CLEAR2: key_change(1, 0); break;
    case ID_KEY_RESET:
      defaults_keys(&g_set);
      keys_fill();
      set_status(L"");
      break;
    case ID_PAD_FIND: pad_devices_fill(1); break;
    case ID_PAD_SET: pad_change(1); break;
    case ID_PAD_CLEAR: pad_change(0); break;
    case ID_PAD_DEFAULT: pad_change(-1); break;
    case ID_PAD_RESET:
      for (int i = 0; i < PAD_ROWS; i++) g_set.pad[i][0] = 0;
      pads_fill();
      set_status(L"");
      break;
    case ID_OPEN_LOG: open_path(LOG_NAME); break;
    case ID_OPEN_FOLDER: open_path(L""); break;
    case ID_SHARE: share_pick(); break;
    }
    return 0;
  case WM_NOTIFY: {
    const NMHDR* hdr = (const NMHDR*)lp;
    if (hdr->idFrom == ID_TAB && hdr->code == TCN_SELCHANGE) {
      int tab = (int)SendMessageW(g_tab, TCM_GETCURSEL, 0, 0);
      show_page(kTabPage[tab < 0 || tab >= PAGES ? 0 : tab]);
      if (kTabPage[tab < 0 || tab >= PAGES ? 0 : tab] == 5) pad_devices_fill(0);
    } else if (hdr->idFrom == ID_KEYS && hdr->code == NM_DBLCLK) {
      const NMITEMACTIVATE* act = (const NMITEMACTIVATE*)lp;
      key_change(act->iSubItem == 2 ? 1 : 0, 1);
    } else if (hdr->idFrom == ID_PADS && hdr->code == NM_DBLCLK) {
      pad_change(1);
    }
    return 0;
  }
  case WM_TIMER:
    if (wp == TIMER_GAME) game_poll();
    return 0;
  case WM_CTLCOLORSTATIC:
    /* labels and check boxes stand on the tab control's page */
    SetBkMode((HDC)wp, TRANSPARENT);
    if (g_pageBrush != NULL && GetDlgCtrlID((HWND)lp) != ID_STATUS) return (LRESULT)g_pageBrush;
    return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
  case WM_THEMECHANGED:
  case WM_SYSCOLORCHANGE:
    page_color_update();
    InvalidateRect(wnd, NULL, TRUE);
    break;
  case WM_DESTROY:
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(wnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
  (void)prev;
  g_inst = inst;
  /* Windows finds no file under a path of 260 characters or more (unless
   * long paths are switched on for the whole system), and the game writes
   * files up to about 80 characters deep into its folder (hires\models\..., dumps\crash_...\).
   * A folder deeper than that is refused with the reason, not with "the game
   * program is missing" as before 2027-01-01. */
  {
    static wchar_t full[32768];
    DWORD n = GetModuleFileNameW(NULL, full, LEN(full));
    wchar_t* cut = wcsrchr(full, L'\\');
    size_t dirLen = cut != NULL ? (size_t)(cut - full) + 1 : n;
    if (n == 0 || n >= LEN(full) || dirLen + DEEPEST_FILE >= MAX_PATH) {
      wchar_t box[1400];
      if (cut != NULL) cut[1] = 0;
      swprintf(box, LEN(box),
               L"このフォルダの場所が長すぎます（%u 文字）。\n%ls\n\n"
               L"Windows は 260 文字を超える場所のファイルを開けません。ゲームはこのフォルダの中にさらに深くファイルを書くので、"
               L"フォルダの場所は %u 文字までにしてください。C:\\Games のような短い場所へ、フォルダごと移してください。",
               (unsigned)dirLen, full, (unsigned)(MAX_PATH - 1 - DEEPEST_FILE));
      MessageBoxW(NULL, box, L"mkgp2-pc 設定", MB_ICONWARNING);
      return 1;
    }
    wcscpy(g_dir, full);
  }
  wchar_t* slash = wcsrchr(g_dir, L'\\');
  if (slash != NULL) slash[1] = 0;
  dir_path(g_ini, INI_NAME);
  load_settings(&g_set);

  if (cmd != NULL && wcsstr(cmd, L"--run") != NULL) {
    wchar_t error[600];
    HANDLE game = start_game(&g_set, error, LEN(error));
    if (game == NULL) {
      if (error[0] != 0) MessageBoxW(NULL, error, L"mkgp2-pc 設定", MB_ICONWARNING);
      return 1;
    }
    CloseHandle(game);
    return 0;
  }

  INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS};
  InitCommonControlsEx(&icc);
  HDC dc = GetDC(NULL);
  g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
  ReleaseDC(NULL, dc);
  NONCLIENTMETRICSW ncm;
  ZeroMemory(&ncm, sizeof(ncm));
  ncm.cbSize = sizeof(ncm);
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
  }
  if (g_font == NULL) g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

  WNDCLASSEXW wc;
  ZeroMemory(&wc, sizeof(wc));
  wc.cbSize = sizeof(wc);
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
  wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
  wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
  wc.lpfnWndProc = main_proc;
  wc.lpszClassName = L"Mkgp2Launcher";
  RegisterClassExW(&wc);
  wc.lpfnWndProc = capture_proc;
  wc.lpszClassName = L"Mkgp2KeyCapture";
  RegisterClassExW(&wc);
  wc.lpfnWndProc = padcap_proc;
  wc.lpszClassName = L"Mkgp2PadCapture";
  RegisterClassExW(&wc);
  wc.lpfnWndProc = hires_proc;
  wc.lpszClassName = L"Mkgp2Hires";
  RegisterClassExW(&wc);

  DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
  RECT rc = {0, 0, S(560), S(460)};
  AdjustWindowRectEx(&rc, style, FALSE, 0);
  g_wnd = CreateWindowExW(0, L"Mkgp2Launcher", L"mkgp2-pc 設定", style, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
                          rc.bottom - rc.top, NULL, NULL, inst, NULL);
  create_controls();
  page_color_update();
  settings_to_window();
  show_page(0);
  wchar_t exe[MAX_PATH];
  dir_path(exe, GAME_EXE);
  if (!file_exists(exe)) {
    set_status( GAME_EXE L" がありません");
  }
  ShowWindow(g_wnd, show);
  UpdateWindow(g_wnd);

  MSG msg;
  while (GetMessageW(&msg, NULL, 0, 0) > 0) {
    if (!IsDialogMessageW(g_wnd, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  return 0;
}
