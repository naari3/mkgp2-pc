/* Reading, replacing and locking the player's files: mkgp2pc/save_file.h. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#endif

#include <mkgp2pc/save_file.h>

int mkgp2pc_save_read(const char* path, uint8_t* buf, int max) {
  FILE* f = fopen(path, "rb");
  if (f == NULL) {
    return errno == ENOENT ? SAVE_MISSING : SAVE_UNREADABLE;
  }
  int n = (int)fread(buf, 1, (size_t)max, f);
  int bad = ferror(f);
  fclose(f);
  return bad ? SAVE_UNREADABLE : n;
}

#ifdef _WIN32

static int exists(const char* path) { return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES; }
static int read_only(const char* path) {
  DWORD a = GetFileAttributesA(path);
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY) != 0;
}
static int flush_file(FILE* f) { return _commit(_fileno(f)) == 0; }

/* MoveFileEx does not replace a file another program has open, not even
 * when that program allows it to be deleted, as backup programs, indexers and
 * virus scanners do. The rename of Windows 10 1709 and later does: the other
 * program keeps the old file until it closes it. (Not on FAT, where the call
 * fails and MoveFileEx is asked.) */
static int rename_open(const char* from, const char* to) {
  struct { /* FILE_RENAME_INFO, with room for the name */
    DWORD flags;
    HANDLE root;
    DWORD length;
    WCHAR name[1100];
  } info;
  enum { REPLACE_IF_EXISTS = 1, POSIX_SEMANTICS = 2, FILE_RENAME_INFO_EX = 22 };
  memset(&info, 0, sizeof(info));
  WCHAR full[1100];
  int n = MultiByteToWideChar(CP_ACP, 0, to, -1, full, 1100);
  DWORD size = n > 0 ? GetFullPathNameW(full, 1100, info.name, NULL) : 0;
  if (size == 0 || size >= 1100) {
    return 0;
  }
  info.flags = REPLACE_IF_EXISTS | POSIX_SEMANTICS;
  info.length = size * sizeof(WCHAR);
  HANDLE h = CreateFileA(from, DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                         FILE_FLAG_WRITE_THROUGH, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    return 0;
  }
  int ok = SetFileInformationByHandle(h, (FILE_INFO_BY_HANDLE_CLASS)FILE_RENAME_INFO_EX, &info, sizeof(info)) != 0;
  CloseHandle(h);
  return ok;
}

/* A virus scanner or an indexer may hold a new file for a moment. */
static int rename_over(const char* from, const char* to) {
  for (int i = 0;; i++) {
    if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      return 1;
    }
    DWORD e = GetLastError();
    if (rename_open(from, to)) {
      return 1;
    }
    if (i == 10 || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION)) {
      return 0;
    }
    Sleep(10);
  }
}

