#include "fxaa_patch.h"

#include <cstring>

namespace fxaa_fix {
namespace {

// ---------------------------------------------------------------------------------------------
// Direct3D 9 shader bytecode
//
// A shader is a list of 32-bit tokens: a version token, then instructions, then an end token.
// Each instruction is an opcode token followed by its operand tokens. Comments (one of which holds
// the constant table) are skipped the same way, with their length in a different field.
// Reference: "Shader Code Format" in the Direct3D 9 documentation, and d3d9types.h.
// ---------------------------------------------------------------------------------------------

constexpr uint32_t kPixelShader30Version = 0xFFFF0300;
constexpr uint32_t kEndToken = 0x0000FFFF;
constexpr uint32_t kCommentOpcode = 0xFFFE;
constexpr uint32_t kConstantTableTag = 0x42415443;  // "CTAB"

constexpr uint32_t kOpMov = 1;
constexpr uint32_t kOpAdd = 2;
constexpr uint32_t kOpMul = 5;
constexpr uint32_t kOpRcp = 6;
constexpr uint32_t kOpRsq = 7;
constexpr uint32_t kOpDcl = 31;
constexpr uint32_t kOpDefB = 47;
constexpr uint32_t kOpDefI = 48;
constexpr uint32_t kOpDef = 81;
constexpr uint32_t kOpCmp = 88;
constexpr uint32_t kOpTexldl = 95;

constexpr uint32_t kRegisterTemp = 0;
constexpr uint32_t kRegisterConst = 2;
constexpr uint32_t kRegisterColorOut = 8;
constexpr uint32_t kRegisterSampler = 10;

constexpr uint16_t kRegisterSetFloat = 2;
constexpr uint16_t kRegisterSetSampler = 3;

constexpr uint32_t kMaxTempRegisters = 32;     // ps_3_0: r0..r31
constexpr uint32_t kMaxFloatConstants = 224;   // ps_3_0: c0..c223

constexpr uint32_t kMaskX = 0x1, kMaskY = 0x2, kMaskZ = 0x4, kMaskW = 0x8;
constexpr uint32_t kMaskXY = kMaskX | kMaskY;
constexpr uint32_t kMaskZW = kMaskZ | kMaskW;
constexpr uint32_t kMaskAll = 0xF;

constexpr uint32_t kSourceNegate = 1;
constexpr uint32_t kSourceAbsolute = 11;

// Swizzles: two bits per component, x = 0 ... w = 3, first component in the low bits.
constexpr uint32_t Swizzle(uint32_t x, uint32_t y, uint32_t z, uint32_t w) { return x | (y << 2) | (z << 4) | (w << 6); }
constexpr uint32_t kSwizzleXYZW = Swizzle(0, 1, 2, 3);
constexpr uint32_t kSwizzleXXXX = Swizzle(0, 0, 0, 0);
constexpr uint32_t kSwizzleYYYY = Swizzle(1, 1, 1, 1);
constexpr uint32_t kSwizzleZZZZ = Swizzle(2, 2, 2, 2);
constexpr uint32_t kSwizzleWWWW = Swizzle(3, 3, 3, 3);
constexpr uint32_t kSwizzleXYXY = Swizzle(0, 1, 0, 1);

// --- reading tokens ---

uint32_t OpcodeOf(uint32_t token) { return token & 0xFFFF; }
uint32_t OperandCountOf(uint32_t token) { return (token >> 24) & 0xF; }
uint32_t CommentLengthOf(uint32_t token) { return (token >> 16) & 0x7FFF; }
bool IsPredicated(uint32_t token) { return (token & (1u << 28)) != 0; }

uint32_t RegisterTypeOf(uint32_t operand) { return ((operand >> 28) & 0x7) | ((operand >> 8) & 0x18); }
uint32_t RegisterNumberOf(uint32_t operand) { return operand & 0x7FF; }
uint32_t WriteMaskOf(uint32_t operand) { return (operand >> 16) & 0xF; }
uint32_t ResultModifierOf(uint32_t operand) { return (operand >> 20) & 0xF; }
bool UsesRelativeAddressing(uint32_t operand) { return (operand & (1u << 13)) != 0; }
uint32_t WithRegisterNumber(uint32_t operand, uint32_t number) { return (operand & ~0x7FFu) | number; }

bool IsDeclaration(uint32_t opcode) {
  return opcode == kOpDcl || opcode == kOpDef || opcode == kOpDefI || opcode == kOpDefB;
}

// --- writing tokens ---

uint32_t InstructionToken(uint32_t opcode, uint32_t operandCount) { return opcode | (operandCount << 24); }

uint32_t RegisterBits(uint32_t type, uint32_t number) {
  return 0x80000000u | ((type & 0x7) << 28) | ((type & 0x18) << 8) | number;
}

uint32_t Destination(uint32_t type, uint32_t number, uint32_t mask) { return RegisterBits(type, number) | (mask << 16); }

uint32_t Source(uint32_t type, uint32_t number, uint32_t swizzle, uint32_t modifier = 0) {
  return RegisterBits(type, number) | (swizzle << 16) | (modifier << 24);
}

uint32_t FloatBits(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

// ---------------------------------------------------------------------------------------------
// Walking the shader
// ---------------------------------------------------------------------------------------------

struct Instruction {
  size_t position = 0;  // index of the opcode token
  uint32_t opcode = 0;
  uint32_t operandCount = 0;
  const uint32_t* operands = nullptr;  // operandCount tokens
  bool valid = false;
};

// Calls visit(instruction) for every instruction, comments skipped. Returns false if an
// instruction or comment runs past the end of the shader.
template <typename Visitor>
bool ForEachInstruction(const uint32_t* code, size_t length, Visitor visit) {
  size_t i = 1;  // skip the version token
  while (i < length && code[i] != kEndToken) {
    const uint32_t token = code[i];
    const bool isComment = OpcodeOf(token) == kCommentOpcode;
    const uint32_t count = isComment ? CommentLengthOf(token) : OperandCountOf(token);
    if (i + 1 + count > length) {
      return false;
    }
    if (!isComment) {
      Instruction in;
      in.position = i;
      in.opcode = OpcodeOf(token);
      in.operandCount = count;
      in.operands = code + i + 1;
      in.valid = true;
      visit(in);
    }
    i += 1 + count;
  }
  return true;
}

// Calls visit(name, nameLength, registerSet, registerIndex, registerCount) for each entry of the
// shader's constant table (a comment starting with "CTAB"). Returns false if there is none or it
// is damaged.
template <typename Visitor>
bool ForEachConstant(const uint32_t* code, size_t length, Visitor visit) {
  size_t i = 1;
  while (i < length && code[i] != kEndToken) {
    const uint32_t token = code[i];
    if (OpcodeOf(token) != kCommentOpcode) {
      i += 1 + OperandCountOf(token);
      continue;
    }
    const uint32_t commentLength = CommentLengthOf(token);
    if (i + 1 + commentLength > length) {
      return false;
    }
    if (commentLength >= 8 && code[i + 1] == kConstantTableTag) {
      // Layout: a D3DXSHADER_CONSTANTTABLE header, then D3DXSHADER_CONSTANTINFO entries (20 bytes
      // each). All offsets are relative to the start of the header, right after the tag.
      const uint8_t* table = reinterpret_cast<const uint8_t*>(code + i + 2);
      const size_t tableSize = (commentLength - 1) * sizeof(uint32_t);
      const size_t entrySize = 20;
      uint32_t header[7];  // Size, Creator, Version, Constants, ConstantInfo, Flags, Target
      std::memcpy(header, table, sizeof(header));
      const uint32_t count = header[3];
      const uint32_t entriesOffset = header[4];
      if (entriesOffset > tableSize || count > (tableSize - entriesOffset) / entrySize) {
        return false;
      }
      for (uint32_t k = 0; k < count; ++k) {
        const uint8_t* entry = table + entriesOffset + k * entrySize;
        uint32_t nameOffset;
        uint16_t registerSet, registerIndex, registerCount;
        std::memcpy(&nameOffset, entry, 4);
        std::memcpy(&registerSet, entry + 4, 2);
        std::memcpy(&registerIndex, entry + 6, 2);
        std::memcpy(&registerCount, entry + 8, 2);
        if (nameOffset >= tableSize) {
          return false;
        }
        const char* name = reinterpret_cast<const char*>(table + nameOffset);
        const size_t nameLength = strnlen(name, tableSize - nameOffset);
        if (nameOffset + nameLength == tableSize) {
          return false;  // name not terminated
        }
        visit(name, nameLength, registerSet, registerIndex, registerCount);
      }
      return true;
    }
    i += 1 + commentLength;
  }
  return false;
}

bool NameIs(const char* name, size_t length, const char* expected) {
  return length == std::strlen(expected) && std::memcmp(name, expected, length) == 0;
}

// ---------------------------------------------------------------------------------------------
// Recognising the FXAA shader
// ---------------------------------------------------------------------------------------------

// FNV-1a over the shader's bytes. Identifies the exact shader the inserted code was written for.
uint64_t HashTokens(const uint32_t* code, size_t length) {
  uint64_t hash = 0xCBF29CE484222325ull;
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(code);
  for (size_t i = 0; i < length * sizeof(uint32_t); ++i) {
    hash = (hash ^ bytes[i]) * 0x100000001B3ull;
  }
  return hash;
}

// FFXAAPixelShader from GlobalShaderCache-PC-D3D-SM3.bin, the same in Borderlands 2 (since the
// 2019 update) and in Borderlands: The Pre-Sequel. 1698 tokens.
constexpr uint64_t kKnownFxaaShaderHash = 0xE83B6FD87B977628ull;

// Written into the w component of the constant this patch adds (unused by the code), so that a
// shader patched once is recognised and not patched again.
constexpr uint32_t kPatchMarker = 0x44465846;  // "FXFD"

struct FxaaConstants {
  int sceneColorSampler = -1;   // s register of SceneColorTexture
  int qualityParamsB = -1;      // c register of QualityParamsB; .zw is the size of one pixel
  uint32_t floatRegistersEnd = 0;  // one past the highest float constant register the table uses
};

// The FXAA shader's constants are exactly QualityParamsA, QualityParamsB and SceneColorTexture.
bool ReadFxaaConstants(const uint32_t* code, size_t length, FxaaConstants& fxaa) {
  int constants = 0;
  bool hasQualityA = false;
  const bool hasTable = ForEachConstant(code, length, [&](const char* name, size_t nameLength, uint16_t set,
                                                          uint16_t index, uint16_t count) {
    ++constants;
    if (set == kRegisterSetFloat && index + count > fxaa.floatRegistersEnd) {
      fxaa.floatRegistersEnd = index + count;
    }
    if (NameIs(name, nameLength, "QualityParamsA")) {
      hasQualityA = true;
    } else if (NameIs(name, nameLength, "QualityParamsB") && set == kRegisterSetFloat) {
      fxaa.qualityParamsB = index;
    } else if (NameIs(name, nameLength, "SceneColorTexture") && set == kRegisterSetSampler) {
      fxaa.sceneColorSampler = index;
    }
  });
  return hasTable && constants == 3 && hasQualityA && fxaa.qualityParamsB >= 0 && fxaa.sceneColorSampler >= 0;
}

// "mov oC0.w, rX.?": writes only alpha to the colour output, from a temp register.
bool IsAlphaOnlyColorWrite(const Instruction& in) {
  return in.opcode == kOpMov && in.operandCount == 2 && RegisterTypeOf(in.operands[0]) == kRegisterColorOut &&
         RegisterNumberOf(in.operands[0]) == 0 && WriteMaskOf(in.operands[0]) == kMaskW &&
         RegisterTypeOf(in.operands[1]) == kRegisterTemp && !UsesRelativeAddressing(in.operands[1]);
}

// "texldl rC, rC, s<sampler>", writing all of rC.
bool IsWholeRegisterRead(const Instruction& in, int sampler) {
  return in.opcode == kOpTexldl && in.operandCount == 3 && RegisterTypeOf(in.operands[0]) == kRegisterTemp &&
         WriteMaskOf(in.operands[0]) == kMaskAll && RegisterTypeOf(in.operands[1]) == kRegisterTemp &&
         RegisterNumberOf(in.operands[1]) == RegisterNumberOf(in.operands[0]) &&
         !UsesRelativeAddressing(in.operands[1]) && RegisterTypeOf(in.operands[2]) == kRegisterSampler &&
         static_cast<int>(RegisterNumberOf(in.operands[2])) == sampler;
}

// The instruction before the first read: writes the pixel's position, (u, v, 0, 0), into all of rC
// from inputs and constants only, so it gives the same value wherever it is repeated.
bool IsPositionSetup(const Instruction& in, uint32_t coordinateRegister, const uint32_t* code) {
  if (in.operandCount < 2 || in.operandCount > 3 || IsPredicated(code[in.position])) {
    return false;
  }
  const uint32_t destination = in.operands[0];
  if (RegisterTypeOf(destination) != kRegisterTemp || RegisterNumberOf(destination) != coordinateRegister ||
      WriteMaskOf(destination) != kMaskAll || ResultModifierOf(destination) != 0) {
    return false;
  }
  for (uint32_t k = 1; k < in.operandCount; ++k) {
    if (RegisterTypeOf(in.operands[k]) == kRegisterTemp || UsesRelativeAddressing(in.operands[k])) {
      return false;
    }
  }
  return true;
}

// Everything the patch needs to know about the shader.
struct FxaaLayout {
  Instruction positionSetup;  // the instruction before the first texldl
  Instruction firstRead;      // the first texldl: reads the pixel at its own position
  Instruction alphaWrite;     // mov oC0.w, <temp>: writes luma on smoothed pixels
  size_t afterLastDef = 0;    // where a new def instruction can go
  int alphaWrites = 0;
  uint32_t highestTempRegister = 0;
  uint32_t floatRegistersEnd = 0;  // one past the highest float constant register used
  bool alreadyPatched = false;
};

bool ReadLayout(const uint32_t* code, size_t length, FxaaLayout& layout) {
  Instruction previous;
  return ForEachInstruction(code, length, [&](const Instruction& in) {
    if (in.opcode == kOpDef) {
      layout.afterLastDef = in.position + 1 + in.operandCount;
      if (in.operandCount == 5 && in.operands[4] == kPatchMarker) {
        layout.alreadyPatched = true;
      }
    }
    // Registers used: every operand of an instruction; only the register a def/defi/defb defines
    // (the rest are values); none for dcl (its first operand is a usage token, not a register).
    const uint32_t registerOperands =
        in.opcode == kOpDcl ? 0 : (in.opcode == kOpDef || in.opcode == kOpDefI || in.opcode == kOpDefB) ? 1
                                                                                                         : in.operandCount;
    for (uint32_t k = 0; k < registerOperands; ++k) {
      const uint32_t type = RegisterTypeOf(in.operands[k]);
      const uint32_t number = RegisterNumberOf(in.operands[k]);
      if (type == kRegisterTemp && !IsDeclaration(in.opcode) && number > layout.highestTempRegister) {
        layout.highestTempRegister = number;
      }
      if (type == kRegisterConst && number + 1 > layout.floatRegistersEnd) {
        layout.floatRegistersEnd = number + 1;
      }
    }
    if (IsDeclaration(in.opcode)) {
      return;
    }
    if (in.opcode == kOpTexldl && !layout.firstRead.valid) {
      layout.firstRead = in;
      layout.positionSetup = previous;
    }
    if (IsAlphaOnlyColorWrite(in)) {
      layout.alphaWrite = in;
      ++layout.alphaWrites;
    }
    previous = in;
  });
}

// ---------------------------------------------------------------------------------------------
// The code inserted in place of "mov_pp oC0.w, r1.x"
// ---------------------------------------------------------------------------------------------

class Writer {
 public:
  explicit Writer(uint32_t* out) : out_(out) {}

  void Copy(const uint32_t* tokens, size_t count) {
    std::memcpy(out_, tokens, count * sizeof(uint32_t));
    out_ += count;
  }
  void Token(uint32_t token) { *out_++ = token; }
  void Op(uint32_t opcode, uint32_t a, uint32_t b) { Token(InstructionToken(opcode, 2)); Token(a); Token(b); }
  void Op(uint32_t opcode, uint32_t a, uint32_t b, uint32_t c) {
    Token(InstructionToken(opcode, 3)); Token(a); Token(b); Token(c);
  }
  void Op(uint32_t opcode, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    Token(InstructionToken(opcode, 4)); Token(a); Token(b); Token(c); Token(d);
  }
  uint32_t* position() const { return out_; }

 private:
  uint32_t* out_;
};

// Registers and constants the inserted code uses.
struct Registers {
  uint32_t coordinate;  // temp: position to read; also a scratch value
  uint32_t best;        // temp: .x = depth of the nearest pixel so far, .y = its alpha
  uint32_t candidate;   // temp: .x = depth of the pixel just read, .y = its alpha
  uint32_t decode;      // new constant: (8192, 32, 0, marker)
  uint32_t pixelSize;   // QualityParamsB: .z = 1 / width, .w = 1 / height
};

// candidate = the pixel at the shader's own position, offset by (dx, dy) pixels (-1, 0 or 1),
// decoded: candidate.x = depth, candidate.y = alpha (the encoded depth).
void ReadDepth(Writer& w, const FxaaLayout& layout, const Registers& r, int dx, int dy, const uint32_t* code) {
  const Instruction& setup = layout.positionSetup;
  const Instruction& read = layout.firstRead;

  // coordinate = (u, v, 0, 0): the setup instruction of the shader's first read, writing elsewhere
  w.Token(code[setup.position]);
  w.Token(WithRegisterNumber(setup.operands[0], r.coordinate));
  w.Copy(setup.operands + 1, setup.operandCount - 1);

  // coordinate.x += dx / width, or coordinate.y += dy / height
  if (dx != 0) {
    w.Op(kOpAdd, Destination(kRegisterTemp, r.coordinate, kMaskX), Source(kRegisterTemp, r.coordinate, kSwizzleXXXX),
         Source(kRegisterConst, r.pixelSize, kSwizzleZZZZ, dx < 0 ? kSourceNegate : 0));
  } else if (dy != 0) {
    w.Op(kOpAdd, Destination(kRegisterTemp, r.coordinate, kMaskY), Source(kRegisterTemp, r.coordinate, kSwizzleYYYY),
         Source(kRegisterConst, r.pixelSize, kSwizzleWWWW, dy < 0 ? kSourceNegate : 0));
  }

  // candidate = SceneColorTexture at coordinate (same opcode token and sampler as the first read)
  w.Token(code[read.position]);
  w.Token(Destination(kRegisterTemp, r.candidate, kMaskAll));
  w.Token(Source(kRegisterTemp, r.coordinate, kSwizzleXYZW));
  w.Token(read.operands[2]);

  // Decode the depth in alpha, the way the depth of field does:
  //   alpha > 0:  depth = 8192 * sqrt(alpha)
  //   alpha <= 0: depth = 32 * sqrt(-alpha)
  const uint32_t c = r.candidate;
  w.Op(kOpMov, Destination(kRegisterTemp, c, kMaskY), Source(kRegisterTemp, c, kSwizzleWWWW));          // y = alpha
  w.Op(kOpRsq, Destination(kRegisterTemp, c, kMaskZ), Source(kRegisterTemp, c, kSwizzleWWWW, kSourceAbsolute));
  w.Op(kOpRcp, Destination(kRegisterTemp, c, kMaskZ), Source(kRegisterTemp, c, kSwizzleZZZZ));          // z = sqrt|alpha|
  w.Op(kOpMul, Destination(kRegisterTemp, c, kMaskZW), Source(kRegisterTemp, c, kSwizzleZZZZ),
       Source(kRegisterConst, r.decode, kSwizzleXYXY));                                                  // z = 8192 s, w = 32 s
  w.Op(kOpCmp, Destination(kRegisterTemp, c, kMaskX), Source(kRegisterTemp, c, kSwizzleYYYY, kSourceNegate),
       Source(kRegisterTemp, c, kSwizzleWWWW), Source(kRegisterTemp, c, kSwizzleZZZZ));                  // x = depth
}

// best = candidate if candidate is nearer.
void KeepNearest(Writer& w, const Registers& r) {
  // coordinate.x = candidate depth - best depth
  w.Op(kOpAdd, Destination(kRegisterTemp, r.coordinate, kMaskX), Source(kRegisterTemp, r.candidate, kSwizzleXXXX),
       Source(kRegisterTemp, r.best, kSwizzleXXXX, kSourceNegate));
  // best.xy = (difference >= 0) ? best : candidate
  w.Op(kOpCmp, Destination(kRegisterTemp, r.best, kMaskXY), Source(kRegisterTemp, r.coordinate, kSwizzleXXXX),
       Source(kRegisterTemp, r.best, kSwizzleXYZW), Source(kRegisterTemp, r.candidate, kSwizzleXYZW));
}

}  // namespace

// ---------------------------------------------------------------------------------------------

size_t MeasurePixelShader(const uint32_t* code, size_t maxTokens) {
  if (code == nullptr || maxTokens < 2 || code[0] != kPixelShader30Version) {
    return 0;
  }
  size_t i = 1;
  while (i < maxTokens) {
    const uint32_t token = code[i];
    if (token == kEndToken) {
      return i + 1;
    }
    i += 1 + (OpcodeOf(token) == kCommentOpcode ? CommentLengthOf(token) : OperandCountOf(token));
  }
  return 0;
}

PatchResult PatchFxaaShader(const uint32_t* code, size_t length, uint32_t* patched, size_t* patchedLength) {
  FxaaConstants constants;
  if (length == 0 || !ReadFxaaConstants(code, length, constants)) {
    return PatchResult::NotFxaa;
  }
  FxaaLayout layout;
  if (!ReadLayout(code, length, layout)) {
    return PatchResult::Unrecognized;
  }
  if (layout.alreadyPatched) {
    return PatchResult::NotFxaa;  // patched before, for example by another wrapper passing it on
  }
  if (HashTokens(code, length) != kKnownFxaaShaderHash) {
    return PatchResult::Unrecognized;
  }

  // The known shader has all of these; checked anyway, so a mistake cannot produce a broken shader.
  const uint32_t floatRegistersEnd =
      layout.floatRegistersEnd > constants.floatRegistersEnd ? layout.floatRegistersEnd : constants.floatRegistersEnd;
  if (layout.alphaWrites != 1 || !layout.firstRead.valid || !layout.positionSetup.valid ||
      layout.afterLastDef == 0 || layout.afterLastDef > layout.alphaWrite.position ||
      layout.highestTempRegister + 3 >= kMaxTempRegisters || floatRegistersEnd >= kMaxFloatConstants ||
      !IsWholeRegisterRead(layout.firstRead, constants.sceneColorSampler) ||
      !IsPositionSetup(layout.positionSetup, RegisterNumberOf(layout.firstRead.operands[0]), code)) {
    return PatchResult::Unrecognized;
  }

  Registers r;
  r.coordinate = layout.highestTempRegister + 1;
  r.best = layout.highestTempRegister + 2;
  r.candidate = layout.highestTempRegister + 3;
  r.decode = floatRegistersEnd;
  r.pixelSize = static_cast<uint32_t>(constants.qualityParamsB);

  Writer w(patched);

  // Everything up to the last def, then: def c<decode>, 8192, 32, 0, marker
  w.Copy(code, layout.afterLastDef);
  w.Token(InstructionToken(kOpDef, 5));
  w.Token(Destination(kRegisterConst, r.decode, kMaskAll));
  w.Token(FloatBits(8192.0f));
  w.Token(FloatBits(32.0f));
  w.Token(FloatBits(0.0f));
  w.Token(kPatchMarker);

  // Everything up to the alpha write.
  w.Copy(code + layout.afterLastDef, layout.alphaWrite.position - layout.afterLastDef);

  // best = this pixel; then each neighbour, keeping the nearest.
  ReadDepth(w, layout, r, 0, 0, code);
  w.Op(kOpMov, Destination(kRegisterTemp, r.best, kMaskXY), Source(kRegisterTemp, r.candidate, kSwizzleXYZW));
  const int offsets[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
  for (const auto& offset : offsets) {
    ReadDepth(w, layout, r, offset[0], offset[1], code);
    KeepNearest(w, r);
  }

  // mov oC0.w, best.y  (the original opcode token and destination, so modifiers such as _pp stay)
  w.Token(code[layout.alphaWrite.position]);
  w.Token(layout.alphaWrite.operands[0]);
  w.Token(Source(kRegisterTemp, r.best, kSwizzleYYYY));

  // Everything after the alpha write.
  const size_t afterAlphaWrite = layout.alphaWrite.position + 1 + layout.alphaWrite.operandCount;
  w.Copy(code + afterAlphaWrite, length - afterAlphaWrite);

  *patchedLength = static_cast<size_t>(w.position() - patched);
  return PatchResult::Patched;
}

}  // namespace fxaa_fix
