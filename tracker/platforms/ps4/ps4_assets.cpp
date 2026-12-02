// Bundled data for the PS4 port. The package content is mounted read-only at
// /app0 and the bundled data is packed in assets/common: it is copied into the
// writable workspace on launch, keeping files that already exist (settings,
// projects). Plain POSIX calls are used because std::filesystem copying is not
// reliable with the OpenOrbis libc, and the console refuses chdir(): relative
// paths are resolved against the workspace by the wrappers in ps4_runtime.cpp.

#include "../../src/corelib/corelib_assets.h"
#include "../../src/corelib/corelib_file.h"
#include "ps4_runtime.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <string>

static int copyFile(const std::string& from, const std::string& to) {
  FILE* in = fopen(from.c_str(), "rb");
  if (!in) {
    ps4Log("cannot open %s: %s", from.c_str(), strerror(errno));
    return -1;
  }
  FILE* out = fopen(to.c_str(), "wb");
  if (!out) {
    ps4Log("cannot create %s: %s", to.c_str(), strerror(errno));
    fclose(in);
    return -1;
  }
  static char buffer[65536];
  size_t count;
  int result = 0;
  while ((count = fread(buffer, 1, sizeof(buffer), in)) > 0) {
    if (fwrite(buffer, 1, count, out) != count) { result = -1; break; }
  }
  fclose(in);
  if (fclose(out) != 0) result = -1;
  if (result != 0) ps4Log("copy failed for %s", to.c_str());
  return result;
}

static int seedDirectory(const std::string& from, const std::string& to) {
  mkdir(to.c_str(), 0777);
  DIR* dir = opendir(from.c_str());
  if (!dir) {
    ps4Log("cannot open directory %s: %s", from.c_str(), strerror(errno));
    return -1;
  }
  int result = 0;
  while (struct dirent* entry = readdir(dir)) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
    const std::string source = from + "/" + entry->d_name;
    const std::string target = to + "/" + entry->d_name;
    struct stat info;
    if (stat(source.c_str(), &info) != 0) continue;
    if (S_ISDIR(info.st_mode)) {
      if (seedDirectory(source, target) != 0) result = -1;
    } else if (stat(target.c_str(), &info) != 0) {
      if (copyFile(source, target) != 0) result = -1;
    }
  }
  closedir(dir);
  return result;
}

int assetsInit(void) {
  // The main loop calls this again after startup: seed only once.
  static bool done = false;
  if (done) return 0;
  done = true;
  char workspace[4096];
  if (fileGetDefaultDirectory(workspace, sizeof(workspace)) != 0) {
    ps4Log("workspace unavailable");
    return 1;
  }
  if (seedDirectory("/app0/assets/common", workspace) != 0)
    ps4Log("some bundled files could not be copied, continuing");
  return 0;
}
