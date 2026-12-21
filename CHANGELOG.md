# Changelog

## 1.0.0

First release.

- Restores depth of field with FXAA on in Borderlands 2 and Borderlands: The Pre-Sequel. On pixels
  FXAA smooths, the FXAA shader keeps the depth of the nearest of the pixel and its four neighbours
  in alpha, instead of writing luma there.
- Works with Windows' Direct3D 9, DXVK, ReShade and bl2-bridge, with or without any of them.
- Writes `BL2-FXAA-DOF-Fix.log` next to the `.asi`.
