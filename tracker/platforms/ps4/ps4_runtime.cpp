// Runtime support for the PS4 port: workspace paths, libc workarounds and exit.

#include "ps4_runtime.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <orbis/SystemService.h>

static const char kWorkspaceDir[] = "/data/choochootracker";

extern "C" void ps4Log(const char* format, ...) {
  static bool started = false;
  char line[1024];
  va_list args;
  va_start(args, format);
  int length = vsnprintf(line, sizeof(line) - 1, format, args);
  va_end(args);
  if (length < 0) return;
  if (length > (int)sizeof(line) - 2) length = (int)sizeof(line) - 2;
  line[length++] = '\n';
  mkdir(kWorkspaceDir, 0777);
  // open/write/close each time so the line survives a crash right after.
  int fd = open("/data/choochootracker/log.txt",
                O_WRONLY | O_CREAT | (started ? O_APPEND : O_TRUNC), 0666);
  if (fd < 0) return;
  started = true;
  write(fd, line, (size_t)length);
  close(fd);
}

extern "C" int ps4SafeAreaPercent(void) {
  static const int kDefaultPercent = 90;
  static const char kPath[] = "/data/choochootracker/safe_area.txt";
  int percent = kDefaultPercent;
  FILE* file = fopen(kPath, "r");
  if (file) {
    int value = 0;
    if (fscanf(file, "%d", &value) == 1) percent = value;
    fclose(file);
  } else if ((file = fopen(kPath, "w")) != NULL) {
    fprintf(file, "%d\n", kDefaultPercent);
    fclose(file);
  }
  if (percent < 50) percent = 50;
  if (percent > 100) percent = 100;
  return percent;
}

extern "C" void ps4Exit(void) {
  sceSystemServiceLoadExec("exit", NULL);
  // Only reached if the system call failed.
  _exit(0);
}

// libc++abi calls this to register destructors of thread_local objects. The
// OpenOrbis libc does not provide it. The tracker's thread_local objects live
// for the whole process, so skipping their destructors at thread exit is safe.
extern "C" int __cxa_thread_atexit_impl(void (*)(void*), void*, void*) {
  return 0;
}

// The console refuses chdir(), and has no /tmp, but the tracker uses many
// relative paths ("instruments/...", "title/...", "projects/...") and
// tmpfile(). Linking with --wrap (see Makefile.ps4) redirects the libc entry
// points below here: a relative path is resolved against the workspace.
static const char* resolveWorkspacePath(const char* path, char* buffer, size_t size) {
  if (!path || path[0] == '/' || path[0] == '\0') return path;
  while (path[0] == '.' && path[1] == '/') path += 2;
  int length = snprintf(buffer, size, "%s/%s", kWorkspaceDir, path);
  if (length < 0 || (size_t)length >= size) return path;
  return buffer;
}

#define WS_PATH(name) \
  char name##Buffer[4096]; \
  name = resolveWorkspacePath(name, name##Buffer, sizeof(name##Buffer))

extern "C" {
FILE* __real_fopen(const char*, const char*);
FILE* __real_freopen(const char*, const char*, FILE*);
int __real_open(const char*, int, ...);
DIR* __real_opendir(const char*);
int __real_stat(const char*, struct stat*);
int __real_lstat(const char*, struct stat*);
int __real_access(const char*, int);
int __real_mkdir(const char*, mode_t);
int __real_rmdir(const char*);
int __real_unlink(const char*);
int __real_remove(const char*);
int __real_rename(const char*, const char*);
void* __real_malloc(size_t);

// The tracker was developed on systems where fresh heap memory reads as zero,
// and some state it reads before writing it (found as a pitch that drifted
// upward during playback) relies on that. The OpenOrbis allocator reuses dirty
// blocks, so every allocation (including operator new) is cleared. Locals get
// the same treatment from -ftrivial-auto-var-init=zero in Makefile.ps4.
void* __wrap_malloc(size_t size) {
  void* block = __real_malloc(size);
  if (block) memset(block, 0, size);
  return block;
}

// Project archives (.cct zip bundles) use tmpfile() for the project text and
// every sample. Create an anonymous file in the workspace instead: it is
// unlinked right after opening, and leftovers of a crashed run are removed on
// first use.
FILE* __wrap_tmpfile(void) {
  static const char kTmpDir[] = "/data/choochootracker/tmp";
  static bool cleaned = false;
  static unsigned counter = 0;
  if (!cleaned) {
    cleaned = true;
    __real_mkdir(kTmpDir, 0777);
    if (DIR* dir = __real_opendir(kTmpDir)) {
      while (struct dirent* entry = readdir(dir)) {
        if (entry->d_name[0] == '.') continue;
        char old[512];
        snprintf(old, sizeof(old), "%s/%s", kTmpDir, entry->d_name);
        __real_unlink(old);
      }
      closedir(dir);
    }
  }
  char path[512];
  snprintf(path, sizeof(path), "%s/cct-%u.tmp", kTmpDir, counter++);
  FILE* file = __real_fopen(path, "w+b");
  if (!file) {
    ps4Log("tmpfile: cannot create %s", path);
    return NULL;
  }
  __real_unlink(path);
  return file;
}

FILE* __wrap_fopen(const char* path, const char* mode) {
  WS_PATH(path);
  return __real_fopen(path, mode);
}
FILE* __wrap_freopen(const char* path, const char* mode, FILE* stream) {
  WS_PATH(path);
  return __real_freopen(path, mode, stream);
}
int __wrap_open(const char* path, int flags, ...) {
  WS_PATH(path);
  mode_t mode = 0;
  if (flags & O_CREAT) {
    va_list args;
    va_start(args, flags);
    mode = (mode_t)va_arg(args, int);
    va_end(args);
  }
  return __real_open(path, flags, mode);
}
DIR* __wrap_opendir(const char* path) {
  WS_PATH(path);
  return __real_opendir(path);
}
int __wrap_stat(const char* path, struct stat* info) {
  WS_PATH(path);
  return __real_stat(path, info);
}
int __wrap_lstat(const char* path, struct stat* info) {
  WS_PATH(path);
  return __real_lstat(path, info);
}
int __wrap_access(const char* path, int mode) {
  WS_PATH(path);
  return __real_access(path, mode);
}
int __wrap_mkdir(const char* path, mode_t mode) {
  WS_PATH(path);
  return __real_mkdir(path, mode);
}
int __wrap_rmdir(const char* path) {
  WS_PATH(path);
  return __real_rmdir(path);
}
int __wrap_unlink(const char* path) {
  WS_PATH(path);
  return __real_unlink(path);
}
int __wrap_remove(const char* path) {
  WS_PATH(path);
  return __real_remove(path);
}
int __wrap_rename(const char* from, const char* to) {
  WS_PATH(from);
  WS_PATH(to);
  return __real_rename(from, to);
}
}