int mkgp2pc_save_lock(const char* path, SaveLock* lock) {
  char name[1100];
  snprintf(name, sizeof(name), "%s.lock", path);
  HANDLE h = CreateFileA(name, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
  if (h != INVALID_HANDLE_VALUE) {
    *lock = (SaveLock)h;
    return SAVE_LOCK_TAKEN;
  }
  *lock = 0;
  return GetLastError() == ERROR_SHARING_VIOLATION ? SAVE_LOCK_IN_USE : SAVE_LOCK_FAILED;
}

void mkgp2pc_save_unlock(SaveLock* lock) {
  if (*lock != 0) {
    CloseHandle((HANDLE)*lock);
    *lock = 0;
  }
}

#else

static int exists(const char* path) {
  struct stat st;
  return lstat(path, &st) == 0;
}
/* (rename() does not ask the file it replaces, only the directory) */
static int read_only(const char* path) {
  struct stat st;
  return stat(path, &st) == 0 && (st.st_mode & 0222) == 0;
}
static int flush_file(FILE* f) { return fsync(fileno(f)) == 0; }
static int rename_over(const char* from, const char* to) { return rename(from, to) == 0; }

int mkgp2pc_save_lock(const char* path, SaveLock* lock) {
  char name[1100];
  snprintf(name, sizeof(name), "%s.lock", path);
  *lock = 0;
  int fd = open(name, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  if (fd < 0) {
    return SAVE_LOCK_FAILED;
  }
  if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
    int busy = errno == EWOULDBLOCK;
    close(fd);
    return busy ? SAVE_LOCK_IN_USE : SAVE_LOCK_FAILED;
  }
  *lock = (SaveLock)fd + 1;
  return SAVE_LOCK_TAKEN;
}

void mkgp2pc_save_unlock(SaveLock* lock) {
  if (*lock != 0) {
    close((int)(*lock - 1));
    *lock = 0;
  }
}

#endif

/* The new file, written and closed: the quick half of a save. */
static int write_fresh(const char* path, const char* fresh, const uint8_t* data, int n) {
  if (read_only(path)) {
    return 0;
  }
  FILE* f = fopen(fresh, "wb");
  if (f == NULL) {
    return 0;
  }
  int ok = fwrite(data, 1, (size_t)n, f) == (size_t)n && fflush(f) == 0;
  ok = fclose(f) == 0 && ok;
  if (!ok) {
    remove(fresh);
  }
  return ok;
}

/* The slow half: the new file on the disk (which can take tens of
 * milliseconds on Windows), then in place of the old one. */
static int put_fresh(const char* path, const char* fresh, const char* keep) {
  FILE* f = fopen(fresh, "r+b");
  int ok = f != NULL && flush_file(f);
  ok = f != NULL && fclose(f) == 0 && ok;
  /* The new file is on the disk before the old one is touched. */
  int moved = ok && keep != NULL && exists(path);
  if (moved && (exists(keep) || !rename_over(path, keep))) {
    ok = moved = 0;
  }
  if (!ok || !rename_over(fresh, path)) {
    if (moved) {
      rename_over(keep, path);
    }
    remove(fresh);
    return 0;
  }
  return 1;
}

int mkgp2pc_save_write(const char* path, const uint8_t* data, int n, const char* keep) {
  char fresh[1100];
  mkgp2pc_save_wait();
  snprintf(fresh, sizeof(fresh), "%s.new", path);
  return write_fresh(path, fresh, data, n) && put_fresh(path, fresh, keep);
}

/* The save that mkgp2pc_save_write_later left to its thread. */
static struct {
  char path[1024], fresh[1100], keep[1100];
  int hasKeep;
  void (*done)(int ok);
  int running;
#ifdef _WIN32
  HANDLE thread;
#else
  pthread_t thread;
#endif
} s_later;

#ifdef _WIN32
static DWORD WINAPI later_main(LPVOID unused) {
#else
static void* later_main(void* unused) {
#endif
  (void)unused;
  int ok = put_fresh(s_later.path, s_later.fresh, s_later.hasKeep ? s_later.keep : NULL);
  if (s_later.done != NULL) {
    s_later.done(ok);
  }
  return 0;
}

/* (the game's thread, and a way out on another: one joins) */
#ifdef _WIN32
static SRWLOCK s_laterLock = SRWLOCK_INIT;
#else
static pthread_mutex_t s_laterLock = PTHREAD_MUTEX_INITIALIZER;
#endif
void mkgp2pc_save_wait(void) {
#ifdef _WIN32
  AcquireSRWLockExclusive(&s_laterLock);
  if (s_later.running) {
    WaitForSingleObject(s_later.thread, INFINITE);
    CloseHandle(s_later.thread);
  }
  s_later.running = 0;
  ReleaseSRWLockExclusive(&s_laterLock);
#else
  pthread_mutex_lock(&s_laterLock);
  if (s_later.running) {
    pthread_join(s_later.thread, NULL);
  }
  s_later.running = 0;
  pthread_mutex_unlock(&s_laterLock);
#endif
}

int mkgp2pc_save_write_later(const char* path, const uint8_t* data, int n, const char* keep, void (*done)(int ok)) {
  static int s_atexit;
  mkgp2pc_save_wait();
  snprintf(s_later.path, sizeof(s_later.path), "%s", path);
  snprintf(s_later.fresh, sizeof(s_later.fresh), "%s.new", path);
  snprintf(s_later.keep, sizeof(s_later.keep), "%s", keep != NULL ? keep : "");
  s_later.hasKeep = keep != NULL;
  s_later.done = done;
  if (!write_fresh(path, s_later.fresh, data, n)) {
    return 0;
  }
  if (!s_atexit) {
    s_atexit = 1;
    atexit(mkgp2pc_save_wait);
  }
#ifdef _WIN32
  s_later.thread = CreateThread(NULL, 0, later_main, NULL, 0, NULL);
  s_later.running = s_later.thread != NULL;
#else
  s_later.running = pthread_create(&s_later.thread, NULL, later_main, NULL) == 0;
#endif
  if (!s_later.running) {
    later_main(NULL);
  }
  return 1;
}

/* Why a write of `path` failed, in words for the log, asked right after it. */
const char* mkgp2pc_save_reason(const char* path) {
  static char text[160];
  const int err = errno;
  char dir[1100];
  snprintf(dir, sizeof(dir), "%s", path);
  char* cut = strrchr(dir, '/');
  char* cut2 = strrchr(dir, '\\');
  if (cut2 != NULL && (cut == NULL || cut2 > cut)) {
    cut = cut2;
  }
  if (cut != NULL) {
    cut[1] = 0;
  } else {
    snprintf(dir, sizeof(dir), ".");
  }
#ifdef _WIN32
  ULARGE_INTEGER room;
  const int full = GetDiskFreeSpaceExA(dir, &room, NULL, NULL) && room.QuadPart < 64 * 1024;
#else
  struct statvfs v;
  const int full = statvfs(dir, &v) == 0 && (unsigned long long)v.f_bavail * v.f_frsize < 64 * 1024;
#endif
  if (read_only(path)) {
    snprintf(text, sizeof(text), "the file is marked read-only");
  } else if (full) {
    snprintf(text, sizeof(text), "the disk is full");
  } else {
    snprintf(text, sizeof(text), "%s", strerror(err));
  }
  return text;
}

static volatile int s_problem[3];

void mkgp2pc_save_set_problem(int which, int on) { s_problem[which] = on; }

const char* mkgp2pc_save_problem(void) {
  static const char* const text[8] = {
      NULL,
      "THE CARD CANNOT BE SAVED / カードを保存できません",
      "RECORDS AND SETTINGS CANNOT BE SAVED / 記録と設定を保存できません",
      "NOTHING CAN BE SAVED / カードも記録も保存できません",
      "THE MENU'S SETTINGS CANNOT BE SAVED (mkgp2-pc.ini) / メニューの設定を保存できません",
      "THE CARD AND THE MENU'S SETTINGS CANNOT BE SAVED / カードとメニューの設定を保存できません",
      "RECORDS AND SETTINGS CANNOT BE SAVED / 記録と設定を保存できません",
      "NOTHING CAN BE SAVED / カードも記録も設定も保存できません",
  };
  return text[(s_problem[SAVE_CARD] ? 1 : 0) | (s_problem[SAVE_BACKUP] ? 2 : 0) | (s_problem[SAVE_SETTINGS] ? 4 : 0)];
}
