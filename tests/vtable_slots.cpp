// Compile-time check that the vtable slots in src/dllmain.cpp match d3d9.h. Builds only on Windows
// compilers (or MinGW); if it compiles, the slots are right.

#define CINTERFACE
#include <windows.h>
#include <d3d9.h>

#include <cstddef>

static_assert(offsetof(IDirect3D9Vtbl, CreateDevice) / sizeof(void*) == 16, "IDirect3D9::CreateDevice slot");
static_assert(offsetof(IDirect3DDevice9Vtbl, CreatePixelShader) / sizeof(void*) == 106,
              "IDirect3DDevice9::CreatePixelShader slot");

int main() { return 0; }
