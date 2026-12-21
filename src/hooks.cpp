#include "hooks.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <cstring>

#include "log.h"

namespace hooks {
namespace {

// Import tables and vtables are read-only. PAGE_EXECUTE_READWRITE rather than PAGE_READWRITE,
// because a vtable can share a page with code, which must stay executable.
bool WritePointer(void** slot, void* value) {
  DWORD oldProtection;
  if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtection)) {
    return false;
  }
  InterlockedExchangePointer(slot, value);
  DWORD unused;
  VirtualProtect(slot, sizeof(void*), oldProtection, &unused);
  return true;
}

// One lock for all vtable hooks: they are installed rarely (once per device class).
CRITICAL_SECTION gInstallLock;

CRITICAL_SECTION* InstallLock() { return &gInstallLock; }

void** VtableOf(void* object) { return *static_cast<void***>(object); }

}  // namespace

void Initialize() { InitializeCriticalSection(&gInstallLock); }

bool HookImport(void* module, const char* dllName, const char* functionName, void* replacement, void** original) {
  BYTE* base = static_cast<BYTE*>(module);
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return false;
  }
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) {
    return false;
  }
  const IMAGE_DATA_DIRECTORY& imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (imports.VirtualAddress == 0) {
    return false;
  }

  for (auto* dll = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress); dll->Name != 0; ++dll) {
    if (lstrcmpiA(reinterpret_cast<const char*>(base + dll->Name), dllName) != 0 || dll->OriginalFirstThunk == 0) {
      continue;
    }
    // OriginalFirstThunk lists the imported names; FirstThunk holds the resolved addresses, in the
    // same order.
    auto* name = reinterpret_cast<IMAGE_THUNK_DATA*>(base + dll->OriginalFirstThunk);
    auto* address = reinterpret_cast<IMAGE_THUNK_DATA*>(base + dll->FirstThunk);
    for (; name->u1.AddressOfData != 0; ++name, ++address) {
      if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) {
        continue;
      }
      const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData);
      if (std::strcmp(reinterpret_cast<const char*>(byName->Name), functionName) != 0) {
        continue;
      }
      void** slot = reinterpret_cast<void**>(&address->u1.Function);
      if (*slot == replacement) {
        return true;  // already hooked
      }
      *original = *slot;
      return WritePointer(slot, replacement);
    }
  }
  return false;
}

VtableSlotHook::VtableSlotHook(size_t slot, void* replacement, const char* name)
    : slot_(slot), replacement_(replacement), name_(name) {}

void* VtableSlotHook::Original(void* object) const {
  void** vtable = VtableOf(object);
  const long count = count_;
  for (long i = 0; i < count; ++i) {
    if (entries_[i].vtable == vtable) {
      return entries_[i].original;
    }
  }
  return nullptr;
}

bool VtableSlotHook::Install(void* object) {
  void** vtable = VtableOf(object);
  EnterCriticalSection(InstallLock());

  if (Original(object) != nullptr) {
    LeaveCriticalSection(InstallLock());
    return true;  // this class is already hooked
  }
  void* previous = vtable[slot_];
  bool ok = count_ < kMaxVtables && previous != replacement_ && WritePointer(&vtable[slot_], replacement_);
  if (ok) {
    entries_[count_].vtable = vtable;
    entries_[count_].original = previous;
    MemoryBarrier();  // the entry is complete before Original() can see it
    count_ = count_ + 1;
  }
  LeaveCriticalSection(InstallLock());

  if (ok) {
    char module[MAX_PATH];
    ModuleNameOf(previous, module, sizeof(module));
    logfile::Write("Hooked %s (implemented in %s)", name_, module);
  } else {
    logfile::Write("Could not hook %s", name_);
  }
  return ok;
}

void ModuleNameOf(const void* address, char* buffer, size_t bufferSize) {
  HMODULE module = nullptr;
  buffer[0] = '\0';
  const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
  if (GetModuleHandleExA(flags, static_cast<LPCSTR>(address), &module) && module != nullptr) {
    GetModuleFileNameA(module, buffer, static_cast<DWORD>(bufferSize));
  }
  if (buffer[0] == '\0') {
    std::snprintf(buffer, bufferSize, "unknown module");
  }
}

}  // namespace hooks
