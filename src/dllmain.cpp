// BL2-FXAA-DOF-Fix: restores depth of field with FXAA on in Borderlands 2 and Borderlands: The Pre-Sequel.
// What the patch does and why is described in fxaa_patch.h.
//
// How the FXAA shader is reached
// ------------------------------
// 1. The game imports Direct3DCreate9 from d3d9.dll. That one entry of the game's own import table
//    is pointed here, so the game's call passes through this mod and on to whichever d3d9.dll it
//    would have used anyway: Windows' own, DXVK, bl2-bridge's client, ReShade or another wrapper.
//    No d3d9.dll is modified, and Steam's overlay (which hooks inside Windows' d3d9.dll) is unaffected.
// 2. On the IDirect3D9 it returns, the CreateDevice slot of the vtable is redirected.
// 3. On each device created, the CreatePixelShader slot is redirected. Every shader passes through
//    PatchFxaaShader: the known FXAA shader is patched, every other shader is passed on unchanged.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdlib>

#include "fxaa_patch.h"
#include "hooks.h"
#include "log.h"
#include "version.h"

namespace {

// Vtable slots, in the order the methods are declared in d3d9.h. Checked by tests/vtable_slots.cpp.
constexpr size_t kSlotCreateDevice = 16;         // IDirect3D9::CreateDevice
constexpr size_t kSlotCreatePixelShader = 106;   // IDirect3DDevice9::CreatePixelShader

// Upper bound when measuring a shader passed to CreatePixelShader, which has no size argument.
constexpr size_t kMaxShaderTokens = 1u << 20;

// How many times each kind of message is logged, so that a game that recreates its shaders often
// cannot fill the log.
constexpr long kMaxRepeatedLogLines = 8;

using Direct3DCreate9Fn = IDirect3D9*(WINAPI*)(UINT sdkVersion);
using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9* self, UINT adapter, D3DDEVTYPE deviceType,
                                                    HWND focusWindow, DWORD behaviorFlags,
                                                    D3DPRESENT_PARAMETERS* presentationParameters,
                                                    IDirect3DDevice9** device);
using CreatePixelShaderFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9* self, const DWORD* function,
                                                         IDirect3DPixelShader9** shader);

HRESULT STDMETHODCALLTYPE OnCreateDevice(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                         IDirect3DDevice9**);
HRESULT STDMETHODCALLTYPE OnCreatePixelShader(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);

Direct3DCreate9Fn gOriginalDirect3DCreate9 = nullptr;
hooks::VtableSlotHook gCreateDeviceHook(kSlotCreateDevice, reinterpret_cast<void*>(&OnCreateDevice),
                                        "IDirect3D9::CreateDevice");
hooks::VtableSlotHook gCreatePixelShaderHook(kSlotCreatePixelShader, reinterpret_cast<void*>(&OnCreatePixelShader),
                                             "IDirect3DDevice9::CreatePixelShader");
volatile long gPatchedCount = 0;
volatile long gUnrecognizedCount = 0;

IDirect3D9* WINAPI OnDirect3DCreate9(UINT sdkVersion) {
  IDirect3D9* d3d = gOriginalDirect3DCreate9(sdkVersion);
  if (d3d != nullptr) {
    gCreateDeviceHook.Install(d3d);
  }
  return d3d;
}

HRESULT STDMETHODCALLTYPE OnCreateDevice(IDirect3D9* self, UINT adapter, D3DDEVTYPE deviceType, HWND focusWindow,
                                         DWORD behaviorFlags, D3DPRESENT_PARAMETERS* presentationParameters,
                                         IDirect3DDevice9** device) {
  const auto original = reinterpret_cast<CreateDeviceFn>(gCreateDeviceHook.Original(self));
  if (original == nullptr) {
    return D3DERR_INVALIDCALL;  // unreachable: only called through a vtable that was hooked
  }
  const HRESULT result =
      original(self, adapter, deviceType, focusWindow, behaviorFlags, presentationParameters, device);
  if (SUCCEEDED(result) && device != nullptr && *device != nullptr) {
    gCreatePixelShaderHook.Install(*device);
  }
  return result;
}

HRESULT STDMETHODCALLTYPE OnCreatePixelShader(IDirect3DDevice9* self, const DWORD* function,
                                              IDirect3DPixelShader9** shader) {
  const auto original = reinterpret_cast<CreatePixelShaderFn>(gCreatePixelShaderHook.Original(self));
  if (original == nullptr) {
    return D3DERR_INVALIDCALL;  // unreachable: only called through a vtable that was hooked
  }

  const auto* code = reinterpret_cast<const uint32_t*>(function);
  const size_t length = fxaa_fix::MeasurePixelShader(code, kMaxShaderTokens);
  if (length == 0) {
    return original(self, function, shader);  // not a ps_3_0 shader
  }

  uint32_t* patched = static_cast<uint32_t*>(std::malloc((length + fxaa_fix::kMaxAddedTokens) * sizeof(uint32_t)));
  if (patched == nullptr) {
    return original(self, function, shader);
  }
  size_t patchedLength = 0;
  const fxaa_fix::PatchResult patch = fxaa_fix::PatchFxaaShader(code, length, patched, &patchedLength);

  HRESULT result;
  if (patch == fxaa_fix::PatchResult::Patched) {
    result = original(self, reinterpret_cast<const DWORD*>(patched), shader);
    if (SUCCEEDED(result)) {
      if (InterlockedIncrement(&gPatchedCount) <= kMaxRepeatedLogLines) {
        logfile::Write("Patched FXAA pixel shader (%u -> %u tokens)",
                       static_cast<unsigned>(length), static_cast<unsigned>(patchedLength));
      }
    } else {
      logfile::Write("The patched FXAA shader was refused (0x%08lX); using the original",
                     static_cast<unsigned long>(result));
      result = original(self, function, shader);
    }
  } else {
    if (patch == fxaa_fix::PatchResult::Unrecognized &&
        InterlockedIncrement(&gUnrecognizedCount) <= kMaxRepeatedLogLines) {
      logfile::Write("Found an FXAA shader this version does not know; left unchanged");
    }
    result = original(self, function, shader);
  }
  std::free(patched);
  return result;
}

void Start(HMODULE self) {
  logfile::Open(self);
  hooks::Initialize();

  char exe[MAX_PATH];
  GetModuleFileNameA(nullptr, exe, MAX_PATH);
  logfile::Write("BL2-FXAA-DOF-Fix %s loaded in %s", BL2_FXAA_DOF_FIX_VERSION_STRING, exe);

  void* original = nullptr;
  if (!hooks::HookImport(GetModuleHandleA(nullptr), "d3d9.dll", "Direct3DCreate9",
                         reinterpret_cast<void*>(&OnDirect3DCreate9), &original)) {
    logfile::Write("The game does not import d3d9.dll!Direct3DCreate9, or it could not be hooked; nothing to do");
    return;
  }
  gOriginalDirect3DCreate9 = reinterpret_cast<Direct3DCreate9Fn>(original);

  char module[MAX_PATH];
  hooks::ModuleNameOf(original, module, sizeof(module));
  logfile::Write("Hooked the game's import of Direct3DCreate9 (resolves to %s)", module);
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
    Start(instance);
  }
  return TRUE;
}
