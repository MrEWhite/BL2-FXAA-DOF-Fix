#include "log.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace logfile {
namespace {

HANDLE gFile = INVALID_HANDLE_VALUE;
CRITICAL_SECTION gLock;

}  // namespace

void Open(void* module) {
  InitializeCriticalSection(&gLock);

  char path[MAX_PATH];
  const DWORD length = GetModuleFileNameA(static_cast<HMODULE>(module), path, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) {
    return;
  }
  char* extension = std::strrchr(path, '.');
  char* folder = std::strrchr(path, '\\');
  if (extension != nullptr && (folder == nullptr || extension > folder)) {
    *extension = '\0';
  }
  if (std::strlen(path) + sizeof(".log") > MAX_PATH) {
    return;
  }
  std::strcat(path, ".log");
  gFile = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void Write(const char* format, ...) {
  if (gFile == INVALID_HANDLE_VALUE) {
    return;
  }
  char line[1024];
  SYSTEMTIME now;
  GetLocalTime(&now);
  int used = std::snprintf(line, sizeof(line), "[%02u:%02u:%02u] ", now.wHour, now.wMinute, now.wSecond);

  va_list args;
  va_start(args, format);
  const int room = static_cast<int>(sizeof(line)) - used - 2;  // keep 2 bytes for "\r\n"
  const int written = std::vsnprintf(line + used, room, format, args);
  va_end(args);
  if (written > 0) {
    used += (written < room) ? written : room - 1;  // vsnprintf truncates and reports the full length
  }
  line[used++] = '\r';
  line[used++] = '\n';

  EnterCriticalSection(&gLock);
  DWORD bytesWritten;
  WriteFile(gFile, line, static_cast<DWORD>(used), &bytesWritten, nullptr);
  LeaveCriticalSection(&gLock);
}

}  // namespace logfile
