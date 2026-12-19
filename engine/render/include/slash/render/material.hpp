#pragma once

#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace slash::render {

enum class BlendMode : std::uint8_t {
    Mix,
    Add,
    Sub,
    Mul,
    PremulAlpha,
};

[[nodiscard]] std::string_view blend_mode_name(BlendMode mode);
[[nodiscard]] std::optional<BlendMode> parse_blend_mode(std::string_view name);

enum class Op : std::uint8_t {
    Mov = 0,
    Add = 1,
    Sub = 2,
    Mul = 3,
    Div = 4,
    Mod = 5,
    Pow = 6,
    Min = 7,
    Max = 8,
    Step = 9,
    Atan2 = 10,
    Abs = 11,
    Sign = 12,
    Floor = 13,
    Ceil = 14,
    Round = 15,
    Fract = 16,
    Sqrt = 17,
    Sin = 18,
    Cos = 19,
    Tan = 20,
    Asin = 21,
    Acos = 22,
    Atan = 23,
    Exp = 24,
    Log = 25,
    Saturate = 26,
    OneMinus = 27,
    Negate = 28,
    Mix = 29,
    Clamp = 30,
    Smoothstep = 31,
    Dot = 32,
    Length = 33,
    Distance = 34,
    Normalize = 35,
    Merge = 36,
    Sample = 37,
    RgbToHsv = 38,
    HsvToRgb = 39,
};
inline constexpr std::uint32_t kOpCount = 40;

[[nodiscard]] int op_arity(Op op);

inline constexpr std::size_t kMaxInstructions = 64;
inline constexpr std::size_t kMaxConstants = 32;
inline constexpr std::uint32_t kRegisterCount = 32;
inline constexpr std::uint32_t kUvRegister = 0;
inline constexpr std::uint32_t kColorRegister = 1;
inline constexpr std::uint32_t kFragCoordRegister = 2;
inline constexpr std::uint32_t kTexelRegister = 3;
inline constexpr std::uint32_t kFirstFreeRegister = 4;
inline constexpr std::uint32_t kConstantOperand = 32;
inline constexpr std::size_t kMaterialTextureSlots = 4;

using Swizzle = std::array<std::uint8_t, 4>;
inline constexpr Swizzle kIdentitySwizzle{0, 1, 2, 3};

[[nodiscard]] constexpr std::uint32_t operand(std::uint32_t index,
                                              const Swizzle& swizzle = kIdentitySwizzle) {
    return (index & 0xFFU) | (std::uint32_t{swizzle[0]} << 8U) |
           (std::uint32_t{swizzle[1]} << 10U) | (std::uint32_t{swizzle[2]} << 12U) |
           (std::uint32_t{swizzle[3]} << 14U);
}

struct Instruction {
    std::uint32_t head = 0;
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    std::uint32_t c = 0;

    bool operator==(const Instruction&) const = default;
};
static_assert(sizeof(Instruction) == 16);

[[nodiscard]] constexpr Instruction instruction(Op op, std::uint32_t destination, std::uint32_t a,
                                                std::uint32_t b = 0, std::uint32_t c = 0,
                                                std::uint32_t aux = 0) {
    return {.head = static_cast<std::uint32_t>(op) | ((destination & 0xFFU) << 8U) |
                    ((aux & 0xFFU) << 16U),
            .a = a,
            .b = b,
            .c = c};
}

struct MaterialProgram {
    std::vector<Instruction> code;
    std::vector<std::array<float, 4>> constants;

    bool operator==(const MaterialProgram&) const = default;
};

[[nodiscard]] Result<void> check_program(const MaterialProgram& program,
                                         std::uint32_t filled = kFirstFreeRegister,
                                         bool textures = true);

struct PixelInput {
    std::array<float, 2> uv{};
    std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float, 2> frag_coord{};
    std::array<float, 2> texel{};
};

using TextureSampler = std::function<std::array<float, 4>(std::uint32_t slot, float u, float v)>;

[[nodiscard]] std::array<float, 4>
run_program(const MaterialProgram& program, const PixelInput& input, const TextureSampler& sample);

using Registers = std::array<std::array<float, 4>, kRegisterCount>;

void run_instructions(const MaterialProgram& program, Registers& registers,
                      const TextureSampler* sample, bool portable);

}
