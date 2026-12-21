// Two small hooking helpers. Neither modifies any code: both replace one function pointer.

#pragma once

#include <cstddef>

namespace hooks {

// Call once before using anything else here (from DllMain).
void Initialize();

// Replaces a module's import of dllName!functionName with replacement and stores the previous
// address in *original. Only that module's calls are redirected. Returns false if the module does
// not import the function by name.
bool HookImport(void* module, const char* dllName, const char* functionName, void* replacement, void** original);

// Redirects one slot of a COM object's vtable to a replacement function, and remembers the
// function that was there, per vtable. Objects of the same class share a vtable, so the hook
// covers every object of that class.
class VtableSlotHook {
 public:
  VtableSlotHook(size_t slot, void* replacement, const char* name);

  // Hooks the slot in the vtable of object (a COM interface pointer). Safe to call more than once
  // for the same class. Returns false if the slot could not be written.
  bool Install(void* object);

  // The function that was in the slot before, for the vtable of object, or nullptr.
  void* Original(void* object) const;

 private:
  static constexpr int kMaxVtables = 8;

  struct Entry {
    void** vtable;
    void* original;
  };

  size_t slot_;
  void* replacement_;
  const char* name_;
  Entry entries_[kMaxVtables] = {};
  volatile long count_ = 0;
};

// Name of the module that contains address (full path), for the log.
void ModuleNameOf(const void* address, char* buffer, size_t bufferSize);

}  // namespace hooks
