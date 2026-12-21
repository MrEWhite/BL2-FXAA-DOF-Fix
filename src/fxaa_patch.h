// Patch for the FXAA pixel shader of Borderlands 2 and Borderlands: The Pre-Sequel.
//
// The problem
// -----------
// Unreal Engine 3 stores scene depth in the alpha channel of the scene colour buffer, and the depth
// of field reads it from there. In these games FXAA runs before the depth of field. The FXAA shader
// shipped since the 2019 update ends in one of two ways:
//
//     No edge found:   mov_pp oC0, r0          r0 is the pixel as read, so alpha (depth) is kept.
//     Edge smoothed:   mov_pp oC0.xyz, r0      r0 is the colour read at the smoothed position.
//                      mov_pp oC0.w, r1.x      r1.x is the pixel's luma, which replaces its depth.
//
// On every pixel FXAA smooths, the depth of field then reads luma (a value from 0 to 1) as depth,
// treats the pixel as close to the camera and leaves it sharp.
//
// The fix
// -------
// On smoothed pixels, alpha gets the depth of the nearest of the pixel and its four neighbours
// (left, right, up, down) instead of luma:
//
//   - Inside a surface, the neighbours have the pixel's own depth, so the depth of field blurs it
//     exactly as with FXAA off.
//   - On a silhouette, FXAA blends the foreground colour into the background pixels next to it.
//     Those pixels take the foreground's depth, so the depth of field treats them like the edge
//     they now belong to and FXAA's smoothing stays. With the pixel's own depth instead, the depth
//     of field would replace them with blurred background and the edge would look as with FXAA off.
//
// Pixels FXAA does not smooth are untouched, and the colour FXAA writes is the same as before.
//
// The replacement for "mov_pp oC0.w, r1.x" reads the five depths with the shader's own first read
// (the pixel's position) and its own one-pixel offset (QualityParamsB.zw), decodes them the way
// the depth of field does, keeps the alpha of the nearest, and writes it. It uses three temporary
// registers and one constant register the shader does not use.
//
// Because the inserted code relies on what this particular shader keeps in which register, only
// the FXAA shader that ships with both games (identified by a hash of its bytecode) is patched.
// Any other shader, including a future version of this one, is left alone.

#pragma once

#include <cstddef>
#include <cstdint>

namespace fxaa_fix {

enum class PatchResult {
  NotFxaa,       // Some other shader, or one this patch already changed. Use it unchanged.
  Patched,       // The FXAA shader, patched.
  Unrecognized,  // An FXAA shader, but not the known one. Use it unchanged.
};

// The patched shader is at most this many tokens longer than the original.
constexpr size_t kMaxAddedTokens = 256;

// Returns the length of a ps_3_0 shader in 32-bit tokens, end token included, or 0 if the code is
// not a ps_3_0 shader or no end token is found within maxTokens.
size_t MeasurePixelShader(const uint32_t* code, size_t maxTokens);

// Checks whether code (length tokens, as returned by MeasurePixelShader) is the FXAA shader and,
// if it is, writes the patched shader to patched, which must hold length + kMaxAddedTokens
// tokens. On PatchResult::Patched, *patchedLength is the patched shader's length in tokens.
PatchResult PatchFxaaShader(const uint32_t* code, size_t length, uint32_t* patched, size_t* patchedLength);

}  // namespace fxaa_fix
