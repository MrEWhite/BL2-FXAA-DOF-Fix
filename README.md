# BL2 FXAA DOF Fix

**Fixes FXAA breaking depth of field in Borderlands 2 and The Pre-Sequel.**

**AI disclosure:** this mod (code and documentation) was written with Claude, an AI model made by
Anthropic, and tested in the game by the author.

Since the first 2019 update (The one that added the UHD texture pack), turning
FXAA on breaks the depth of field: every pixel FXAA smooths skips the blur. The outlines of distant
objects come back hard, and detailed distant surfaces turn sharp, while their surroundings stay
blurred. With FXAA off the depth of field looks right, but edges are no longer smoothed.

This mod fixes only that. FXAA smooths the same edges, the depth of field blurs what it should, and
the colours, outlines and everything else look as the game draws them.

## Requirements

- An ASI loader in `Binaries\Win32`, for example [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)
  installed as `dinput8.dll`.
- Works with Windows' own Direct3D 9, DXVK, ReShade and
  [bl2-bridge](https://github.com/MrEWhite/bl2-bridge), with or without any of them. It does not
  replace or modify any `d3d9.dll`.

## Install

Copy `BL2-FXAA-DOF-Fix.asi` to wherever your ASI loader looks for plugins: usually `Binaries\Win32` (next
to `Borderlands2.exe` or `BorderlandsPreSequel.exe`), or its `scripts` or `plugins` folder.

To uninstall, delete `BL2-FXAA-DOF-Fix.asi` and `BL2-FXAA-DOF-Fix.log`.

## Checking that it works

`BL2-FXAA-DOF-Fix.log` is written next to the `.asi` on every launch. A working start looks like this:

```
BL2-FXAA-DOF-Fix 1.0.0 loaded in ...\Binaries\Win32\Borderlands2.exe
Hooked the game's import of Direct3DCreate9 (resolves to ...\d3d9.dll)
Hooked IDirect3D9::CreateDevice (implemented in ...)
Hooked IDirect3DDevice9::CreatePixelShader (implemented in ...)
Patched FXAA pixel shader (1698 -> 1889 tokens)
```

The module names show which Direct3D 9 implementation is in use. With Steam's overlay running,
`CreateDevice` shows `gameoverlayrenderer.dll`, which has hooked it first; the mod calls through it.

If a future game update changes the FXAA shader, the mod logs `Found an FXAA shader this version
does not know; left unchanged` and the game behaves exactly as without the mod.

## What causes it

Unreal Engine 3 stores scene depth in the alpha channel of the scene colour buffer, and the depth of
field reads it from there. In these games FXAA runs before the depth of field. On every pixel it
smooths, the FXAA shader that shipped with the 2019 update writes the pixel's brightness (luma) to
alpha instead of keeping its depth. The depth of field then reads that value as a distance close to
the camera and leaves the pixel sharp. Pixels FXAA leaves alone keep their depth, which is why only
edges and detailed textures are affected.

The FXAA shader from before the update also wrote a non-depth value there, but FXAA ran after the
depth of field then, so it did no harm.

## What the mod changes

One instruction of the FXAA shader, when the game creates it. On pixels FXAA smooths, alpha gets the
depth of the nearest of the pixel and its four neighbours, instead of luma:

- Inside a surface the neighbours are at the same depth, so the depth of field blurs the pixel as
  it does with FXAA off.
- On a silhouette, FXAA blends the foreground colour into the background pixels next to it. Those
  pixels take the foreground's depth, so FXAA's smoothing survives the depth of field. (With each
  pixel's own depth, the depth of field would replace them with blurred background and the edge
  would look as with FXAA off.)

The colour FXAA writes is unchanged, pixels FXAA does not smooth are unchanged, and no other shader
is touched. Only the FXAA shader that ships with both games is patched, recognised by a hash of
its bytecode.

## How it hooks

- It replaces the game executable's own import of `d3d9.dll!Direct3DCreate9`, so the game's call
  passes through the mod and on to whichever `d3d9.dll` the game would have used anyway. No code in
  any DLL is modified, and Steam's overlay, which hooks inside Windows' `d3d9.dll`, is unaffected.
- On the returned objects it redirects `IDirect3D9::CreateDevice`, then
  `IDirect3DDevice9::CreatePixelShader`. Every shader except FXAA passes through unchanged.

## Building

CMake 3.15 or later, and either Visual Studio 2022 or MinGW-w64. The game is 32-bit, so the build
must be too.

Visual Studio:

```
cmake -B build -A Win32
cmake --build build --config Release
```

MinGW-w64 from Linux:

```
cmake -B build -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The output is `build/BL2-FXAA-DOF-Fix.asi` (`build/Release/BL2-FXAA-DOF-Fix.asi` with Visual Studio).

MinGW builds are reproducible: the same source and compiler give a byte-identical `.asi`.

### Automated builds

GitHub Actions builds every push to `main`, every pull request and every `v*` tag (workflow
`.github/workflows/build.yml`). The **MinGW** job produces the package (the `.asi` with this README,
the changelog and the licence) as a downloadable artifact on the run's page. The **Visual Studio**
job only checks that the Visual Studio build still compiles. Builds can also be started by hand
from the Actions tab (Run workflow).

## Tests

`shader_cache_test` runs the patch over every shader in a game's shader cache and checks that
exactly the FXAA shader is patched, and that a patched shader is not patched again. It builds on
any platform:

```
shader_cache_test "<game>\WillowGame\CookedPCConsole\GlobalShaderCache-PC-D3D-SM3.bin"
```

`vtable_slots` is a compile-time check of the Direct3D 9 method slots the mod hooks.

## Source layout

| File | Contents |
|---|---|
| `src/dllmain.cpp` | Entry point and the three hooks |
| `src/fxaa_patch.h`, `.cpp` | Recognising and patching the FXAA shader |
| `src/hooks.h`, `.cpp` | Import-table and vtable hooking helpers |
| `src/log.h`, `.cpp` | The log file |
| `src/version.h`, `version.rc` | Version number and file properties |
| `tests/` | The two tests above |

## Licence

GPL-3.0. See `LICENSE`.
