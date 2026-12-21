// Runs the FXAA patch over every pixel shader in a game's shader cache and reports the result.
//
//   shader_cache_test <GlobalShaderCache-PC-D3D-SM3.bin> [patched_fxaa.bin]
//
// The cache is in <game>\WillowGame\CookedPCConsole\. Expected for the current game files of
// Borderlands 2 and The Pre-Sequel: exactly one shader patched (FXAA), none unrecognised, and the
// patched shader left alone when passed in again. Caches from before the 2019 update hold a
// different FXAA shader, which is reported as unrecognised and left alone. The optional
// second argument writes the patched FXAA shader's bytecode to a file, for inspection with a
// disassembler. Exit code 0 on success.
//
// This program does not depend on Windows; it builds on any platform.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../src/fxaa_patch.h"

namespace {

bool ReadFile(const char* path, std::vector<uint8_t>& data) {
  FILE* file = std::fopen(path, "rb");
  if (file == nullptr) {
    return false;
  }
  std::fseek(file, 0, SEEK_END);
  const long size = std::ftell(file);
  std::fseek(file, 0, SEEK_SET);
  data.resize(size > 0 ? static_cast<size_t>(size) : 0);
  const bool ok = std::fread(data.data(), 1, data.size(), file) == data.size();
  std::fclose(file);
  return ok;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <GlobalShaderCache-PC-D3D-SM3.bin> [patched_fxaa.bin]\n", argv[0]);
    return 2;
  }
  std::vector<uint8_t> cache;
  if (!ReadFile(argv[1], cache)) {
    std::fprintf(stderr, "cannot read %s\n", argv[1]);
    return 2;
  }

  // Shaders are stored whole in the cache. Look for the ps_3_0 version token at every byte offset
  // (entries are not 4-byte aligned) and measure from there.
  int shaders = 0, patchedCount = 0, unrecognized = 0, repatched = 0;
  std::vector<uint32_t> fxaa;
  const uint8_t versionBytes[4] = {0x00, 0x03, 0xFF, 0xFF};
  for (size_t offset = 0; offset + 8 <= cache.size(); ++offset) {
    if (std::memcmp(&cache[offset], versionBytes, 4) != 0) {
      continue;
    }
    const size_t maxTokens = (cache.size() - offset) / 4;
    std::vector<uint32_t> code(maxTokens);
    std::memcpy(code.data(), &cache[offset], maxTokens * 4);
    const size_t length = fxaa_fix::MeasurePixelShader(code.data(), maxTokens);
    if (length == 0) {
      continue;
    }
    ++shaders;
    std::vector<uint32_t> patched(length + fxaa_fix::kMaxAddedTokens);
    size_t patchedLength = 0;
    switch (fxaa_fix::PatchFxaaShader(code.data(), length, patched.data(), &patchedLength)) {
      case fxaa_fix::PatchResult::NotFxaa:
        break;
      case fxaa_fix::PatchResult::Unrecognized:
        ++unrecognized;
        std::printf("unrecognised FXAA-like shader at offset 0x%zx\n", offset);
        break;
      case fxaa_fix::PatchResult::Patched: {
        ++patchedCount;
        patched.resize(patchedLength);
        std::printf("patched FXAA shader at offset 0x%zx: %zu -> %zu tokens\n", offset, length, patchedLength);
        std::vector<uint32_t> again(patchedLength + fxaa_fix::kMaxAddedTokens);
        size_t againLength = 0;
        if (fxaa_fix::PatchFxaaShader(patched.data(), patchedLength, again.data(), &againLength) !=
            fxaa_fix::PatchResult::NotFxaa) {
          ++repatched;
          std::printf("  ERROR: the patched shader was patched again\n");
        }
        fxaa = patched;
        break;
      }
    }
    offset += length * 4 - 1;
  }

  std::printf("%d pixel shaders, %d patched, %d unrecognised\n", shaders, patchedCount, unrecognized);
  if (argc >= 3 && !fxaa.empty()) {
    FILE* out = std::fopen(argv[2], "wb");
    if (out != nullptr) {
      std::fwrite(fxaa.data(), 4, fxaa.size(), out);
      std::fclose(out);
    }
  }
  const bool ok = patchedCount == 1 && unrecognized == 0 && repatched == 0;
  std::printf("%s\n", ok ? "OK" : "FAILED");
  return ok ? 0 : 1;
}
