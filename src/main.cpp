#include "dumper.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <unistd.h>

using CreateInterfaceFn = void *(*)(const char *name, int *retcode);

static bool path_ends_with(const char *path, const char *suffix) {
  size_t path_len = strlen(path);
  size_t suffix_len = strlen(suffix);
  if (suffix_len > path_len)
    return false;
  return strcmp(path + path_len - suffix_len, suffix) == 0;
}

static const char *find_dylib_path(const char *dylib_name) {
  uint32_t count = _dyld_image_count();
  for (uint32_t i = 0; i < count; i++) {
    const char *name = _dyld_get_image_name(i);
    if (name && path_ends_with(name, dylib_name))
      return name;
  }
  return nullptr;
}

static void resolve_dump_path(char *out, size_t out_size) {
  if (!out || out_size == 0)
    return;

  const char *env_path = std::getenv("NETVARS_DUMP_PATH");
  if (env_path && env_path[0] != '\0') {
    if (env_path[0] != '/') {
      char cwd[1024] = {0};
      if (getcwd(cwd, sizeof(cwd))) {
        std::snprintf(out, out_size, "%s/%s", cwd, env_path);
        return;
      }
    }
    std::snprintf(out, out_size, "%s", env_path);
    return;
  }

  const char *home = std::getenv("HOME");
  if (home && home[0] != '\0') {
    std::snprintf(out, out_size, "%s/%s", home, "netvars_dump.h");
    return;
  }

  std::snprintf(out, out_size, "%s", "/tmp/netvars_dump.h");
}

static void *dumper_thread(void *) {
  fprintf(stderr, "[netvar_dumper] waiting for client.dylib...\n");

  char client_path[1024] = {0};
  bool found = false;

  for (int i = 0; i < 1200; i++) {
    const char *path = find_dylib_path("/client.dylib");
    if (path) {
      strncpy(client_path, path, sizeof(client_path) - 1);
      found = true;
      break;
    }
    usleep(100000); // 100ms
  }

  if (!found) {
    fprintf(stderr,
            "[netvar_dumper] ERROR: timed out waiting for client.dylib\n");
    return nullptr;
  }

  fprintf(stderr, "[netvar_dumper] client.dylib found at: %s\n", client_path);

  // Retry loop for interface resolution
  for (int attempt = 0; attempt < 30; attempt++) {
    sleep(2);

    void *handle = dlopen(client_path, RTLD_NOLOAD);
    if (!handle) {
      fprintf(stderr, "[netvar_dumper] dlopen failed: %s\n", dlerror());
      continue;
    }

    auto factory =
        reinterpret_cast<CreateInterfaceFn>(dlsym(handle, "CreateInterface"));
    if (!factory) {
      dlclose(handle);
      continue;
    }

    int retcode = 0;
    void *clientDLL = factory("VClient017", &retcode);
    dlclose(handle);

    if (clientDLL) {
      fprintf(stderr, "[netvar_dumper] VClient017 resolved at %p\n", clientDLL);

      char dump_path[2048] = {0};
      resolve_dump_path(dump_path, sizeof(dump_path));

      NetvarManager::DumpNetvars(clientDLL, dump_path);

      fprintf(stderr, "[netvar_dumper] dump complete, exiting thread\n");
      return nullptr;
    }
  }

  fprintf(stderr, "[netvar_dumper] ERROR: gave up resolving VClient017\n");
  return nullptr;
}

__attribute__((constructor)) static void dumper_init() {
  fprintf(stderr, "\n=== netvar_dumper loaded ===\n\n");

  pthread_t tid;
  if (pthread_create(&tid, nullptr, dumper_thread, nullptr) == 0) {
    pthread_detach(tid);
  } else {
    fprintf(stderr, "[netvar_dumper] ERROR: failed to create thread\n");
  }
}
